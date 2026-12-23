/**************************************************************************/
/*  he_mcp_dock.cpp                                                       */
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

#include "he_mcp_dock.h"

#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/os/time.h"
#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/gui/editor_toaster.h"
#include "editor/mcp/he_mcp_server.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/check_button.h"
#include "scene/gui/flow_container.h"
#include "scene/gui/label.h"
#include "scene/gui/option_button.h"
#include "scene/gui/spin_box.h"
#include "scene/gui/tree.h"
#include "servers/display/display_server.h"

static void store_setting(const String &p_name, const Variant &p_value) {
	EditorSettings::get_singleton()->set_setting(p_name, p_value);
	EditorSettings::get_singleton()->notify_changes();
	EditorSettings::save();
}

void HEMCPDock::_update() {
	updating = true;
	const bool is_enabled = EDITOR_GET("network/he_mcp/enabled");
	enabled->set_pressed_no_signal(is_enabled);
	port->set_value_no_signal(int(EDITOR_GET("network/he_mcp/port")));
	access->select(int(EDITOR_GET("network/he_mcp/access")));
	copy_command->set_disabled(!server->is_listening());
	copy_config->set_disabled(!server->is_listening());

	StringName color = SNAME("font_disabled_color");
	if (server->is_listening()) {
		status->set_text(vformat(TTR("Listening on %s, only for this computer."), server->get_url()));
		color = SNAME("success_color");
	} else if (!server->get_error().is_empty()) {
		status->set_text(server->get_error());
		color = SNAME("error_color");
	} else {
		status->set_text(TTR("Off. No assistant can reach the editor."));
	}
	status->add_theme_color_override(SceneStringName(font_color), get_theme_color(color, EditorStringName(Editor)));
	updating = false;
}

void HEMCPDock::_enabled_toggled(bool p_pressed) {
	store_setting("network/he_mcp/enabled", p_pressed);
	server->update_state();
}

void HEMCPDock::_port_changed(double p_port) {
	if (!updating) {
		store_setting("network/he_mcp/port", int(p_port));
		server->update_state();
	}
}

void HEMCPDock::_access_selected(int p_index) {
	store_setting("network/he_mcp/access", p_index);
}

void HEMCPDock::_copy_command() {
	DisplayServer::get_singleton()->clipboard_set(vformat("claude mcp add --transport http godot-he %s --header \"Authorization: Bearer %s\"", server->get_url(), HEMCPServer::get_token()));
	EditorToaster::get_singleton()->popup_str(TTR("Copied. The command contains your private token."));
}

void HEMCPDock::_copy_config() {
	Dictionary headers;
	headers["Authorization"] = "Bearer " + HEMCPServer::get_token();
	Dictionary entry;
	entry["type"] = "http";
	entry["url"] = server->get_url();
	entry["headers"] = headers;
	Dictionary servers;
	servers["godot-he"] = entry;
	Dictionary config;
	config["mcpServers"] = servers;
	DisplayServer::get_singleton()->clipboard_set(JSON::stringify(config, "  ", false));
	EditorToaster::get_singleton()->popup_str(TTR("Copied. The configuration contains your private token."));
}

void HEMCPDock::_new_token() {
	HEMCPServer::renew_token();
	EditorToaster::get_singleton()->popup_str(TTR("New token created. Clients with the old one no longer have access."));
}

void HEMCPDock::_tool_called(const String &p_tool, const String &p_arguments, const String &p_error) {
	TreeItem *root = activity->get_root();
	if (!root) {
		root = activity->create_item();
	}
	TreeItem *item = activity->create_item(root, 0);
	item->set_text(0, Time::get_singleton()->get_time_string_from_system());
	item->set_text(1, p_tool);
	item->set_text(2, p_error.is_empty() ? p_arguments : p_error);
	item->set_tooltip_text(2, p_arguments + (p_error.is_empty() ? String() : "\n" + p_error));
	if (!p_error.is_empty()) {
		item->set_custom_color(2, get_theme_color(SNAME("error_color"), EditorStringName(Editor)));
	}
	if (root->get_child_count() > 200) {
		memdelete(root->get_child(-1));
	}
}

void HEMCPDock::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_THEME_CHANGED: {
			_update();
		} break;
	}
}

HEMCPDock::HEMCPDock() {
	set_name("MCP");
	set_icon_name("ExternalLink");
	set_default_slot(EditorDock::DOCK_SLOT_BOTTOM);
	set_available_layouts(EditorDock::DOCK_LAYOUT_HORIZONTAL | EditorDock::DOCK_LAYOUT_FLOATING);

	VBoxContainer *box = memnew(VBoxContainer);
	add_child(box);

	HFlowContainer *bar = memnew(HFlowContainer);
	bar->add_theme_constant_override("h_separation", 8 * EDSCALE);
	box->add_child(bar);

	enabled = memnew(CheckButton);
	enabled->set_text(TTRC("Allow AI Assistants"));
	enabled->set_tooltip_text(TTRC("Starts a Model Context Protocol server, so assistants on this computer can work with the editor."));
	enabled->connect(SceneStringName(toggled), callable_mp(this, &HEMCPDock::_enabled_toggled));
	bar->add_child(enabled);

	access = memnew(OptionButton);
	access->add_item(TTRC("Read Only"));
	access->add_item(TTRC("Read and Edit"));
	access->set_accessibility_name(TTRC("Access"));
	access->set_tooltip_text(TTRC("What assistants can do. Read Only hides the tools that change or run the project."));
	access->connect(SceneStringName(item_selected), callable_mp(this, &HEMCPDock::_access_selected));
	bar->add_child(access);

	port = memnew(SpinBox);
	port->set_min(1024);
	port->set_max(65535);
	port->set_prefix(TTRC("Port"));
	port->set_accessibility_name(TTRC("Port"));
	port->set_tooltip_text(TTRC("The next free port is used when another editor already has this one."));
	port->connect(SceneStringName(value_changed), callable_mp(this, &HEMCPDock::_port_changed));
	bar->add_child(port);

	copy_command = memnew(Button);
	copy_command->set_text(TTRC("Copy Claude Code Command"));
	copy_command->connect(SceneStringName(pressed), callable_mp(this, &HEMCPDock::_copy_command));
	bar->add_child(copy_command);

	copy_config = memnew(Button);
	copy_config->set_text(TTRC("Copy JSON Configuration"));
	copy_config->connect(SceneStringName(pressed), callable_mp(this, &HEMCPDock::_copy_config));
	bar->add_child(copy_config);

	new_token = memnew(Button);
	new_token->set_text(TTRC("New Token"));
	new_token->set_tooltip_text(TTRC("Replaces the private token. Assistants need the new configuration to connect again."));
	new_token->connect(SceneStringName(pressed), callable_mp(this, &HEMCPDock::_new_token));
	bar->add_child(new_token);

	status = memnew(Label);
	status->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	box->add_child(status);

	activity = memnew(Tree);
	activity->set_custom_minimum_size(Size2(0, 100 * EDSCALE));
	activity->set_v_size_flags(SIZE_EXPAND_FILL);
	activity->set_columns(3);
	activity->set_hide_root(true);
	activity->set_column_titles_visible(true);
	activity->set_column_title(0, TTRC("Time"));
	activity->set_column_title(1, TTRC("Tool"));
	activity->set_column_title(2, TTRC("Details"));
	activity->set_column_expand(0, false);
	activity->set_column_custom_minimum_width(0, 90 * EDSCALE);
	activity->set_column_expand(1, false);
	activity->set_column_custom_minimum_width(1, 170 * EDSCALE);
	for (int i = 0; i < 3; i++) {
		activity->set_column_title_alignment(i, HORIZONTAL_ALIGNMENT_LEFT);
	}
	box->add_child(activity);

	server = memnew(HEMCPServer);
	server->connect("state_changed", callable_mp(this, &HEMCPDock::_update));
	server->connect("tool_called", callable_mp(this, &HEMCPDock::_tool_called));
	// Not a child of the dock, which leaves the tree when it is moved or closed.
	EditorNode::get_singleton()->add_child(server);
}
