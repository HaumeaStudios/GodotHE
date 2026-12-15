/**************************************************************************/
/*  he_blueprint_palette.h                                                */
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

#include "he_blueprint.h"

#include "scene/gui/popup.h"

class Button;
class FilterLineEdit;
class Tree;

// Searchable list of what can be added to a graph. Everything in it is a piece of GDScript.
class HEBlueprintPalette : public PopupPanel {
	GDCLASS(HEBlueprintPalette, PopupPanel);

	struct Entry {
		String category;
		String label;
		String text;
	};

	static constexpr int MAX_RESULTS = 400;

	LocalVector<Entry> entries;
	FilterLineEdit *filter = nullptr;
	Tree *results = nullptr;
	Callable callback;

	void _add(const String &p_category, const String &p_label, const String &p_text);
	void _add_method(const String &p_category, const String &p_prefix, const MethodInfo &p_method);
	void _add_statements(const HEBlueprint &p_blueprint);
	void _add_operations(const String &p_value);
	void _add_values(const HEBlueprint &p_blueprint, int p_graph, int p_node, bool p_assign);
	void _add_functions(const HEBlueprint &p_blueprint);
	void _add_target(const String &p_target, Variant::Type p_type, const String &p_type_name);
	void _update_results();
	void _activated();

protected:
	void _notification(int p_what);

public:
	// The callback gets the chosen text.
	void open_statements(const Point2i &p_position, const HEBlueprint &p_blueprint, int p_graph, int p_node, const Callable &p_callback, const String &p_target = String(), Variant::Type p_type = Variant::NIL, const String &p_type_name = String());
	void open_values(const Point2i &p_position, const HEBlueprint &p_blueprint, int p_graph, int p_node, const String &p_value, const Callable &p_callback);

	static String get_default_value(Variant::Type p_type);

	HEBlueprintPalette();

private:
	void _open(const Point2i &p_position, const Callable &p_callback);
};
