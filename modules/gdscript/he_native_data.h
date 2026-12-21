/**************************************************************************/
/*  he_native_data.h                                                      */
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

#include "he_native.h"

#include "core/error/error_list.h"
#include "core/object/object_id.h"
#include "core/os/mutex.h"
#include "core/string/string_name.h"
#include "core/templates/hash_map.h"
#include "core/templates/vector.h"
#include "core/variant/variant.h"

class GDScriptDataType;

// What native functions need to run in games that ship no GDScript code.
//
// The exported scripts only have declarations and the bodies of their functions are empty. When one of those
// functions is compiled its tables (constants, names, methods of the engine...) are replaced by the ones
// that were saved here for the original function. The instructions are only in the native library.
class HEGDScriptData {
public:
	// Also what the exporter looks for in a template to know that it can run these games.
	static constexpr const char *MAGIC = "HE_GDSCRIPT_NATIVE_DATA_2";
	static constexpr const char *BUILT_IN_MARK = "#he:"; // Last line of built-in scripts, their paths change in the export.

	enum ValueKind {
		VALUE_PLAIN,
		VALUE_ARRAY,
		VALUE_DICTIONARY,
		VALUE_NATIVE_CLASS,
		VALUE_SCRIPT,
		VALUE_RESOURCE,
		VALUE_GLOBAL,
		VALUE_NULL_OBJECT,
		VALUE_UTILITY_FUNCTION,
		VALUE_METHOD,
	};

	struct Restored {
		GDScriptFunction *function = nullptr;
		HEGDScriptNative::Key key;
	};

private:
	class Reader;

	struct Source {
		uint32_t hash = 0; // Of the exported script. Zero if it isn't checked, the key of built-in scripts is enough.
		ObjectID checked_script;
		const uint8_t *checked_tokens = nullptr;
		bool matches = false;
	};

	static inline Mutex mutex;
	static inline Vector<uint8_t> data;
	static inline HashMap<String, uint32_t> functions; // Position by key.
	static inline HashMap<String, Source> scripts;

	// Patches and mods can replace a script with another one that has its code.
	static bool _is_exported_script(Source &r_source, const GDScript *p_root);
	static bool _read_value(Reader &r_reader, GDScript *p_root, Variant &r_value);
	static bool _read_type(Reader &r_reader, GDScript *p_root, GDScriptDataType &r_type);
	static bool _read_tables(Reader &r_reader, GDScript *p_root, GDScriptFunction *p_function, LocalVector<Restored> &r_restored);

public:
	static String get_key(const String &p_script, const String &p_class, const StringName &p_function) { return p_script + "\n" + p_class + "\n" + p_function; }
	static String get_script_key(const GDScript *p_script);
	// Relative to the root of the script.
	static String get_class_key(const GDScript *p_script);

	static uint32_t get_tokens_hash(const Vector<uint8_t> &p_tokens) { return MAX(1u, hash_djb2_buffer(p_tokens.ptr(), p_tokens.size())); }

	static Error load(const Vector<uint8_t> &p_data);
	static bool is_loaded() { return !data.is_empty(); }
	static void clear();

	// Returns whether the script is the exported one and has data, even if it is not valid. Fills in the lambdas that were made too.
	static bool restore(GDScriptFunction *p_function, LocalVector<Restored> &r_restored);
};
