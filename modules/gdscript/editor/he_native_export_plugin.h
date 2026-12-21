/**************************************************************************/
/*  he_native_export_plugin.h                                             */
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

#pragma once

#include "he_native_compiler.h"

#include "editor/export/editor_export_platform.h"
#include "editor/export/editor_export_plugin.h"

// Adds a library with the native code of the exported scripts. The byte-code is exported too, so a game
// without the library, or with one that doesn't match, works the same. With the option to leave the code out
// the exported scripts only have their declarations, and any problem stops the export.
class HENativeExportPlugin : public EditorExportPlugin {
	GDSOFTCLASS(HENativeExportPlugin, EditorExportPlugin);

	bool enabled = false;
	bool only_native = false;
	bool lines = false;
	bool release = true;
	bool is_pack = false; // Without an executable.
	bool prepared = false;
	HashSet<String> features;
	String export_path;
	String failure;
	String platform_name;
	String architectures; // Separated by commas.
	bool universal = false;
	String library_name;
	Dictionary outlines; // By path. See `HENativeCompiler::get_outlines_path`.
	HashMap<String, PackedStringArray> built_in_scripts; // By the file they are in.

	void _add_message(EditorExportPlatform::ExportMessageType p_type, const String &p_message);
	Error _fail(const String &p_message, bool p_canceled = false);
	void _prepare();
	Error _compile(const PackedStringArray &p_scripts);
	bool _is_template_supported() const;
	// Merges the libraries of the architectures when the platform wants a single one. Empty if it fails.
	String _merge_libraries(const HENativeCompiler::Options &p_options) const;

protected:
	virtual void _export_begin(const HashSet<String> &p_features, bool p_debug, const String &p_path, int p_flags) override;
	virtual void _export_file(const String &p_path, const String &p_type, const HashSet<String> &p_features) override;
	virtual Error _export_files_begin(const HashSet<String> &p_paths) override;
	virtual void _export_files_end() override;

	virtual bool _begin_customize_resources(const Ref<EditorExportPlatform> &p_platform, const Vector<String> &p_features) override;
	virtual Ref<Resource> _customize_resource(const Ref<Resource> &p_resource, const String &p_path) override;
	virtual uint64_t _get_customization_configuration_hash() const override;

public:
	// Plugins run in order of name, and the files that "GDScript" replaces are not passed to the next ones.
	virtual String get_name() const override { return "GDNativeScripts"; }
};
