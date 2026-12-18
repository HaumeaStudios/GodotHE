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
#include "core/math/math_funcs.h"
#include "core/object/callable_mp.h"
#include "core/object/message_queue.h"
#include "core/os/os.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/file_system/editor_paths.h"
#include "editor/gui/progress_dialog.h"
#include "editor/settings/editor_settings.h"
#include "main/main.h"
#include "scene/gui/dialogs.h"
#include "scene/scene_string_names.h"
#include "servers/display/display_server.h"

#if defined(WINDOWS_ENABLED)
#if defined(_M_ARM64) || defined(__aarch64__)
#define ZIG_HOST "aarch64-windows"
#define ZIG_SHA256 "4789895bdb1e312a2ea73b2a7c0a0cc8d2ab62ba6976e834a7c54cf443377c15"
#define ZIG_SIZE 96063469
#elif defined(_WIN64)
#define ZIG_HOST "x86_64-windows"
#define ZIG_SHA256 "b03f477a1943673e02aca0f570e8030dffd536ce1f45cbc4d3326ec31159562e"
#define ZIG_SIZE 100343666
#endif
#define ZIG_EXTENSION ".zip"
#define ZIG_EXECUTABLE "zig.exe"
#else
#if defined(MACOS_ENABLED) && defined(__aarch64__)
#define ZIG_HOST "aarch64-macos"
#define ZIG_SHA256 "75f1bc7a1e9852f17ec9a0c1895f767c4ec56d46bc8a834920eece1d0359dd8d"
#define ZIG_SIZE 54001240
#elif defined(MACOS_ENABLED)
#define ZIG_HOST "x86_64-macos"
#define ZIG_SHA256 "9af07b20319fbd0c92ee46ad23e81d6a782b1aaea2cfb8dcbff35f1d2c7ddbb7"
#define ZIG_SIZE 59496824
#elif defined(__linux__) && defined(__aarch64__)
#define ZIG_HOST "aarch64-linux"
#define ZIG_SHA256 "a1546d5646eb184437918d6635ca6b762a0e889eac09cef720ee7a1ed3fe7795"
#define ZIG_SIZE 52977364
#elif defined(__linux__) && defined(__x86_64__)
#define ZIG_HOST "x86_64-linux"
#define ZIG_SHA256 "3581863e3cbcfd0fce0efc682ce7e9e93da96668a977791d356a26d2a7e9b17a"
#define ZIG_SIZE 57411036
#endif
#define ZIG_EXTENSION ".tar.xz"
#define ZIG_EXECUTABLE "zig"
#endif

static constexpr const char *HOST = "ziglang.org";

static String _get_dir() {
	return EditorPaths::get_singleton()->get_data_dir().path_join("he_toolchain");
}

String HENativeToolchain::get_path() {
#ifdef ZIG_HOST
	if (!EditorPaths::get_singleton()) {
		return String(); // In tests.
	}
	const String path = _get_dir().path_join(vformat("zig-%s-%s", ZIG_HOST, VERSION)).path_join(ZIG_EXECUTABLE);
	if (FileAccess::exists(path)) {
		return path;
	}
#endif
	return String();
}

// Returns `ERR_BUSY` if it is slower than the minimum, in bytes per second, and `ERR_SKIP` if the user cancels.
Error HENativeToolchain::_download(const String &p_url, const String &p_path, EditorProgress &p_progress, int64_t p_minimum_speed, int64_t &r_speed) {
	static constexpr uint64_t TIMEOUT_MSEC = 15000;
	static constexpr uint64_t SPEED_TEST_MSEC = 3000;

	r_speed = 0;
	String scheme;
	String host;
	int port = 0;
	String path;
	String fragment;
	Error err = p_url.parse_url(scheme, host, port, path, fragment);
	if (err != OK || scheme != "https://") {
		return ERR_INVALID_PARAMETER;
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::WRITE, &err);
	if (file.is_null()) {
		return err;
	}

	Ref<HTTPClient> client = Ref<HTTPClient>(HTTPClient::create());
	const String proxy = EDITOR_GET("network/http_proxy/host");
	if (!proxy.is_empty()) {
		client->set_https_proxy(proxy, EDITOR_GET("network/http_proxy/port"));
	}
	client->set_read_chunk_size(1024 * 1024);
	err = client->connect_to_host(host, port == 0 ? 443 : port, TLSOptions::client());

	bool requested = false;
	bool finished = false;
	int64_t received = 0;
	uint64_t body_start = 0;
	uint64_t last_activity = OS::get_singleton()->get_ticks_msec();
	while (err == OK) {
		err = client->poll();
		const HTTPClient::Status status = client->get_status();
		if (err != OK && status != HTTPClient::STATUS_CONNECTED) {
			break;
		}
		err = OK;
		const uint64_t now = OS::get_singleton()->get_ticks_msec();
		const int64_t total = client->get_response_body_length();
		bool idle = true;
		if (status == HTTPClient::STATUS_CONNECTED && !requested) {
			requested = true;
			err = client->request(HTTPClient::METHOD_GET, path, Vector<String>(), nullptr, 0);
			last_activity = now;
		} else if (status == HTTPClient::STATUS_BODY) {
			if (client->get_response_code() != HTTPClient::RESPONSE_OK) {
				err = ERR_FILE_NOT_FOUND;
				break;
			}
			if (body_start == 0) {
				body_start = now;
			}
			const PackedByteArray chunk = client->read_response_body_chunk();
			if (!chunk.is_empty()) {
				if (!file->store_buffer(chunk)) {
					err = ERR_FILE_CANT_WRITE;
					break;
				}
				received += chunk.size();
				last_activity = now;
				idle = false;
				if (received == total) {
					finished = true; // Some servers close the connection right away.
					break;
				}
			}
			r_speed = received * 1000 / MAX(uint64_t(1), now - body_start);
			if (now - body_start > SPEED_TEST_MSEC && r_speed < p_minimum_speed) {
				err = ERR_BUSY;
				break;
			}
		} else if (requested && (status == HTTPClient::STATUS_CONNECTED || status == HTTPClient::STATUS_DISCONNECTED)) {
			finished = received > 0 && (total <= 0 || received == total);
			break;
		} else if (status == HTTPClient::STATUS_CANT_RESOLVE || status == HTTPClient::STATUS_CANT_CONNECT || status == HTTPClient::STATUS_CONNECTION_ERROR || status == HTTPClient::STATUS_TLS_HANDSHAKE_ERROR) {
			err = ERR_CANT_CONNECT;
			break;
		}
		if (now - last_activity > TIMEOUT_MSEC) {
			err = ERR_TIMEOUT;
			break;
		}
		const bool known = total > 0 && received > 0;
		const String state = known ? vformat("%s / %s", String::humanize_size(received), String::humanize_size(total)) : vformat(TTR("Connecting to %s..."), host);
		if (p_progress.step(state, known ? received * 100 / total : 0, false)) {
			err = ERR_SKIP;
			break;
		}
		if (idle) {
			OS::get_singleton()->delay_usec(2000);
		}
	}
	client->close();
	return err == OK && !finished ? ERR_CONNECTION_ERROR : err;
}

Error HENativeToolchain::_download_archive(const String &p_file, const String &p_sha256, const String &p_path, String &r_error) {
	static constexpr int64_t GOOD_SPEED = 3 * 1024 * 1024;
	static constexpr int MAX_TESTS = 5;

	EditorProgress progress("he_native_toolchain", TTR("Downloading the C Compiler"), 100, true);
	struct Source {
		String url;
		int64_t speed = 0;
		bool operator<(const Source &p_other) const { return speed > p_other.speed; }
	};
	LocalVector<Source> sources;

	// Zig asks tools to use its mirrors in a random order, and its own server only if none of them works.
	// They aren't trusted, so the file has to be exactly the expected one.
	const String list_path = p_path + ".mirrors";
	int64_t speed = 0;
	Error err = _download(vformat("https://%s/download/community-mirrors.txt", HOST), list_path, progress, 0, speed);
	if (err == OK) {
		Vector<String> mirrors = FileAccess::get_file_as_string(list_path).split("\n", false);
		for (int i = mirrors.size() - 1; i > 0; i--) {
			SWAP(mirrors.write[i], mirrors.write[Math::rand() % (i + 1)]);
		}
		for (const String &mirror : mirrors) {
			sources.push_back({ mirror.strip_edges().trim_suffix("/") + "/" + p_file, 0 });
		}
	}
	if (FileAccess::exists(list_path)) {
		DirAccess::remove_absolute(list_path);
	}
	const String own_url = vformat("https://%s/download/%s/%s", HOST, VERSION, p_file);

	const auto try_source = [&](const String &p_url, int64_t p_minimum_speed) -> Error {
		Error result = _download(p_url, p_path, progress, p_minimum_speed, speed);
		if (result == OK && FileAccess::get_sha256(p_path) != p_sha256) {
			result = ERR_FILE_CORRUPT;
		}
		print_verbose(vformat("%s: %s, %s/s", p_url, error_names[result], String::humanize_size(speed)));
		return result;
	};

	// Speeds are very different, so the first ones that are slow are only used if there is nothing better.
	LocalVector<Source> slow;
	for (const Source &source : sources) {
		if (err == ERR_SKIP || slow.size() >= MAX_TESTS) {
			break;
		}
		err = try_source(source.url, GOOD_SPEED);
		if (err == OK) {
			return OK;
		}
		if (err == ERR_BUSY) {
			slow.push_back({ source.url, speed });
		}
	}
	if (err != ERR_SKIP) {
		slow.sort();
		slow.push_back({ own_url, 0 });
		for (const Source &source : slow) {
			err = try_source(source.url, 0);
			if (err == OK || err == ERR_SKIP) {
				break;
			}
		}
	}
	if (err == ERR_SKIP) {
		r_error = TTR("The download of the C compiler was canceled.");
	} else if (err == ERR_FILE_CORRUPT) {
		r_error = TTR("The downloaded C compiler is damaged, or it isn't the expected one.");
	} else if (err != OK) {
		r_error = vformat(TTR("Can't download the C compiler from %s (%s)."), HOST, error_names[err]);
	}
	return err;
}

void HENativeToolchain::_answered(const String &p_action) {
	answer = p_action == "skip" ? ANSWER_SKIP : (p_action == "installed" ? ANSWER_USE_INSTALLED : ANSWER_DOWNLOAD);
}

HENativeToolchain::Answer HENativeToolchain::_ask(bool p_to_run, bool p_has_installed) {
	answer = ANSWER_CANCEL;
#ifdef ZIG_HOST
	ConfirmationDialog *dialog = memnew(ConfirmationDialog);
	dialog->set_title(TTR("Native Scripts"));
	String text = vformat(TTR("Compiling the scripts to native code needs a C compiler.\nZig %s can be downloaded from the mirrors of %s (%s).\n\nIt is needed only once, for every project.\nIt takes about 360 MB in the data folder of the editor."), VERSION, HOST, String::humanize_size(ZIG_SIZE));
	if (p_has_installed) {
		text += "\n\n" + TTR("This computer already has another compiler that can be used instead,\nbut some exports take longer with it.");
	}
	dialog->set_text(text);
	dialog->set_ok_button_text(TTR("Download and Continue"));
	// Windows behind the progress dialog don't process.
	dialog->set_process_mode(Node::PROCESS_MODE_ALWAYS);
	dialog->connect(SceneStringName(confirmed), callable_mp_static(&HENativeToolchain::_answered).bind(String()));
	if (p_has_installed) {
		dialog->add_button(TTR("Use the Installed Compiler"), false, "installed");
	} else if (p_to_run) {
		dialog->add_button(TTR("Run Without Compiling"), false, "skip");
	}
	dialog->connect(SNAME("custom_action"), callable_mp_static(&HENativeToolchain::_answered));
	EditorInterface::get_singleton()->popup_dialog_centered(dialog);

	// As the progress dialog does, since exports can't wait for signals.
	while (dialog->is_visible() && answer == ANSWER_CANCEL) {
		DisplayServer::get_singleton()->process_events();
		if (Main::iteration()) {
			break;
		}
	}
	dialog->hide();
	dialog->queue_free();
#endif
	return answer;
}

Error HENativeToolchain::request(bool p_to_run, bool p_has_installed, String &r_error) {
#ifdef ZIG_HOST
	// Only asked once until the editor is closed.
	static bool skipped = false;
	if (EditorNode::is_cmdline_mode() || MessageQueue::get_singleton()->is_flushing()) {
		if (p_has_installed) {
			return OK;
		}
		if (int(EDITOR_GET("network/connection/network_mode")) == EditorSettings::NETWORK_OFFLINE) {
			r_error = TTR("There is no C compiler, and the editor is in offline mode so it can't be downloaded. Allow connections in the editor settings (Network > Connection), or choose a compiler in Export > HE Native.");
			return ERR_UNAVAILABLE;
		}
	} else {
		const Answer choice = p_to_run && skipped ? ANSWER_SKIP : _ask(p_to_run, p_has_installed);
		if (choice == ANSWER_CANCEL) {
			r_error = TTR("There is no C compiler for native scripts.");
			return ERR_SKIP;
		}
		if (choice == ANSWER_USE_INSTALLED) {
			EditorSettings::get_singleton()->set_setting("export/he_native/use_installed_compiler", true);
			EditorSettings::get_singleton()->save();
			return OK;
		}
		if (choice == ANSWER_SKIP) {
			skipped = true;
			r_error = TTR("There is no C compiler for native scripts.");
			return ERR_UNAVAILABLE;
		}
	}
	return _install(r_error);
#else
	if (p_has_installed) {
		return OK;
	}
	r_error = TTR("There is no C compiler, and none can be downloaded for this system. Choose one in the editor settings, Export > HE Native.");
	return ERR_UNAVAILABLE;
#endif
}

Error HENativeToolchain::_install(String &r_error) {
#ifdef ZIG_HOST
	if (!get_path().is_empty()) {
		return OK;
	}
	const String name = vformat("zig-%s-%s", ZIG_HOST, VERSION);
	const String dir = _get_dir();
	const String archive = dir.path_join(name + ZIG_EXTENSION);
	const String unpacked = dir.path_join("unpacked");
	DirAccess::make_dir_recursive_absolute(dir);
	print_line(vformat("Downloading the C compiler for native scripts (Zig %s).", VERSION));
	for (const String &file : DirAccess::get_files_at(dir)) {
		if (file.begins_with("zig-")) {
			DirAccess::remove_absolute(dir.path_join(file)); // Left by a download that was stopped.
		}
	}
	Error err = _download_archive(name + ZIG_EXTENSION, ZIG_SHA256, archive, r_error);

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
		ProcessID process = 0;
		err = OS::get_singleton()->create_process(program, arguments, &process);
		if (err == OK) {
			EditorProgress progress("he_native_unpack", TTR("Unpacking the C Compiler"), 1, true);
			if (ProgressDialog::get_singleton() && !EditorNode::is_cmdline_mode()) {
				ProgressDialog::get_singleton()->set_task_indeterminate("he_native_unpack", true);
			}
			while (OS::get_singleton()->is_process_running(process)) {
				if (progress.step(TTR("This is done only once."), 0, false)) {
					OS::get_singleton()->kill(process);
					err = ERR_SKIP;
					break;
				}
				OS::get_singleton()->delay_usec(10000);
			}
			if (err == OK) {
				err = OS::get_singleton()->get_process_exit_code(process) == 0 ? da->rename(unpacked.path_join(name), dir.path_join(name)) : ERR_CANT_CREATE;
			}
		}
		if (err == ERR_SKIP) {
			r_error = TTR("There is no C compiler for native scripts.");
		} else if (err != OK) {
			r_error = TTR("Can't unpack the C compiler.");
		}
		if (err != OK && da->change_dir(unpacked) == OK) {
			da->erase_contents_recursive();
		}
		DirAccess::remove_absolute(unpacked);
	}
	if (FileAccess::exists(archive)) {
		DirAccess::remove_absolute(archive);
	}
	return err;
#else
	return ERR_UNAVAILABLE;
#endif
}
