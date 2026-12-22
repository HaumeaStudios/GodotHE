/**************************************************************************/
/*  editor_scene_tabs.h                                                   */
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

#include "editor/scene/editor_document_tabs.h"
#include "scene/gui/margin_container.h"

class Button;
class EditorDock;
class HBoxContainer;
class MenuButton;
class Panel;
class PanelContainer;
class PopupMenu;
class TabBar;
class TextureRect;

class EditorSceneTabs : public MarginContainer {
	GDCLASS(EditorSceneTabs, MarginContainer);

	inline static EditorSceneTabs *singleton = nullptr;

public:
	enum {
		SCENE_SAVE_SCENE = 1000, // Prevents conflicts with EditorNode options.
		SCENE_SAVE_AS_SCENE,
		SCENE_SHOW_IN_FILESYSTEM,
		SCENE_RUN,
		SCENE_SET_AS_MAIN_SCENE,
		SCENE_CLOSE,
		SCENE_CLOSE_OTHERS,
		SCENE_CLOSE_RIGHT,
	};

private:
	PanelContainer *tabbar_panel = nullptr;
	HBoxContainer *tabbar_container = nullptr;

	TabBar *scene_tabs = nullptr;
	PopupMenu *scene_tabs_context_menu = nullptr;
	MenuButton *scene_list = nullptr;
	Button *scene_tab_add = nullptr;
	Control *scene_tab_add_ph = nullptr;

	Panel *tab_preview_panel = nullptr;
	TextureRect *tab_preview = nullptr;

	int last_hovered_tab = -1;

	EditorDocumentTabs *document_tabs = nullptr;
	Vector<EditorDocumentTabs::Document> documents;
	PopupMenu *document_context_menu = nullptr;
	EditorDocumentTabs::Document context_document;
	int built_scene_count = -1;
	bool selected_is_document = false;
	bool ignore_tab_change = false;
	bool update_queued = false;

	// The view, 2D or 3D, that each scene was last seen in. By history, since it identifies open scenes.
	HashMap<int, EditorDock *> scene_views;
	int viewed_scene = -1;

	EditorDock *_get_current_view() const;
	EditorDock *_get_scene_view() const;
	void _restore_scene_view(int p_scene, bool p_3d);
	bool _is_document_tab(int p_tab) const;
	void _scene_tab_selected(int p_tab);
	void _scene_tab_clicked(int p_tab);
	void _scene_list_selected(int p_tab);
	void _document_menu_option(int p_option);
	void _update_document_tabs(int p_scene_count);
	void _queued_update();

	void _scene_tab_changed(int p_tab);
	void _scene_tab_script_edited(int p_tab);
	void _scene_tab_closed(int p_tab);
	void _scene_tab_hovered(int p_tab);
	void _scene_tab_exit();
	void _scene_tab_input(const Ref<InputEvent> &p_input);
	void _scene_tabs_resized();

	void _update_tab_titles();
	void _reposition_active_tab(int p_to_index);
	void _update_context_menu(int p_index);
	void _custom_menu_option(int p_option);
	void _update_scene_list();

	void _tab_preview_done(const String &p_path, const Ref<Texture2D> &p_preview, const Ref<Texture2D> &p_small_preview, int p_tab);
	static Dictionary _get_context_data(int p_current_tab);

	void _global_menu_scene(const Variant &p_tag);
	void _global_menu_new_window(const Variant &p_tag);

	void _project_settings_changed();

	virtual void shortcut_input(const Ref<InputEvent> &p_event) override;

protected:
	void _notification(int p_what);
	virtual void unhandled_key_input(const Ref<InputEvent> &p_event) override;
	static void _bind_methods();

public:
	static EditorSceneTabs *get_singleton() { return singleton; }

	void add_extra_button(Button *p_button);

	void set_current_tab(int p_tab);
	int get_current_tab() const;
	int get_option_tab() const;

	void update_scene_tabs();
	void queue_update();
	void show_scene_screen();
	void add_resource_document(const Ref<Resource> &p_resource);

	EditorSceneTabs();
	~EditorSceneTabs();
};
