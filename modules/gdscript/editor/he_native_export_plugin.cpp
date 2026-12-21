/**************************************************************************/
/*  he_native_export_plugin.cpp                                           */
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

#include "he_native_export_plugin.h"

#include "../gdscript.h"
#include "../he_native.h"
#include "../he_native_data.h"

#include "core/config/project_settings.h"
#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/he_pack_protection.h"
#include "core/io/zip_io.h"
#include "editor/export/editor_export_platform_pc.h"
#include "editor/export/export_template_manager.h"
#include "editor/export/he_export_options.h"
#include "editor/export/lipo.h"
#include "editor/file_system/editor_paths.h"
#include "editor/settings/editor_settings.h"

void HENativeExportPlugin::_add_message(EditorExportPlatform::ExportMessageType p_type, const String &p_message) {
	get_export_platform()->add_message(p_type, TTR("Native Scripts"), p_message);
}

Error HENativeExportPlugin::_fail(const String &p_message, bool p_canceled) {
	if (only_native || p_canceled) {
		_add_message(EditorExportPlatform::EXPORT_MESSAGE_ERROR, p_message);
		return ERR_COMPILATION_FAILED;
	}
	_add_message(EditorExportPlatform::EXPORT_MESSAGE_WARNING, p_message + "\n" + TTR("Scripts will run in the virtual machine."));
	return OK;
}

void HENativeExportPlugin::_export_begin(const HashSet<String> &p_features, bool p_debug, const String &p_path, int p_flags) {
	outlines.clear();
	built_in_scripts.clear();
	failure = String();
	export_path = p_path;
	features = p_features;
	release = !p_debug;
	is_pack = false;
	prepared = false;
	enabled = HEExportOptions::is_native_enabled(get_export_preset());
	// The debugger needs the byte-code.
	only_native = release && HEExportOptions::is_only_native_enabled(get_export_preset());
	lines = HEExportOptions::is_native_lines_enabled(get_export_preset()) || bool(EditorExportPlatform::get_project_setting(get_export_preset(), "debug/settings/gdscript/always_track_call_stacks"));
}

void HENativeExportPlugin::_prepare() {
	prepared = true;
	const EditorExportPlatformPC *platform = Object::cast_to<EditorExportPlatformPC>(get_export_platform().ptr());
	if (platform && !platform->get_executable_path().is_empty()) {
		export_path = platform->get_executable_path();
	}
	const String extension = export_path.get_extension().to_lower();
	is_pack = export_path.is_empty() || extension == "pck" || (extension == "zip" && !features.has("macos"));
	if (is_pack) {
		// Packs exported on their own don't carry libraries.
		only_native = only_native && HEExportOptions::is_only_native_chosen(get_export_preset());
		enabled = only_native;
		if (release && !only_native && HEExportOptions::is_only_native_enabled(get_export_preset())) {
			_add_message(EditorExportPlatform::EXPORT_MESSAGE_WARNING, TTR("Packs can't have native code, so this one has the byte-code of its scripts."));
		}
		failure = TTR("Packs can't have native code, and this preset leaves the code of the scripts out of the game. Use another preset to export packs.");
		return;
	}

	platform_name = "linux";
	for (const char *name : { "windows", "macos", "android", "ios", "visionos", "web" }) {
		if (features.has(name)) {
			platform_name = name;
		}
	}
	universal = features.has("universal");
	PackedStringArray list;
	if (platform_name == "web") {
		list.push_back(features.has("threads") ? "wasm32_threads" : "wasm32");
		if (!features.has("web_extensions")) {
			failure = TTR("Native code on the web needs the \"Extensions Support\" option of the preset.");
		}
	} else if (universal) {
		list = { "arm64", "x86_64" };
	} else {
		for (const char *name : { "arm64", "arm32", "x86_64", "x86_32" }) {
			if (features.has(name)) {
				list.push_back(name);
			}
		}
	}
	for (const String &name : list) {
		if (!HENativeCompiler::is_target_supported(platform_name, name)) {
			failure = vformat(TTR("Native code is not available for the architecture %s."), name);
		}
	}
	if (list.is_empty() || (list.size() > 1 && !universal && platform_name != "android")) {
		failure = TTR("Native code is not available for the architecture of this preset.");
	}

	if (platform_name == "ios" || platform_name == "visionos") {
		library_name = "he_scripts.dylib";
		list.push_back("arm64_simulator");
		if (platform_name == "ios") {
			list.push_back("x86_64_simulator");
		}
	} else if (platform_name == "android") {
		library_name = "libhe_scripts.so"; // The system only accepts names like this one.
	} else {
		const String extension_name = platform_name == "windows" ? ".dll" : (platform_name == "macos" ? ".dylib" : (platform_name == "web" ? ".wasm" : ".so"));
		library_name = export_path.get_file().get_basename() + ".scripts" + extension_name;
	}
	architectures = String(",").join(list);
}

static bool _has_text(const Vector<uint8_t> &p_data, const CharString &p_text) {
	const uint8_t *data = p_data.ptr();
	const int64_t length = p_text.length();
	const uint8_t *end = data + p_data.size() - length;
	for (const uint8_t *at = data; data && at <= end; at++) {
		at = static_cast<const uint8_t *>(memchr(at, p_text[0], end - at + 1));
		if (!at) {
			return false;
		}
		if (memcmp(at, p_text.get_data(), length) == 0) {
			return true;
		}
	}
	return false;
}

// In any of the files of a template.
static bool _zip_has_text(const String &p_path, const CharString &p_text) {
	Ref<FileAccess> io_file;
	zlib_filefunc_def io = zipio_create_io(&io_file);
	unzFile zip = unzOpen2(p_path.utf8().get_data(), &io);
	if (!zip) {
		return false;
	}
	bool found = false;
	for (int result = unzGoToFirstFile(zip); result == UNZ_OK && !found; result = unzGoToNextFile(zip)) {
		unz_file_info info;
		char name[16384];
		if (unzGetCurrentFileInfo(zip, &info, name, sizeof(name), nullptr, 0, nullptr, 0) != UNZ_OK) {
			break;
		}
		// The engine is never small, and some templates have the debug build too.
		if (info.uncompressed_size < 1024 * 1024 || info.uncompressed_size > INT32_MAX || String::utf8(name).get_file().contains("debug") || unzOpenCurrentFile(zip) != UNZ_OK) {
			continue;
		}
		Vector<uint8_t> data;
		data.resize(info.uncompressed_size);
		found = unzReadCurrentFile(zip, data.ptrw(), data.size()) == data.size() && _has_text(data, p_text);
		unzCloseCurrentFile(zip);
	}
	unzClose(zip);
	return found;
}

bool HENativeExportPlugin::_is_template_supported() const {
	const Ref<EditorExportPreset> preset = get_export_preset();
	const EditorExportPlatformPC *platform = Object::cast_to<EditorExportPlatformPC>(get_export_platform().ptr());
	if (platform) {
		// Not the exported copy, since it can't be read while the pack is being embedded in it.
		String path = String(preset->get(release ? "custom_template/release" : "custom_template/debug")).strip_edges();
		if (path.is_empty()) {
			const String name = platform->get_template_file_name(release ? "release" : "debug", preset->get("binary_format/architecture"));
			path = Dictionary(get_export_platform()->call("find_export_template", name)).get("path", String());
		}
		return _has_text(FileAccess::get_file_as_bytes(path), HEGDScriptData::MAGIC);
	}

	if (platform_name == "android" && bool(preset->get("gradle_build/use_gradle_build"))) {
		const String dir = ExportTemplateManager::get_android_build_directory(preset).path_join("libs/release");
		for (const String &file : DirAccess::get_files_at(dir)) {
			if (file.has_extension("aar") && _zip_has_text(ProjectSettings::get_singleton()->globalize_path(dir.path_join(file)), HEGDScriptData::MAGIC)) {
				return true;
			}
		}
		return false;
	}
	String path = String(preset->get("custom_template/release")).strip_edges();
	if (path.is_empty()) {
		String name = platform_name + ".zip";
		if (platform_name == "android") {
			name = "android_release.apk";
		} else if (platform_name == "web") {
			name = architectures == "wasm32" ? "web_dlink_nothreads_release.zip" : "web_dlink_release.zip";
		}
		path = Dictionary(get_export_platform()->call("find_export_template", name)).get("path", String());
	}
	return _zip_has_text(path, HEGDScriptData::MAGIC);
}

String HENativeExportPlugin::_merge_libraries(const HENativeCompiler::Options &p_options) const {
	const auto merge = [&](const PackedStringArray &p_architectures, const String &p_output) {
		Vector<String> files;
		for (const String &name : p_architectures) {
			files.push_back(HENativeCompiler::get_library_path(p_options, name));
		}
		DirAccess::make_dir_recursive_absolute(p_output.get_base_dir());
		return files.size() == 1 ? DirAccess::copy_absolute(files[0], p_output) == OK : LipO::create_file(p_output, files);
	};
	if (platform_name == "macos") {
		return merge({ "arm64", "x86_64" }, p_options.output) ? p_options.output : String();
	}

	// One library for devices and another one for the simulator.
	const bool ios = platform_name == "ios";
	const String framework = p_options.output.get_basename() + ".xcframework";
	const String device = ios ? "ios-arm64" : "xros-arm64";
	const String simulator = ios ? "ios-arm64_x86_64-simulator" : "xros-arm64-simulator";
	PackedStringArray simulator_architectures = { "arm64_simulator" };
	if (ios) {
		simulator_architectures.push_back("x86_64_simulator");
	}
	if (!merge({ "arm64" }, framework.path_join(device).path_join(library_name)) || !merge(simulator_architectures, framework.path_join(simulator).path_join(library_name))) {
		return String();
	}
	String plist = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\">\n<dict>\n\t<key>AvailableLibraries</key>\n\t<array>\n";
	for (const bool is_simulator : { false, true }) {
		const auto add = [&](const String &p_key, const String &p_value) {
			plist += vformat("\t\t\t<key>%s</key>\n\t\t\t<string>%s</string>\n", p_key, p_value);
		};
		plist += "\t\t<dict>\n";
		add("BinaryPath", library_name);
		add("LibraryIdentifier", is_simulator ? simulator : device);
		add("LibraryPath", library_name);
		plist += "\t\t\t<key>SupportedArchitectures</key>\n\t\t\t<array>\n\t\t\t\t<string>arm64</string>\n";
		if (is_simulator && ios) {
			plist += "\t\t\t\t<string>x86_64</string>\n";
		}
		plist += "\t\t\t</array>\n";
		add("SupportedPlatform", ios ? "ios" : "xros");
		if (is_simulator) {
			add("SupportedPlatformVariant", "simulator");
		}
		plist += "\t\t</dict>\n";
	}
	plist += "\t</array>\n\t<key>CFBundlePackageType</key>\n\t<string>XFWK</string>\n\t<key>XCFrameworkFormatVersion</key>\n\t<string>1.0</string>\n</dict>\n</plist>\n";
	Ref<FileAccess> file = FileAccess::open(framework.path_join("Info.plist"), FileAccess::WRITE);
	if (file.is_null() || !file->store_string(plist)) {
		return String();
	}
	return framework;
}

Error HENativeExportPlugin::_export_files_begin(const HashSet<String> &p_paths) {
	if (enabled && !prepared) {
		_prepare();
	}
	if (!enabled) {
		return OK;
	}
	PackedStringArray scripts;
	for (const String &path : p_paths) {
		if (path.has_extension("gd")) {
			scripts.push_back(path);
		} else if (only_native) {
			const PackedStringArray found = HENativeCompiler::find_built_in_scripts(path);
			if (!found.is_empty()) {
				built_in_scripts[path] = found;
			}
		}
	}
	scripts.sort();
	if (scripts.is_empty() && built_in_scripts.is_empty()) {
		enabled = false;
		if (!is_pack && HEExportOptions::is_library_split(get_export_preset(), !release)) {
			// The library has a half of the key of the pack.
			_add_message(EditorExportPlatform::EXPORT_MESSAGE_ERROR, TTR("This game has no scripts to compile, so it would have no native library and it couldn't open its pack. Turn off \"Leave the Code of the Scripts Out of Release Exports\" in the Godot HE tab of the preset."));
			return ERR_UNCONFIGURED;
		}
		return OK;
	}
	const Error err = failure.is_empty() ? _compile(scripts) : _fail(failure);
	enabled = outlines.size() > 0;
	return err;
}

Error HENativeExportPlugin::_compile(const PackedStringArray &p_scripts) {
	// Outside Windows and Linux only the release template can be looked at.
	if ((release || platform_name == "windows" || platform_name == "linux") && !_is_template_supported()) {
		return _fail(only_native ? TTR("The export template can't run games without the code of their scripts. Use the release templates of this version of Godot HE.") : TTR("The export template can't run native scripts. Use the templates of this version of Godot HE."));
	}

	const String dir = EditorPaths::get_singleton()->get_project_data_dir().path_join("he/native");
	DirAccess::make_dir_recursive_absolute(dir);
	const String library_path = dir.path_join(library_name);
	const String data_path = HENativeCompiler::get_data_path(library_path);
	const String outlines_path = HENativeCompiler::get_outlines_path(library_path);
	const auto remove_files = [&](bool p_library) {
		for (const String &path : { p_library ? library_path : String(), data_path, outlines_path }) {
			if (!path.is_empty() && FileAccess::exists(path)) {
				DirAccess::remove_absolute(path);
			}
		}
	};
	remove_files(true);

	String error;
	HENativeCompiler::Options options;
	Error err = HENativeCompiler::require_compiler(platform_name, architectures, false, options.compiler, error);
	if (err != OK) {
		return _fail(error, err == ERR_SKIP);
	}
	options.platform = platform_name;
	options.architecture = architectures;
	options.output = library_path;
	options.only_native = only_native;
	options.lines = lines;
	options.symbols = HEExportOptions::is_native_symbols_enabled(get_export_preset()) && HENativeCompiler::has_symbols(platform_name);
	for (const KeyValue<String, PackedStringArray> &E : built_in_scripts) {
		options.built_in_scripts.append_array(E.value);
	}
	const PackedStringArray list = architectures.split(",");
	for (const String &name : list) {
		const String path = HENativeCompiler::get_library_path(options, name);
		if (FileAccess::exists(path)) {
			DirAccess::remove_absolute(path);
		}
	}
	Dictionary result;
	err = HENativeCompiler::compile_scripts(p_scripts, release, options, result, error);
	if (err != OK) {
		remove_files(true);
		return _fail(error, err == ERR_SKIP);
	}
	const int failed = result.get("failed_scripts", 0);
	if (failed > 0) {
		_add_message(EditorExportPlatform::EXPORT_MESSAGE_WARNING, vformat(TTR("%d scripts have errors and won't have native code."), failed));
	}
	if (!FileAccess::exists(HENativeCompiler::get_library_path(options, list[0]))) {
		remove_files(false);
		return _fail(TTR("No function could be compiled to native code."));
	}

	if (only_native) {
		const Vector<uint8_t> data = FileAccess::get_file_as_bytes(data_path);
		Ref<FileAccess> file = FileAccess::open(outlines_path, FileAccess::READ);
		if (file.is_valid()) {
			outlines = file->get_var();
			file.unref();
		}
		remove_files(false);
		if (data.is_empty() || outlines.size() != p_scripts.size() + options.built_in_scripts.size()) {
			return _fail(TTR("The compilation of the scripts didn't finish."));
		}
		add_file(HEGDScriptNative::DATA_PATH, data, false);
	}

	// When the pack key is split, the library carries a share of it. It must be written before the sha256,
	// which the game checks, and before the library is copied into the export.
	const bool split = HEExportOptions::is_library_split(get_export_preset(), !release);
	const Vector<uint8_t> share = split ? HEExportOptions::get_share(get_export_preset()) : Vector<uint8_t>();
	const auto provision_share = [&](const String &p_path) {
		return !split || HEPackProtection::provision_library_share_file(p_path, share) == OK;
	};

	Ref<ConfigFile> manifest;
	manifest.instantiate();
	manifest->set_value("library", "file", library_name);
	manifest->set_value("library", "id", result.get("id", String()));
	manifest->set_value("library", "lines", lines);
	if (platform_name == "android") {
		for (const String &name : list) {
			const String path = HENativeCompiler::get_library_path(options, name);
			if (!provision_share(path)) {
				return _fail(TTR("Can't write the protection share in the native library."));
			}
			add_shared_object(path, { name });
		}
	} else {
		const String path = list.size() > 1 ? _merge_libraries(options) : library_path;
		if (path.is_empty()) {
			return _fail(TTR("Can't join the libraries of the architectures."));
		}
		if (!provision_share(path)) {
			return _fail(TTR("Can't write the protection share in the native library."));
		}
		// Signing the library, which is done after this, changes it.
		const bool is_signed = platform_name == "windows" && bool(get_export_preset()->get("codesign/enable"));
		if ((platform_name == "windows" || platform_name == "linux") && !is_signed) {
			manifest->set_value("library", "sha256", FileAccess::get_sha256(path));
		}
		add_shared_object(path, Vector<String>());
	}
	add_file(HEGDScriptNative::MANIFEST_PATH, manifest->encode_to_text().to_utf8_buffer(), false);

	print_line(vformat("Native scripts: %d functions.", int(result.get("functions", 0))));
	if (options.symbols) {
		const String symbols_path = ProjectSettings::get_singleton()->globalize_path(HENativeCompiler::get_symbols_path(options, result.get("id", String())));
		_add_message(EditorExportPlatform::EXPORT_MESSAGE_INFO, vformat(TTR("The symbols of this build are in \"%s\". Keep a copy of them, and don't publish them."), symbols_path));
	}
	return OK;
}

void HENativeExportPlugin::_export_file(const String &p_path, const String &p_type, const HashSet<String> &p_features) {
	if (enabled && outlines.has(p_path)) {
		add_file(p_path.get_basename() + ".gdc", outlines[p_path], true);
	}
}

bool HENativeExportPlugin::_begin_customize_resources(const Ref<EditorExportPlatform> &p_platform, const Vector<String> &p_features) {
	return enabled && !built_in_scripts.is_empty();
}

Ref<Resource> HENativeExportPlugin::_customize_resource(const Ref<Resource> &p_resource, const String &p_path) {
	Ref<GDScript> script = p_resource;
	if (script.is_null() || !script->get_path().contains("::") || !outlines.has(script->get_path())) {
		return Ref<Resource>();
	}
	script->set_source_code(outlines[script->get_path()]);
	return script;
}

uint64_t HENativeExportPlugin::_get_customization_configuration_hash() const {
	String text;
	for (const KeyValue<String, PackedStringArray> &E : built_in_scripts) {
		for (const String &path : E.value) {
			text += path + "\n" + String(outlines.get(path, String())) + "\n";
		}
	}
	return text.hash64();
}

void HENativeExportPlugin::_export_files_end() {
	if (!enabled) {
		return;
	}
	enabled = false;
	for (const KeyValue<String, PackedStringArray> &E : built_in_scripts) {
		const String base = get_export_base_path().path_join("export-" + E.key.md5_text() + "-" + E.key.get_file().get_basename());
		const String exported = FileAccess::exists(base + ".scn") ? base + ".scn" : base + ".res";
		const Vector<uint8_t> data = FileAccess::exists(exported) ? FileAccess::get_file_as_bytes(exported) : Vector<uint8_t>();
		for (const String &path : E.value) {
			if (!_has_text(data, HENativeCompiler::get_built_in_key(path).utf8())) {
				_add_message(EditorExportPlatform::EXPORT_MESSAGE_ERROR, vformat(TTR("The code of the built-in script \"%s\" couldn't be removed. Save it as a file."), path));
			}
		}
	}
}
