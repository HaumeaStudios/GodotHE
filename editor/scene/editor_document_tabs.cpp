/**************************************************************************/
/*  editor_document_tabs.cpp                                              */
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

#include "editor_document_tabs.h"

#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "editor/docks/editor_dock.h"
#include "editor/docks/editor_dock_manager.h"
#include "editor/docks/inspector_dock.h"
#include "editor/editor_main_screen.h"
#include "editor/editor_node.h"
#include "editor/file_system/editor_paths.h"
#include "editor/inspector/editor_inspector.h"
#include "editor/script/script_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#include "editor/shader/shader_editor_plugin.h"

DocumentEditorContainer *EditorDocumentTabs::_get_container(Type p_type) {
	if (p_type == TYPE_SCRIPT) {
		return ScriptEditor::get_singleton() ? ScriptEditor::get_singleton()->get_script_container() : nullptr;
	}
	return ShaderEditorPlugin::get_singleton() ? ShaderEditorPlugin::get_singleton()->get_shader_container() : nullptr;
}

void EditorDocumentTabs::_collect_editors(Type p_type, Vector<Document> &r_documents) {
	DocumentEditorContainer *container = _get_container(p_type);
	if (!container) {
		return;
	}

	for (Control *editor : container->get_all_editors()) {
		Document document;
		document.type = p_type;
		document.editor = editor->get_instance_id();
		document.path = container->get_document_path(editor);
		document.title = container->get_document_title(editor);
		document.tooltip = document.path.is_empty() ? document.title : document.path;
		document.icon = container->get_document_icon(editor);
		r_documents.push_back(document);
	}
}

Vector<EditorDocumentTabs::Document> EditorDocumentTabs::collect() const {
	Vector<Document> documents;
	if (!bool(EDITOR_GET("interface/scene_tabs/show_document_tabs")) || EditorNode::get_singleton()->is_exiting()) {
		return documents;
	}

	_collect_editors(TYPE_SCRIPT, documents);
	_collect_editors(TYPE_SHADER, documents);

	for (const String &path : resources) {
		if (!FileAccess::exists(path)) {
			continue;
		}
		Document document;
		document.type = TYPE_RESOURCE;
		document.path = path;
		document.title = path.get_file();
		document.tooltip = path;
		document.icon = EditorNode::get_singleton()->get_class_icon(ResourceLoader::get_resource_type(path));
		documents.push_back(document);
	}
	return documents;
}

int EditorDocumentTabs::find_current(const Vector<Document> &p_documents) const {
	EditorInspector *inspector = InspectorDock::get_inspector_singleton();
	Resource *edited = inspector ? Object::cast_to<Resource>(inspector->get_edited_object()) : nullptr;
	if (edited && !active_resource.is_empty() && edited->get_path() == active_resource) {
		for (int i = 0; i < p_documents.size(); i++) {
			if (p_documents[i].type == TYPE_RESOURCE && p_documents[i].path == active_resource) {
				return i;
			}
		}
	}

	EditorMainScreen *main_screen = EditorNode::get_singleton()->get_editor_main_screen();
	ScriptEditor *script_editor = ScriptEditor::get_singleton();
	if (!main_screen || !script_editor || main_screen->get_current_tab_control() != script_editor) {
		return -1;
	}

	Control *editor = script_editor->get_script_container()->get_active_editor();
	for (int i = 0; editor && i < p_documents.size(); i++) {
		if (p_documents[i].editor == editor->get_instance_id()) {
			return i;
		}
	}
	return -1;
}

void EditorDocumentTabs::activate(const Document &p_document) {
	if (p_document.type == TYPE_RESOURCE) {
		active_resource = p_document.path;
		EditorNode::get_singleton()->load_resource(p_document.path);
		return;
	}

	active_resource = String();
	Control *editor = ObjectDB::get_instance<Control>(p_document.editor);
	DocumentEditorContainer *container = _get_container(p_document.type);
	if (!editor || !container) {
		return;
	}

	if (p_document.type == TYPE_SCRIPT) {
		EditorDockManager::get_singleton()->force_focus_dock(ScriptEditor::get_singleton());
	} else {
		ShaderEditorPlugin::get_singleton()->get_shader_dock()->make_visible();
	}
	container->activate_document(editor);
}

void EditorDocumentTabs::close(const Document &p_document) {
	if (p_document.type == TYPE_RESOURCE) {
		if (active_resource == p_document.path) {
			active_resource = String();
		}
		resources.erase(p_document.path);
		_save();
		return;
	}

	Control *editor = ObjectDB::get_instance<Control>(p_document.editor);
	DocumentEditorContainer *container = _get_container(p_document.type);
	if (editor && container) {
		container->close_document(editor);
	}
}

bool EditorDocumentTabs::add_resource(const Ref<Resource> &p_resource) {
	if (p_resource.is_null()) {
		return false;
	}
	const String path = p_resource->get_path();
	const String extension = path.get_extension().to_lower();
	if (path.contains("::") || (extension != "tres" && extension != "res")) {
		return false;
	}
	if (p_resource->is_class("Script") || p_resource->is_class("Shader") || p_resource->is_class("ShaderInclude") || p_resource->is_class("PackedScene")) {
		return false;
	}

	active_resource = path;
	if (!resources.has(path)) {
		resources.push_back(path);
		_save();
	}
	return true;
}

void EditorDocumentTabs::move_resource(const String &p_from, const String &p_to) {
	const int index = resources.find(p_from);
	if (index < 0) {
		return;
	}
	resources.write[index] = p_to;
	if (active_resource == p_from) {
		active_resource = p_to;
	}
	_save();
}

String EditorDocumentTabs::_get_config_path() const {
	return EditorPaths::get_singleton()->get_project_data_dir().path_join("he").path_join("document_tabs.cfg");
}

void EditorDocumentTabs::_load() {
	Ref<ConfigFile> config;
	config.instantiate();
	if (config->load(_get_config_path()) != OK) {
		return;
	}
	const PackedStringArray paths = config->get_value("documents", "resources", PackedStringArray());
	for (const String &path : paths) {
		resources.push_back(path);
	}
}

void EditorDocumentTabs::_save() const {
	DirAccess::make_dir_recursive_absolute(_get_config_path().get_base_dir());
	Ref<ConfigFile> config;
	config.instantiate();
	config->set_value("documents", "resources", PackedStringArray(resources));
	config->save(_get_config_path());
}

EditorDocumentTabs::EditorDocumentTabs() {
	_load();
}
