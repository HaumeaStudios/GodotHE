/**************************************************************************/
/*  he_native_toolchain.cpp                                               */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "he_native_toolchain.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/http_client.h"
#include "core/os/os.h"
#include "editor/editor_node.h"
#include "editor/file_system/editor_paths.h"
#include "editor/settings/editor_settings.h"

#if defined(WINDOWS_ENABLED)
#if defined(_M_ARM64) || defined(__aarch64__)
#define ZIG_HOST "aarch64-windows"
#define ZIG_SHA256 "4789895bdb1e312a2ea73b2a7c0a0cc8d2ab62ba6976e834a7c54cf443377c15"
#elif defined(_WIN64)
#define ZIG_HOST "x86_64-windows"
#define ZIG_SHA256 "b03f477a1943673e02aca0f570e8030dffd536ce1f45cbc4d3326ec31159562e"
#endif
#define ZIG_EXTENSION ".zip"
#define ZIG_EXECUTABLE "zig.exe"
#else
#if defined(MACOS_ENABLED) && defined(__aarch64__)
#define ZIG_HOST "aarch64-macos"
#define ZIG_SHA256 "75f1bc7a1e9852f17ec9a0c1895f767c4ec56d46bc8a834920eece1d0359dd8d"
#elif defined(MACOS_ENABLED)
#define ZIG_HOST "x86_64-macos"
#define ZIG_SHA256 "9af07b20319fbd0c92ee46ad23e81d6a782b1aaea2cfb8dcbff35f1d2c7ddbb7"
#elif defined(__linux__) && defined(__aarch64__)
#define ZIG_HOST "aarch64-linux"
#define ZIG_SHA256 "a1546d5646eb184437918d6635ca6b762a0e889eac09cef720ee7a1ed3fe7795"
#elif defined(__linux__) && defined(__x86_64__)
#define ZIG_HOST "x86_64-linux"
#define ZIG_SHA256 "3581863e3cbcfd0fce0efc682ce7e9e93da96668a977791d356a26d2a7e9b17a"
#endif
#define ZIG_EXTENSION ".tar.xz"
#define ZIG_EXECUTABLE "zig"
#endif

static String _get_dir() {
	return EditorPaths::get_singleton()->get_data_dir().path_join("he_toolchain");
}

String HENativeToolchain::get_path() {
#ifdef ZIG_HOST
	const String path = _get_dir().path_join(vformat("zig-%s-%s", ZIG_HOST, VERSION)).path_join(ZIG_EXECUTABLE);
	if (FileAccess::exists(path)) {
		return path;
	}
#endif
	return String();
}

Error HENativeToolchain::_download(const String &p_file, const String &p_path, String &r_error) {
	static constexpr const char *HOST = "ziglang.org";
	static constexpr uint64_t TIMEOUT_MSEC = 30000;

	Error err;
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::WRITE, &err);
	if (file.is_null()) {
		r_error = vformat(TTR("Can't write \"%s\"."), p_path);
		return err;
	}

	EditorProgress progress("he_native_toolchain", TTR("Downloading the C Compiler"), 100, true);
	Ref<HTTPClient> client = Ref<HTTPClient>(HTTPClient::create());
	const String proxy = EDITOR_GET("network/http_proxy/host");
	if (!proxy.is_empty()) {
		client->set_https_proxy(proxy, EDITOR_GET("network/http_proxy/port"));
	}
	client->set_read_chunk_size(1024 * 1024);
	err = client->connect_to_host(HOST, 443, TLSOptions::client());

	bool requested = false;
	int64_t received = 0;
	int last_percent = -1;
	uint64_t last_activity = OS::get_singleton()->get_ticks_msec();
	while (err == OK) {
		err = client->poll();
		const HTTPClient::Status status = client->get_status();
		if (err != OK && status != HTTPClient::STATUS_CONNECTED) {
			break;
		}
		err = OK;
		if (status == HTTPClient::STATUS_CONNECTED && !requested) {
			requested = true;
			err = client->request(HTTPClient::METHOD_GET, vformat("/download/%s/%s", VERSION, p_file), Vector<String>(), nullptr, 0);
			last_activity = OS::get_singleton()->get_ticks_msec();
		} else if (status == HTTPClient::STATUS_BODY) {
			if (client->get_response_code() != HTTPClient::RESPONSE_OK) {
				err = ERR_FILE_NOT_FOUND;
				break;
			}
			const PackedByteArray chunk = client->read_response_body_chunk();
			if (!chunk.is_empty()) {
				if (!file->store_buffer(chunk)) {
					err = ERR_FILE_CANT_WRITE;
					break;
				}
				received += chunk.size();
				last_activity = OS::get_singleton()->get_ticks_msec();
				const int64_t total = MAX(int64_t(1), client->get_response_body_length());
				const int percent = received * 100 / total;
				if (percent != last_percent) {
					last_percent = percent;
					if (progress.step(vformat("%s / %s", String::humanize_size(received), String::humanize_size(total)), percent, false)) {
						err = ERR_SKIP;
					}
				}
				continue;
			}
		} else if (requested && (status == HTTPClient::STATUS_CONNECTED || status == HTTPClient::STATUS_DISCONNECTED)) {
			break; // Finished.
		} else if (status == HTTPClient::STATUS_CANT_RESOLVE || status == HTTPClient::STATUS_CANT_CONNECT || status == HTTPClient::STATUS_CONNECTION_ERROR || status == HTTPClient::STATUS_TLS_HANDSHAKE_ERROR) {
			err = ERR_CANT_CONNECT;
			break;
		}
		if (OS::get_singleton()->get_ticks_msec() - last_activity > TIMEOUT_MSEC) {
			err = ERR_TIMEOUT;
			break;
		}
		OS::get_singleton()->delay_usec(2000);
	}
	client->close();
	if (err != OK) {
		r_error = err == ERR_SKIP ? TTR("The download of the C compiler was canceled.") : vformat(TTR("Can't download the C compiler from %s (%s)."), HOST, error_names[err]);
	}
	return err;
}

Error HENativeToolchain::install(String &r_error) {
#ifdef ZIG_HOST
	if (!get_path().is_empty()) {
		return OK;
	}
	if (int(EDITOR_GET("network/connection/network_mode")) == EditorSettings::NETWORK_OFFLINE) {
		r_error = TTR("There is no C compiler, and the editor is in offline mode so it can't be downloaded. Allow connections in the editor settings (Network > Connection), or choose a compiler in Export > HE Native.");
		return ERR_UNAVAILABLE;
	}

	const String name = vformat("zig-%s-%s", ZIG_HOST, VERSION);
	const String dir = _get_dir();
	const String archive = dir.path_join(name + ZIG_EXTENSION);
	const String unpacked = dir.path_join("unpacked");
	DirAccess::make_dir_recursive_absolute(dir);
	print_line(vformat("Downloading the C compiler for native scripts (Zig %s).", VERSION));
	Error err = _download(name + ZIG_EXTENSION, archive, r_error);
	if (err == OK && FileAccess::get_sha256(archive) != ZIG_SHA256) {
		r_error = TTR("The downloaded C compiler is damaged, or it isn't the expected one.");
		err = ERR_FILE_CORRUPT;
	}

	Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
	if (err == OK) {
		if (da->dir_exists(unpacked) && da->change_dir(unpacked) == OK) {
			da->erase_contents_recursive(); // Left by an installation that was stopped.
		}
		DirAccess::make_dir_recursive_absolute(unpacked);
#ifdef WINDOWS_ENABLED
		// The one of the system, others in the path may not read zip files.
		const String program = OS::get_singleton()->get_environment("SystemRoot").path_join("System32/tar.exe");
#else
		const String program = "tar";
#endif
		List<String> arguments;
		arguments.push_back("-xf");
		arguments.push_back(archive);
		arguments.push_back("-C");
		arguments.push_back(unpacked);
		String log;
		int exit_code = -1;
		if (OS::get_singleton()->execute(program, arguments, &log, &exit_code, true) != OK || exit_code != 0) {
			err = ERR_CANT_CREATE;
		} else {
			err = da->rename(unpacked.path_join(name), dir.path_join(name));
		}
		if (err != OK) {
			r_error = TTR("Can't unpack the C compiler.") + "\n" + log.strip_edges().left(1000);
		}
		DirAccess::remove_absolute(unpacked);
	}
	if (FileAccess::exists(archive)) {
		DirAccess::remove_absolute(archive);
	}
	return err;
#else
	r_error = TTR("There is no C compiler, and none can be downloaded for this system. Choose one in the editor settings, Export > HE Native.");
	return ERR_UNAVAILABLE;
#endif
}
