/**************************************************************************/
/*  he_template_source.cpp                                                */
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

#include "he_template_source.h"

#include "core/crypto/crypto_core.h"
#include "core/string/translation_server.h"
#include "core/templates/hash_map.h"
#include "core/version.h"

struct TemplateFile {
	int64_t size = 0;
	String sha256;
};

static HashMap<String, TemplateFile> template_files;

String HETemplateSource::get_manifest_url() {
	return "https://github.com/HaumeaStudios/GodotHE/releases/download/v" GODOT_VERSION_NUMBER "-" GODOT_VERSION_STATUS "/export_templates.json";
}

String HETemplateSource::load_manifest(const Dictionary &p_manifest) {
	template_files.clear();
	const String version = p_manifest.get("version", String());
	if (version != GODOT_VERSION_FULL_CONFIG) {
		return vformat(TTR("The export templates found are of version \"%s\", instead of \"%s\"."), version, GODOT_VERSION_FULL_CONFIG);
	}
	const Dictionary manifest_files = p_manifest.get("files", Dictionary());
	for (const KeyValue<Variant, Variant> &E : manifest_files) {
		const Dictionary info = E.value;
		template_files[E.key] = { info.get("size", 0), info.get("sha256", String()) };
	}
	return String();
}

String HETemplateSource::check_file(const String &p_name, const PackedByteArray &p_data) {
	const TemplateFile *file = template_files.getptr(p_name);
	unsigned char hash[32];
	if (!file || file->size != p_data.size() || CryptoCore::sha256(p_data.ptr(), p_data.size(), hash) != OK || file->sha256 != String::hex_encode_buffer(hash, 32)) {
		return TTR("The downloaded file is damaged: its size or its hash is not the expected one");
	}
	return String();
}
