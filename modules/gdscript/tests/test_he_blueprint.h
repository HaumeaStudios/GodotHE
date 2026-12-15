/**************************************************************************/
/*  test_he_blueprint.h                                                   */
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

#ifdef TOOLS_ENABLED

#include "../editor/blueprint/he_blueprint.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "tests/test_macros.h"

namespace TestHEBlueprint {

static void find_scripts(const String &p_dir, Vector<String> &r_scripts) {
	Ref<DirAccess> dir = DirAccess::open(p_dir);
	ERR_FAIL_COND(dir.is_null());
	for (const String &name : dir->get_directories()) {
		if (name != "completion" && name != "lsp" && name != "errors") {
			find_scripts(p_dir.path_join(name), r_scripts);
		}
	}
	for (const String &name : dir->get_files()) {
		if (name.has_extension("gd")) {
			r_scripts.push_back(p_dir.path_join(name));
		}
	}
}

static int find_node(const HEBlueprint &p_blueprint, int p_graph, HEBlueprint::NodeKind p_kind, int p_skip = 0) {
	const LocalVector<HEBlueprint::GraphNode> &nodes = p_blueprint.get_graphs()[p_graph].nodes;
	for (uint32_t i = 0; i < nodes.size(); i++) {
		if (nodes[i].kind == p_kind && p_skip-- == 0) {
			return i;
		}
	}
	return -1;
}

static int find_field(const HEBlueprint &p_blueprint, int p_graph, int p_node, const String &p_label) {
	const LocalVector<HEBlueprint::Field> &fields = p_blueprint.get_graphs()[p_graph].nodes[p_node].fields;
	for (uint32_t i = 0; i < fields.size(); i++) {
		if (fields[i].label == p_label) {
			return i;
		}
	}
	return -1;
}

static LocalVector<int> one(int p_id) {
	LocalVector<int> result;
	result.push_back(p_id);
	return result;
}

TEST_CASE("[Modules][GDScript][HEBlueprint] Any script opens as graphs and every part can be edited") {
	Vector<String> scripts;
	find_scripts("modules/gdscript/tests/scripts", scripts);
	int opened = 0;
	int fields = 0;
	int statements = 0;
	for (const String &path : scripts) {
		const String source = FileAccess::get_file_as_string(path);
		HEBlueprint blueprint;
		if (blueprint.set_source(source, path) != OK) {
			continue; // Tests of parser errors that are not in the errors folder.
		}
		opened++;
		CHECK(blueprint.get_source() == source);

		for (uint32_t g = 0; g < blueprint.get_graphs().size(); g++) {
			const HEBlueprint::Graph graph = blueprint.get_graphs()[g];
			for (uint32_t n = 0; n < graph.nodes.size(); n++) {
				const HEBlueprint::GraphNode &node = graph.nodes[n];
				const String where = vformat("%s:%d %s \"%s\"", path, blueprint.get_line(node.start) + 1, node.title, source.substr(node.start, MIN(80, node.end - node.start)));

				if (!node.statement) {
					HEBlueprint value;
					// The body of a function in parentheses can't close them on its own line.
					if (node.title != "Lambda") {
						CHECK_MESSAGE(value.set_source("func _t():\n\treturn (" + source.substr(node.start, node.end - node.start) + ")\n") == OK, where);
					}
				}
				for (uint32_t f = 0; f < node.fields.size(); f++) {
					const HEBlueprint::Field &field = node.fields[f];
					if (field.kind != HEBlueprint::FIELD_EXPRESSION) {
						continue;
					}
					fields++;
					HEBlueprint edited = blueprint;
					CHECK_MESSAGE(edited.set_field(g, n, f, "he_value") == OK, vformat("%s / %s: %s", where, field.label, edited.get_error()));
					if (field.remove_start >= 0) {
						edited = blueprint;
						CHECK_MESSAGE(edited.set_field(g, n, f, "") == OK, vformat("%s / remove %s: %s", where, field.label, edited.get_error()));
					}
				}
				if (!node.statement || n == 0) {
					continue;
				}
				statements++;

				HEBlueprint edited = blueprint;
				CHECK_MESSAGE(edited.remove_nodes(g, one(n)) == OK, vformat("%s / remove: %s", where, edited.get_error()));

				edited = blueprint;
				CHECK_MESSAGE(edited.insert_statement(g, node.parent, node.branch, node.index + 1, "he_call()") == OK, vformat("%s / insert: %s", where, edited.get_error()));
				CHECK_MESSAGE(edited.get_source().count("he_call()") == 1, where);
				if (node.own_lines) {
					int added = -1;
					for (uint32_t i = 0; i < edited.get_graphs()[g].nodes.size(); i++) {
						if (edited.get_graphs()[g].nodes[i].title == "he_call") {
							added = i;
						}
					}
					REQUIRE_MESSAGE(added > 0, where);
					CHECK_MESSAGE(edited.get_graphs()[g].nodes[added].parent == node.parent, where);
					CHECK_MESSAGE(edited.remove_nodes(g, one(added)) == OK, vformat("%s / remove inserted: %s", where, edited.get_error()));
					CHECK_MESSAGE(edited.get_source() == source, where);

					edited = blueprint;
					CHECK_MESSAGE(edited.set_node_text(g, n, "# Note.\n" + edited.get_node_text(g, n)) == OK, vformat("%s / text: %s", where, edited.get_error()));
				}
				for (uint32_t b = 0; b < node.branches.size(); b++) {
					edited = blueprint;
					CHECK_MESSAGE(edited.insert_statement(g, n, b, 0, "if he_call():\n\tpass") == OK, vformat("%s / insert in branch %d: %s", where, b, edited.get_error()));
				}
				if (node.kind == HEBlueprint::NODE_IF || node.kind == HEBlueprint::NODE_MATCH) {
					edited = blueprint;
					CHECK_MESSAGE(edited.add_branch(g, n) == OK, vformat("%s / add branch: %s", where, edited.get_error()));
				}
				if (node.index > 0 && node.kind != HEBlueprint::NODE_VARIABLE && node.kind != HEBlueprint::NODE_CONSTANT) {
					edited = blueprint;
					CHECK_MESSAGE(edited.move_statement(g, n, node.parent, node.branch, 0) == OK, vformat("%s / move: %s", where, edited.get_error()));
				}
			}
		}
		for (uint32_t m = 0; m < blueprint.get_members().size(); m++) {
			HEBlueprint edited = blueprint;
			CHECK(edited.set_member_text(m, edited.get_member_text(m)) == OK);
			CHECK(edited.get_source() == source);
		}
	}
	MESSAGE(vformat("%d scripts, %d fields and %d statements edited.", opened, fields, statements));
	CHECK(opened > 200);
}

TEST_CASE("[Modules][GDScript][HEBlueprint] Edits change only what they should") {
	const String source = R"(# License.
extends Node

## How fast it goes.
var speed := 3.0 # In meters.


# Moves things.
func move(delta: float, target):
	# First the distance.
	var distance = speed * delta # Keep me.

	if distance > 1.0 and target: go(distance)
	elif target:
		# Nothing to do.
		pass
	for i in 3:
		go(i)
		print("a", "b")


func go(amount):
	pass
)";
	HEBlueprint blueprint;
	REQUIRE(blueprint.set_source(source) == OK);
	REQUIRE(blueprint.get_graphs().size() == 2);
	CHECK(blueprint.get_base_class() == "Node");

	SUBCASE("Structure") {
		const HEBlueprint::GraphNode &entry = blueprint.get_graphs()[0].nodes[0];
		CHECK(entry.outputs.size() == 2);
		CHECK(entry.branches[0].statements.size() == 3);
		const HEBlueprint::GraphNode &variable = blueprint.get_graphs()[0].nodes[entry.branches[0].statements[0]];
		CHECK(variable.comment == "First the distance.\nKeep me.");
		const HEBlueprint::GraphNode &conditional = blueprint.get_graphs()[0].nodes[entry.branches[0].statements[1]];
		REQUIRE(conditional.branches.size() == 3);
		CHECK(conditional.branches[0].inline_body);
		HEBlueprint comments;
		CHECK(comments.set_source("func f():\n\t# Above.\n\tif f(): # Header.\n\t\tf() # Inside.\n") == OK);
		CHECK(comments.get_graphs()[0].nodes[1].comment == "Above.\nHeader.");
		CHECK(comments.get_graphs()[0].nodes[comments.get_graphs()[0].nodes[1].branches[0].statements[0]].comment == "Inside.");
		CHECK_FALSE(conditional.branches[2].present);
		CHECK(blueprint.get_graphs()[1].nodes[0].branches[0].pass_start >= 0);
	}
	SUBCASE("Renaming a local follows its uses") {
		const int node = find_node(blueprint, 0, HEBlueprint::NODE_VARIABLE);
		CHECK(blueprint.set_field(0, node, find_field(blueprint, 0, node, "Name"), "gap") == OK);
		CHECK(blueprint.get_source() == source.replace("var distance", "var gap").replace("distance > 1.0", "gap > 1.0").replace("go(distance)", "go(gap)"));
	}
	SUBCASE("Renaming a function follows its calls") {
		int member = -1;
		for (uint32_t i = 0; i < blueprint.get_members().size(); i++) {
			if (blueprint.get_members()[i].name == "go") {
				member = i;
			}
		}
		CHECK(blueprint.rename_member(member, "walk") == OK);
		CHECK(blueprint.get_source() == source.replace("go(", "walk("));
	}
	SUBCASE("Parentheses keep the meaning") {
		const int node = find_node(blueprint, 0, HEBlueprint::NODE_OPERATOR);
		CHECK(blueprint.set_field(0, node, find_field(blueprint, 0, node, "A"), "speed + 1") == OK);
		CHECK(blueprint.get_source() == source.replace("speed * delta", "(speed + 1) * delta"));
	}
	SUBCASE("Inserting in a block without a body line") {
		const int node = find_node(blueprint, 0, HEBlueprint::NODE_IF);
		CHECK(blueprint.insert_statement(0, node, 0, 1, "go(2)") == OK);
		CHECK(blueprint.get_source() == source.replace("target: go(distance)", "target:\n\t\tgo(distance)\n\t\tgo(2)"));
	}
	SUBCASE("Adding the missing else") {
		const int node = find_node(blueprint, 0, HEBlueprint::NODE_IF);
		CHECK(blueprint.insert_statement(0, node, 2, 0, "go(2)") == OK);
		CHECK(blueprint.get_source() == source.replace("\tfor i", "\telse:\n\t\tgo(2)\n\tfor i"));
	}
	SUBCASE("Replacing a lone pass") {
		CHECK(blueprint.insert_statement(1, 0, 0, 0, "print(amount)\nreturn") == OK);
		CHECK(blueprint.get_source() == source.replace("(amount):\n\tpass", "(amount):\n\tprint(amount)\n\treturn"));
	}
	SUBCASE("Moving a statement takes its comment along") {
		const int loop = find_node(blueprint, 0, HEBlueprint::NODE_FOR);
		CHECK(blueprint.move_statement(0, find_node(blueprint, 0, HEBlueprint::NODE_VARIABLE), loop, 0, 0) == OK);
		const String line = "# First the distance.\n\tvar distance = speed * delta # Keep me.\n";
		CHECK(blueprint.get_source() == source.replace("\t" + line, "").replace("in 3:\n", "in 3:\n\t\t" + line.replace("\n\t", "\n\t\t")));
	}
	SUBCASE("Emptying a block leaves a pass") {
		const int loop = find_node(blueprint, 0, HEBlueprint::NODE_FOR);
		LocalVector<int> all(blueprint.get_graphs()[0].nodes[loop].branches[0].statements);
		CHECK(blueprint.remove_nodes(0, all) == OK);
		CHECK(blueprint.get_source() == source.replace("\t\tgo(i)\n\t\tprint(\"a\", \"b\")\n", "\t\tpass\n"));
	}
	SUBCASE("Arguments come and go") {
		int node = -1;
		for (uint32_t i = 0; i < blueprint.get_graphs()[0].nodes.size(); i++) {
			if (blueprint.get_graphs()[0].nodes[i].title == "print") {
				node = i;
			}
		}
		CHECK(blueprint.set_field(0, node, 0, "") == OK);
		CHECK(blueprint.get_source().contains("print(\"b\")"));
		CHECK(blueprint.set_field(0, node, 1, "i") == OK);
		CHECK(blueprint.get_source().contains("print(\"b\", i)"));
	}
	SUBCASE("Parameters") {
		CHECK(blueprint.set_field(0, 0, find_field(blueprint, 0, 0, "New Parameter"), "extra := 2") == OK);
		CHECK(blueprint.get_source().contains("(delta: float, target, extra := 2):"));
		CHECK(blueprint.set_field(0, 0, find_field(blueprint, 0, 0, "Returns"), "void") == OK);
		CHECK(blueprint.get_source().contains("extra := 2) -> void:"));
		CHECK(blueprint.set_field(0, 0, 0, "") == OK);
		CHECK(blueprint.get_source().contains("func move(target, extra := 2) -> void:"));
	}
	SUBCASE("Members") {
		CHECK(blueprint.add_member(HEBlueprint::MEMBER_VARIABLE, "var health := 10") == OK);
		CHECK(blueprint.get_source() == source.replace("# In meters.\n", "# In meters.\nvar health := 10\n"));
		CHECK(blueprint.add_member(HEBlueprint::MEMBER_FUNCTION, "func stop():\n\tpass") == OK);
		CHECK(blueprint.get_source().ends_with("func go(amount):\n\tpass\n\n\nfunc stop():\n\tpass\n"));
		CHECK(blueprint.remove_member(blueprint.get_members().size() - 1) == OK);
		CHECK(blueprint.get_source() == source.replace("# In meters.\n", "# In meters.\nvar health := 10\n"));
	}
	SUBCASE("An edit that would break the script does nothing") {
		const int node = find_node(blueprint, 0, HEBlueprint::NODE_IF);
		CHECK(blueprint.set_field(0, node, 0, "1 +") != OK);
		CHECK_FALSE(blueprint.get_error().is_empty());
		CHECK(blueprint.get_source() == source);
	}
}

} // namespace TestHEBlueprint

#endif // TOOLS_ENABLED
