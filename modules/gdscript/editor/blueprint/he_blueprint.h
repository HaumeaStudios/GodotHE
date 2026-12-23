/**************************************************************************/
/*  he_blueprint.h                                                        */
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

#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "core/variant/variant.h"

// A graph view over a GDScript file.
//
// The source text is the only model. The graphs are rebuilt from it with the GDScript parser, and every
// edit is a small change to the text followed by a new parse. Whatever an edit does not touch, comments
// and formatting included, stays exactly as it was, and an edit that would not parse is rejected.
class HEBlueprint {
public:
	enum NodeKind {
		NODE_ENTRY,
		// Statements.
		NODE_VARIABLE,
		NODE_CONSTANT,
		NODE_ASSIGNMENT,
		NODE_CALL,
		NODE_AWAIT,
		NODE_IF,
		NODE_FOR,
		NODE_WHILE,
		NODE_MATCH,
		NODE_RETURN,
		NODE_ASSERT,
		NODE_BREAK,
		NODE_CONTINUE,
		NODE_PASS,
		NODE_CODE, // Shown as text: anything without a node of its own.
		// Expressions.
		NODE_OPERATOR,
		NODE_VALUE,
	};

	enum FieldKind {
		FIELD_EXPRESSION,
		FIELD_NAME,
		FIELD_TYPE,
		FIELD_TEXT,
		FIELD_OPERATOR,
	};

	// A piece of text of a node that can be edited or connected on its own.
	struct Field {
		String label;
		FieldKind kind = FIELD_EXPRESSION;
		String text;
		int row = 0;
		// Where the text is, or where it would be inserted.
		int start = -1;
		int end = -1;
		// What goes away when the field is emptied. Not optional when negative.
		int remove_start = -1;
		int remove_end = -1;
		bool present = true;
		String prefix;
		String suffix;
		bool operand = false; // Part of an operation, so other operations need parentheses here.
		int from_node = -1;
		int from_output = -1;
		Variant::Type type = Variant::NIL;
	};

	struct Output {
		String label;
		String name; // Empty for the value of an expression.
		String type_name;
		int row = 0;
		Variant::Type type = Variant::NIL;
	};

	struct Branch {
		String label;
		int row = 0;
		bool present = true;
		bool inline_body = false;
		LocalVector<int> statements;
		int header = -1; // Start of the line that opens the block.
		int colon = -1;
		int pass_start = -1; // The block is a lone `pass`.
		int pass_end = -1;
	};

	struct GraphNode {
		NodeKind kind = NODE_CODE;
		bool statement = true;
		bool flows = true; // Whether something can run after it.
		String title;
		String comment;
		String path; // Position in the structure of the function.
		int parent = -1;
		int branch = -1;
		int index = -1;
		int owner = -1; // Statement an expression belongs to.
		int start = -1;
		int end = -1;
		int block_start = -1; // Whole lines, with the comments right above.
		int block_end = -1;
		bool own_lines = true;
		LocalVector<Field> fields;
		LocalVector<Output> outputs;
		LocalVector<Branch> branches;
		int rows = 0;
	};

	struct Graph {
		String name;
		int member = -1;
		LocalVector<GraphNode> nodes;
	};

	enum MemberKind {
		MEMBER_HEADER,
		MEMBER_CLASS,
		MEMBER_SIGNAL,
		MEMBER_CONSTANT,
		MEMBER_ENUM,
		MEMBER_VARIABLE,
		MEMBER_FUNCTION,
		MEMBER_ACCESSOR,
		MEMBER_GROUP,
	};

	struct Member {
		MemberKind kind = MEMBER_FUNCTION;
		String name;
		String detail;
		Variant::Type type = Variant::NIL;
		int parent = -1; // Inner class or property it belongs to.
		int graph = -1;
		int start = -1;
		int end = -1;
		int name_start = -1;
		int name_end = -1;
		int block_start = -1;
		int block_end = -1;
		bool own_lines = true;
	};

	struct Edit {
		int start = 0;
		int end = 0;
		String text;
	};

private:
	friend struct HEBlueprintBuilder;

	String source;
	String path;
	String base_class;
	String error_message;
	int error_line = -1;
	bool resolve_types = false;
	LocalVector<Graph> graphs;
	LocalVector<Member> members;

	Error _fail(const String &p_message);
	Error _commit(const String &p_source);
	Error _apply(LocalVector<Edit> &p_edits);
	Error _rename(int p_offset, const String &p_name);
	Error _set_operator(int p_graph, int p_node, int p_field, const String &p_operator);
	Error _expand_branch(int p_graph, int p_node, int p_branch);
	Error _expand_statement(int p_graph, int p_node);
	Error _get_insertion(int p_graph, int p_node, int p_branch, int p_index, const String &p_text, LocalVector<Edit> &r_edits);
	void _get_removal(int p_graph, const LocalVector<int> &p_nodes, LocalVector<Edit> &r_edits) const;
	String _line_indent(int p_offset) const;

public:
	// Reads the source again. On failure there are no graphs and the error tells where it can't be parsed.
	Error set_source(const String &p_source, const String &p_path = String(), bool p_resolve_types = false);
	const String &get_source() const { return source; }
	const String &get_error() const { return error_message; }
	int get_error_line() const { return error_line; }
	const String &get_base_class() const { return base_class; }

	const LocalVector<Graph> &get_graphs() const { return graphs; }
	const LocalVector<Member> &get_members() const { return members; }
	int get_line(int p_offset) const;
	String get_indent_unit() const;

	// Every edit leaves the source untouched and sets the error if it can't be done.
	Error set_field(int p_graph, int p_node, int p_field, const String &p_text);
	Error connect_value(int p_graph, int p_from, int p_output, int p_to, int p_field);
	Error insert_statement(int p_graph, int p_node, int p_branch, int p_index, const String &p_text);
	Error move_statement(int p_graph, int p_statement, int p_node, int p_branch, int p_index);
	Error remove_nodes(int p_graph, const LocalVector<int> &p_nodes);
	Error add_branch(int p_graph, int p_node);

	String get_node_text(int p_graph, int p_node) const;
	Error set_node_text(int p_graph, int p_node, const String &p_text);
	String get_nodes_text(int p_graph, const LocalVector<int> &p_nodes) const;

	String get_member_text(int p_member) const;
	Error set_member_text(int p_member, const String &p_text);
	Error rename_member(int p_member, const String &p_name);
	Error remove_member(int p_member);
	Error add_member(MemberKind p_kind, const String &p_text, int p_parent = -1);
	String get_unique_name(const String &p_base) const;

	static bool is_atomic(const String &p_expression);
	static String reindent(const String &p_text, const String &p_from, const String &p_to);
};
