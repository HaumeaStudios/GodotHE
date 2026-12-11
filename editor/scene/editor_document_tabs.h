/**************************************************************************/
/*  editor_document_tabs.h                                                */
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

#include "core/object/object.h"
#include "core/templates/vector.h"
#include "scene/resources/texture.h"

class Control;
class DocumentEditorContainer;
class Resource;

class EditorDocumentTabs : public Object {
	GDCLASS(EditorDocumentTabs, Object);

public:
	enum Type {
		TYPE_SCRIPT,
		TYPE_SHADER,
		TYPE_RESOURCE,
	};

	struct Document {
		Type type = TYPE_SCRIPT;
		ObjectID editor;
		String path;
		String title;
		String tooltip;
		Ref<Texture2D> icon;
	};

private:
	Vector<String> resources;
	String active_resource;

	static DocumentEditorContainer *_get_container(Type p_type);
	static void _collect_editors(Type p_type, Vector<Document> &r_documents);

	String _get_config_path() const;
	void _load();
	void _save() const;

public:
	Vector<Document> collect() const;
	int find_current(const Vector<Document> &p_documents) const;

	void activate(const Document &p_document);
	void close(const Document &p_document);
	void clear_active_resource() { active_resource = String(); }

	bool add_resource(const Ref<Resource> &p_resource);
	void move_resource(const String &p_from, const String &p_to);

	EditorDocumentTabs();
};
