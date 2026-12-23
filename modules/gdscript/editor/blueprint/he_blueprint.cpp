/**************************************************************************/
/*  he_blueprint.cpp                                                      */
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

#include "he_blueprint.h"

#include "../../gdscript_analyzer.h"
#include "../../gdscript_parser.h"
#include "../../gdscript_utility_functions.h"

#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"

typedef GDScriptParser P;

enum {
	TEXT_CODE,
	TEXT_STRING,
	TEXT_COMMENT,
};

// Tells code, strings and comments apart, one byte for each character.
static LocalVector<uint8_t> _classify(const String &p_source) {
	LocalVector<uint8_t> mask;
	const int length = p_source.length();
	mask.resize(length);
	const char32_t *text = p_source.ptr();
	int i = 0;
	while (i < length) {
		const char32_t c = text[i];
		if (c == '#') {
			while (i < length && text[i] != '\n') {
				mask[i++] = TEXT_COMMENT;
			}
		} else if (c == '"' || c == '\'') {
			const bool triple = i + 2 < length && text[i + 1] == c && text[i + 2] == c;
			const int quotes = triple ? 3 : 1;
			for (int j = 0; j < quotes; j++) {
				mask[i++] = TEXT_STRING;
			}
			while (i < length) {
				if (text[i] == '\\') {
					mask[i++] = TEXT_STRING;
					if (i < length) {
						mask[i++] = TEXT_STRING;
					}
				} else if (text[i] == c && (!triple || (i + 2 < length && text[i + 1] == c && text[i + 2] == c))) {
					for (int j = 0; j < quotes; j++) {
						mask[i++] = TEXT_STRING;
					}
					break;
				} else {
					mask[i++] = TEXT_STRING;
				}
			}
		} else {
			mask[i++] = TEXT_CODE;
		}
	}
	return mask;
}

// Without a last line break the parser gives wrong positions for the last word.
static String _close(const String &p_source) {
	return p_source.ends_with("\n") ? p_source : p_source + "\n";
}

static bool _is_space(char32_t p_char) {
	return p_char == ' ' || p_char == '\t' || p_char == '\n' || p_char == '\r' || p_char == '\\';
}

struct TextSpan {
	int start = -1;
	int end = -1;
};

// Text with its classification, and the searches over the code that skip strings and comments.
struct HEBlueprintText {
	String source;
	LocalVector<uint8_t> mask;
	LocalVector<int> lines;

	HEBlueprintText(const String &p_source) {
		source = p_source;
		mask = _classify(source);
		lines.push_back(0);
		for (int i = 0; i < source.length(); i++) {
			if (source[i] == '\n') {
				lines.push_back(i + 1);
			}
		}
	}

	bool is_filler(int p_offset) const {
		return mask[p_offset] == TEXT_COMMENT || (mask[p_offset] == TEXT_CODE && _is_space(source[p_offset]));
	}

	// The closest code before the offset, or -1.
	int previous(int p_offset) const {
		int i = p_offset - 1;
		while (i >= 0 && is_filler(i)) {
			i--;
		}
		return i;
	}

	// The closest code from the offset on, or the end of the text.
	int next(int p_offset) const {
		int i = p_offset;
		while (i < source.length() && is_filler(i)) {
			i++;
		}
		return i;
	}

	bool is_code(int p_offset, char32_t p_char) const {
		return p_offset >= 0 && p_offset < source.length() && mask[p_offset] == TEXT_CODE && source[p_offset] == p_char;
	}

	int get_offset(int p_line, int p_column) const {
		const int line = CLAMP(p_line - 1, 0, int(lines.size()) - 1);
		return MIN(lines[line] + p_column - 1, source.length());
	}

	int get_line_index(int p_offset) const {
		int from = 0;
		int to = lines.size();
		while (to - from > 1) {
			const int middle = (from + to) / 2;
			if (lines[middle] <= p_offset) {
				from = middle;
			} else {
				to = middle;
			}
		}
		return from;
	}

	int get_line_start(int p_offset) const {
		return lines[get_line_index(p_offset)];
	}

	// Start of the line after the one of the offset.
	int get_line_end(int p_offset) const {
		const uint32_t line = get_line_index(p_offset) + 1;
		return line < lines.size() ? lines[line] : source.length();
	}

	bool is_comment_line(uint32_t p_line) const {
		if (p_line >= lines.size()) {
			return false;
		}
		int i = lines[p_line];
		while (i < source.length() && mask[i] == TEXT_CODE && (source[i] == ' ' || source[i] == '\t')) {
			i++;
		}
		return i < source.length() && mask[i] == TEXT_COMMENT;
	}

	String get_indent(int p_offset) const {
		const int start = get_line_start(p_offset);
		int i = start;
		while (i < source.length() && (source[i] == ' ' || source[i] == '\t')) {
			i++;
		}
		return source.substr(start, i - start);
	}

	String get(const TextSpan &p_span) const {
		return source.substr(p_span.start, p_span.end - p_span.start);
	}

	// Whether these parentheses only group, as opposed to being those of a call.
	bool is_grouping(int p_offset) const {
		int i = p_offset - 1;
		while (i >= 0 && mask[i] == TEXT_CODE && (source[i] == ' ' || source[i] == '\t')) {
			i--;
		}
		if (i < 0 || mask[i] == TEXT_COMMENT || source[i] == '\n') {
			return true;
		}
		if (mask[i] == TEXT_STRING || source[i] == ')' || source[i] == ']') {
			return false;
		}
		int start = i + 1;
		while (start > 0 && is_unicode_identifier_continue(source[start - 1])) {
			start--;
		}
		if (start == i + 1) {
			return true;
		}
		int before = start - 1;
		while (before >= 0 && mask[before] == TEXT_CODE && _is_space(source[before])) {
			before--;
		}
		if (is_code(before, '.')) {
			return false; // A method named like a keyword, as in `String.match()`.
		}
		const String word = source.substr(start, i + 1 - start);
		for (const char *keyword : { "if", "elif", "else", "while", "return", "not", "and", "or", "in", "is", "as", "await", "when", "match" }) {
			if (word == keyword) {
				return true;
			}
		}
		return false;
	}

	TextSpan expand_group(TextSpan p_span) const {
		while (true) {
			const int open = previous(p_span.start);
			const int close = next(p_span.end);
			if (!is_code(open, '(') || !is_code(close, ')') || !is_grouping(open)) {
				return p_span;
			}
			p_span.start = open;
			p_span.end = close + 1;
		}
	}

	// The parser drops grouping parentheses, which leaves the ends of some nodes unbalanced.
	TextSpan balance(TextSpan p_span) const {
		while (p_span.end > p_span.start && is_filler(p_span.end - 1)) {
			p_span.end--;
		}
		while (p_span.start < p_span.end && is_filler(p_span.start)) {
			p_span.start++;
		}
		int depth = 0;
		int missing = 0;
		for (int i = p_span.start; i < p_span.end; i++) {
			if (mask[i] != TEXT_CODE) {
				continue;
			}
			if (source[i] == '(') {
				depth++;
			} else if (source[i] == ')') {
				if (depth == 0) {
					missing++;
				} else {
					depth--;
				}
			}
		}
		for (; missing > 0; missing--) {
			const int open = previous(p_span.start);
			if (!is_code(open, '(')) {
				break;
			}
			p_span.start = open;
		}
		for (; depth > 0; depth--) {
			const int close = next(p_span.end);
			if (!is_code(close, ')')) {
				break;
			}
			p_span.end = close + 1;
		}
		return p_span;
	}

	TextSpan get_span(const P::Node *p_node) const {
		TextSpan span;
		span.start = get_offset(p_node->start_line, p_node->start_column);
		span.end = MAX(span.start, get_offset(p_node->end_line, p_node->end_column));
		return balance(span);
	}
};

String HEBlueprint::reindent(const String &p_text, const String &p_from, const String &p_to) {
	const HEBlueprintText text(p_text);
	String result;
	for (uint32_t i = 0; i < text.lines.size(); i++) {
		const int start = text.lines[i];
		const int end = i + 1 < text.lines.size() ? text.lines[i + 1] : p_text.length();
		const String line = p_text.substr(start, end - start);
		const bool in_string = start > 0 && start < p_text.length() && text.mask[start] == TEXT_STRING && text.mask[start - 1] == TEXT_STRING;
		if (!in_string && !line.strip_edges().is_empty() && line.begins_with(p_from)) {
			result += p_to + line.substr(p_from.length());
		} else {
			result += line;
		}
	}
	return result;
}

/* Reading. */

// The function returns whether to go on with what the node contains.
template <typename F>
static void _visit(const P::Node *p_node, F &p_function) {
	if (!p_node || !p_function(p_node)) {
		return;
	}
	for (const P::AnnotationNode *annotation : p_node->annotations) {
		for (const P::ExpressionNode *argument : annotation->arguments) {
			_visit(argument, p_function);
		}
	}
	const auto visit_function = [&](const P::FunctionNode *p_target) {
		if (!p_target) {
			return;
		}
		for (const P::ParameterNode *parameter : p_target->parameters) {
			_visit(parameter, p_function);
		}
		_visit(p_target->rest_parameter, p_function);
		_visit(p_target->return_type, p_function);
		_visit(p_target->body, p_function);
	};
	switch (p_node->type) {
		case P::Node::ARRAY: {
			for (const P::ExpressionNode *element : static_cast<const P::ArrayNode *>(p_node)->elements) {
				_visit(element, p_function);
			}
		} break;
		case P::Node::ASSERT: {
			_visit(static_cast<const P::AssertNode *>(p_node)->condition, p_function);
			_visit(static_cast<const P::AssertNode *>(p_node)->message, p_function);
		} break;
		case P::Node::ASSIGNMENT: {
			_visit(static_cast<const P::AssignmentNode *>(p_node)->assignee, p_function);
			_visit(static_cast<const P::AssignmentNode *>(p_node)->assigned_value, p_function);
		} break;
		case P::Node::AWAIT: {
			_visit(static_cast<const P::AwaitNode *>(p_node)->to_await, p_function);
		} break;
		case P::Node::BINARY_OPERATOR: {
			_visit(static_cast<const P::BinaryOpNode *>(p_node)->left_operand, p_function);
			_visit(static_cast<const P::BinaryOpNode *>(p_node)->right_operand, p_function);
		} break;
		case P::Node::CALL: {
			const P::CallNode *call = static_cast<const P::CallNode *>(p_node);
			if (!call->is_super) { // The name of a method of the parent class.
				_visit(call->callee, p_function);
			}
			for (const P::ExpressionNode *argument : call->arguments) {
				_visit(argument, p_function);
			}
		} break;
		case P::Node::CAST: {
			_visit(static_cast<const P::CastNode *>(p_node)->operand, p_function);
			_visit(static_cast<const P::CastNode *>(p_node)->cast_type, p_function);
		} break;
		case P::Node::CLASS: {
			for (const P::ClassNode::Member &member : static_cast<const P::ClassNode *>(p_node)->members) {
				if (member.type == P::ClassNode::Member::ENUM_VALUE) {
					_visit(member.enum_value.custom_value, p_function);
				} else if (member.type != P::ClassNode::Member::GROUP) {
					_visit(member.get_source_node(), p_function);
				}
			}
		} break;
		case P::Node::CONSTANT:
		case P::Node::PARAMETER:
		case P::Node::VARIABLE: {
			const P::AssignableNode *assignable = static_cast<const P::AssignableNode *>(p_node);
			_visit(assignable->datatype_specifier, p_function);
			_visit(assignable->initializer, p_function);
			if (p_node->type == P::Node::VARIABLE) {
				const P::VariableNode *variable = static_cast<const P::VariableNode *>(p_node);
				if (variable->property == P::VariableNode::PROP_INLINE) {
					visit_function(variable->setter);
					visit_function(variable->getter);
				} else if (variable->property == P::VariableNode::PROP_SETGET) {
					_visit(variable->setter_pointer, p_function);
					_visit(variable->getter_pointer, p_function);
				}
			}
		} break;
		case P::Node::DICTIONARY: {
			const P::DictionaryNode *dictionary = static_cast<const P::DictionaryNode *>(p_node);
			for (const P::DictionaryNode::Pair &pair : dictionary->elements) {
				if (dictionary->style == P::DictionaryNode::PYTHON_DICT) {
					_visit(pair.key, p_function);
				}
				_visit(pair.value, p_function);
			}
		} break;
		case P::Node::ENUM: {
			for (const P::EnumNode::Value &value : static_cast<const P::EnumNode *>(p_node)->values) {
				_visit(value.custom_value, p_function);
			}
		} break;
		case P::Node::FOR: {
			const P::ForNode *loop = static_cast<const P::ForNode *>(p_node);
			_visit(loop->datatype_specifier, p_function);
			_visit(loop->list, p_function);
			_visit(loop->loop, p_function);
		} break;
		case P::Node::FUNCTION: {
			visit_function(static_cast<const P::FunctionNode *>(p_node));
		} break;
		case P::Node::IF: {
			_visit(static_cast<const P::IfNode *>(p_node)->condition, p_function);
			_visit(static_cast<const P::IfNode *>(p_node)->true_block, p_function);
			_visit(static_cast<const P::IfNode *>(p_node)->false_block, p_function);
		} break;
		case P::Node::LAMBDA: {
			visit_function(static_cast<const P::LambdaNode *>(p_node)->function);
		} break;
		case P::Node::MATCH: {
			_visit(static_cast<const P::MatchNode *>(p_node)->test, p_function);
			for (const P::MatchBranchNode *branch : static_cast<const P::MatchNode *>(p_node)->branches) {
				_visit(branch, p_function);
			}
		} break;
		case P::Node::MATCH_BRANCH: {
			const P::MatchBranchNode *branch = static_cast<const P::MatchBranchNode *>(p_node);
			for (const P::PatternNode *pattern : branch->patterns) {
				_visit(pattern, p_function);
			}
			_visit(branch->guard_body, p_function);
			_visit(branch->block, p_function);
		} break;
		case P::Node::PATTERN: {
			const P::PatternNode *pattern = static_cast<const P::PatternNode *>(p_node);
			if (pattern->pattern_type == P::PatternNode::PT_EXPRESSION) {
				_visit(pattern->expression, p_function);
			}
			for (const P::PatternNode *element : pattern->array) {
				_visit(element, p_function);
			}
			for (const P::PatternNode::Pair &pair : pattern->dictionary) {
				_visit(pair.key, p_function);
				_visit(pair.value_pattern, p_function);
			}
		} break;
		case P::Node::PRELOAD: {
			_visit(static_cast<const P::PreloadNode *>(p_node)->path, p_function);
		} break;
		case P::Node::RETURN: {
			_visit(static_cast<const P::ReturnNode *>(p_node)->return_value, p_function);
		} break;
		case P::Node::SIGNAL: {
			for (const P::ParameterNode *parameter : static_cast<const P::SignalNode *>(p_node)->parameters) {
				_visit(parameter, p_function);
			}
		} break;
		case P::Node::SUBSCRIPT: {
			const P::SubscriptNode *subscript = static_cast<const P::SubscriptNode *>(p_node);
			_visit(subscript->base, p_function);
			if (!subscript->is_attribute) {
				_visit(subscript->index, p_function);
			}
		} break;
		case P::Node::SUITE: {
			for (const P::Node *statement : static_cast<const P::SuiteNode *>(p_node)->statements) {
				_visit(statement, p_function);
			}
		} break;
		case P::Node::TERNARY_OPERATOR: {
			_visit(static_cast<const P::TernaryOpNode *>(p_node)->true_expr, p_function);
			_visit(static_cast<const P::TernaryOpNode *>(p_node)->condition, p_function);
			_visit(static_cast<const P::TernaryOpNode *>(p_node)->false_expr, p_function);
		} break;
		case P::Node::TYPE: {
			const P::TypeNode *type = static_cast<const P::TypeNode *>(p_node);
			if (!type->type_chain.is_empty()) {
				_visit(type->type_chain[0], p_function);
			}
			for (const P::TypeNode *container : type->container_types) {
				_visit(container, p_function);
			}
		} break;
		case P::Node::TYPE_TEST: {
			_visit(static_cast<const P::TypeTestNode *>(p_node)->operand, p_function);
			_visit(static_cast<const P::TypeTestNode *>(p_node)->test_type, p_function);
		} break;
		case P::Node::UNARY_OPERATOR: {
			_visit(static_cast<const P::UnaryOpNode *>(p_node)->operand, p_function);
		} break;
		case P::Node::WHILE: {
			_visit(static_cast<const P::WhileNode *>(p_node)->condition, p_function);
			_visit(static_cast<const P::WhileNode *>(p_node)->loop, p_function);
		} break;
		default:
			break;
	}
}

// What an identifier refers to inside its function, or null if it is not a local.
static const P::Node *_get_local(const P::IdentifierNode *p_identifier) {
	switch (p_identifier->source) {
		case P::IdentifierNode::FUNCTION_PARAMETER:
			return p_identifier->parameter_source;
		case P::IdentifierNode::LOCAL_VARIABLE:
			return p_identifier->variable_source;
		case P::IdentifierNode::LOCAL_CONSTANT:
			return p_identifier->constant_source;
		case P::IdentifierNode::LOCAL_ITERATOR:
		case P::IdentifierNode::LOCAL_BIND:
			return p_identifier->bind_source;
		default:
			return nullptr;
	}
}

static Variant::Type _get_type(const P::DataType &p_type) {
	switch (p_type.kind) {
		case P::DataType::BUILTIN:
			return p_type.builtin_type;
		case P::DataType::NATIVE:
		case P::DataType::SCRIPT:
		case P::DataType::CLASS:
			return Variant::OBJECT;
		case P::DataType::ENUM:
			return Variant::INT;
		default:
			return Variant::NIL;
	}
}

static String _get_type_name(const P::DataType &p_type) {
	return p_type.is_set() && !p_type.is_variant() ? p_type.to_string() : String();
}

static bool _is_plain(const P::ExpressionNode *p_expression) {
	switch (p_expression->type) {
		case P::Node::LITERAL:
		case P::Node::IDENTIFIER:
		case P::Node::SELF:
		case P::Node::GET_NODE:
		case P::Node::PRELOAD:
			return true;
		case P::Node::SUBSCRIPT: {
			const P::SubscriptNode *subscript = static_cast<const P::SubscriptNode *>(p_expression);
			return subscript->is_attribute && subscript->base && _is_plain(subscript->base);
		}
		case P::Node::UNARY_OPERATOR: {
			const P::UnaryOpNode *unary = static_cast<const P::UnaryOpNode *>(p_expression);
			return unary->operation == P::UnaryOpNode::OP_NEGATIVE && unary->operand && unary->operand->type == P::Node::LITERAL;
		}
		case P::Node::ARRAY:
			return static_cast<const P::ArrayNode *>(p_expression)->elements.is_empty();
		case P::Node::DICTIONARY:
			return static_cast<const P::DictionaryNode *>(p_expression)->elements.is_empty();
		case P::Node::CALL: {
			// Values written as a constructor, like `Vector2(0, 1)`.
			const P::CallNode *call = static_cast<const P::CallNode *>(p_expression);
			if (call->is_super || call->get_callee_type() != P::Node::IDENTIFIER || P::get_builtin_type(call->function_name) >= Variant::VARIANT_MAX) {
				return false;
			}
			for (const P::ExpressionNode *argument : call->arguments) {
				if (!argument || argument->type == P::Node::CALL || argument->type == P::Node::IDENTIFIER || !_is_plain(argument)) {
					return false;
				}
			}
			return true;
		}
		default:
			return false;
	}
}

struct HEBlueprintSignature {
	LocalVector<String> names;
	LocalVector<Variant::Type> types;
	bool known = false;
	bool vararg = false;

	void set(const MethodInfo &p_info) {
		known = true;
		vararg = p_info.flags & METHOD_FLAG_VARARG;
		for (const PropertyInfo &argument : p_info.arguments) {
			names.push_back(argument.name);
			types.push_back(argument.type);
		}
	}
};

struct HEBlueprintBuilder {
	HEBlueprint *blueprint = nullptr;
	const HEBlueprintText *text = nullptr;
	const P::ClassNode *current_class = nullptr;
	HEBlueprint::Graph *graph = nullptr;

	struct Origin {
		int node = -1;
		int output = -1;
	};
	struct Use {
		const P::Node *local = nullptr;
		int node = -1;
		int field = -1;
	};
	HashMap<const P::Node *, Origin> origins;
	LocalVector<Use> uses;

	HEBlueprint::GraphNode &node(int p_id) { return graph->nodes[p_id]; }

	int add_node(HEBlueprint::NodeKind p_kind, const TextSpan &p_span, const String &p_path) {
		HEBlueprint::GraphNode result;
		result.kind = p_kind;
		result.start = p_span.start;
		result.end = p_span.end;
		result.path = p_path;
		graph->nodes.push_back(result);
		return graph->nodes.size() - 1;
	}

	int next_row(int p_node) { return ++node(p_node).rows; }

	int add_text_field(int p_node, const String &p_label, HEBlueprint::FieldKind p_kind, const TextSpan &p_span, int p_row) {
		HEBlueprint::Field field;
		field.label = p_label;
		field.kind = p_kind;
		field.start = p_span.start;
		field.end = p_span.end;
		field.text = text->get(p_span);
		field.row = p_row;
		node(p_node).fields.push_back(field);
		return node(p_node).fields.size() - 1;
	}

	int add_missing_field(int p_node, const String &p_label, HEBlueprint::FieldKind p_kind, int p_offset, const String &p_prefix, int p_row) {
		HEBlueprint::Field field;
		field.label = p_label;
		field.kind = p_kind;
		field.start = p_offset;
		field.end = p_offset;
		field.prefix = p_prefix;
		field.present = false;
		field.row = p_row;
		node(p_node).fields.push_back(field);
		return node(p_node).fields.size() - 1;
	}

	int add_expression_field(int p_node, const String &p_label, const P::ExpressionNode *p_expression, bool p_operand, int p_row) {
		if (!p_expression) {
			return -1;
		}
		const TextSpan inner = text->get_span(p_expression);
		const TextSpan outer = text->expand_group(inner);
		const int index = add_text_field(p_node, p_label, HEBlueprint::FIELD_EXPRESSION, outer, p_row);
		HEBlueprint::Field *field = &node(p_node).fields[index];
		field->text = text->get(inner);
		field->operand = p_operand;
		field->type = _get_type(p_expression->type_constraint);
		if (p_expression->type == P::Node::IDENTIFIER) {
			if (const P::Node *local = _get_local(static_cast<const P::IdentifierNode *>(p_expression))) {
				uses.push_back({ local, p_node, index });
			}
		} else if (!_is_plain(p_expression) || field->text.contains_char('\n')) {
			const int from = add_expression(p_expression, p_node, vformat("%s.f%d", node(p_node).path, index));
			field = &node(p_node).fields[index];
			field->from_node = from;
			field->from_output = 0;
		}
		return index;
	}

	void set_removable(int p_node, int p_field, int p_start, int p_end) {
		if (p_field >= 0) {
			node(p_node).fields[p_field].remove_start = p_start;
			node(p_node).fields[p_field].remove_end = p_end;
		}
	}

	int add_output(int p_node, const String &p_label, const String &p_name, const P::DataType &p_type, int p_row, const P::Node *p_local = nullptr) {
		HEBlueprint::Output output;
		output.label = p_label;
		output.name = p_name;
		output.type = _get_type(p_type);
		output.type_name = _get_type_name(p_type);
		output.row = p_row;
		node(p_node).outputs.push_back(output);
		const int index = node(p_node).outputs.size() - 1;
		if (p_local) {
			origins[p_local] = { p_node, index };
		}
		return index;
	}

	HEBlueprintSignature get_signature(const P::CallNode *p_call) {
		HEBlueprintSignature signature;
		const StringName &name = p_call->function_name;
		MethodInfo info;
		if (p_call->is_super || p_call->get_callee_type() == P::Node::IDENTIFIER) {
			if (!p_call->is_super) {
				for (const P::ClassNode *owner = current_class; owner; owner = owner->outer) {
					if (owner->has_function(name)) {
						set_function(signature, owner->get_member(name).function);
						return signature;
					}
				}
				if (Variant::has_utility_function(name)) {
					signature.set(Variant::get_utility_function_info(name));
					return signature;
				}
				if (GDScriptUtilityFunctions::function_exists(name)) {
					signature.set(GDScriptUtilityFunctions::get_function_info(name));
					return signature;
				}
				const Variant::Type type = P::get_builtin_type(name);
				if (type < Variant::VARIANT_MAX) {
					List<MethodInfo> constructors;
					Variant::get_constructor_list(type, &constructors);
					for (const MethodInfo &constructor : constructors) {
						if (constructor.arguments.size() == int64_t(p_call->arguments.size())) {
							signature.set(constructor);
							return signature;
						}
					}
					return signature;
				}
			}
			if (ClassDB::get_method_info(blueprint->base_class, name, &info)) {
				signature.set(info);
			}
			return signature;
		}
		if (p_call->get_callee_type() != P::Node::SUBSCRIPT) {
			return signature;
		}
		const P::SubscriptNode *callee = static_cast<const P::SubscriptNode *>(p_call->callee);
		if (!callee->is_attribute || !callee->base) {
			return signature;
		}
		if (callee->base->type == P::Node::SELF && current_class && current_class->has_function(name)) {
			set_function(signature, current_class->get_member(name).function);
			return signature;
		}
		if (name == SNAME("emit") && callee->base->type == P::Node::IDENTIFIER) {
			const StringName &signal_name = static_cast<const P::IdentifierNode *>(callee->base)->name;
			if (current_class && current_class->has_member(signal_name) && current_class->get_member(signal_name).type == P::ClassNode::Member::SIGNAL) {
				signature.known = true;
				for (const P::ParameterNode *parameter : current_class->get_member(signal_name).signal->parameters) {
					signature.names.push_back(parameter->identifier->name);
					signature.types.push_back(_get_type(parameter->type_constraint));
				}
				return signature;
			}
		}
		const P::DataType &type = callee->base->type_constraint;
		if (type.kind == P::DataType::BUILTIN && Variant::has_builtin_method(type.builtin_type, name)) {
			signature.set(Variant::get_builtin_method_info(type.builtin_type, name));
		} else if (type.kind == P::DataType::CLASS && type.class_type && type.class_type->has_function(name)) {
			set_function(signature, type.class_type->get_member(name).function);
		} else if (type.native_type != StringName() && ClassDB::get_method_info(type.native_type, name, &info)) {
			signature.set(info);
		}
		return signature;
	}

	static void set_function(HEBlueprintSignature &r_signature, const P::FunctionNode *p_function) {
		r_signature.known = true;
		r_signature.vararg = p_function->is_vararg();
		for (const P::ParameterNode *parameter : p_function->parameters) {
			r_signature.names.push_back(parameter->identifier->name);
			r_signature.types.push_back(_get_type(parameter->type_constraint));
		}
	}

	// Fields for a list between brackets, where any element can go away and one more can be added.
	template <typename T>
	void add_list(int p_node, const LocalVector<P::ExpressionNode *> &p_elements, int p_open, int p_close, const T &p_get_label) {
		int previous_end = p_open + 1;
		int first_field = -1;
		int last_end = -1;
		for (uint32_t i = 0; i < p_elements.size(); i++) {
			const int row = next_row(p_node);
			const int field = add_expression_field(p_node, p_get_label(i), p_elements[i], false, row);
			if (field < 0) {
				continue;
			}
			const int start = node(p_node).fields[field].start;
			const int end = node(p_node).fields[field].end;
			if (first_field < 0) {
				first_field = field;
				set_removable(p_node, field, previous_end, end);
			} else {
				if (last_end >= 0 && node(p_node).fields[first_field].remove_end >= 0 && i == 1) {
					node(p_node).fields[first_field].remove_start = node(p_node).fields[first_field].start;
					node(p_node).fields[first_field].remove_end = start;
				}
				set_removable(p_node, field, previous_end, end);
			}
			previous_end = end;
			last_end = end;
		}
		if (p_elements.size() == 1 && first_field >= 0) {
			const int comma = text->next(last_end);
			if (text->is_code(comma, ',')) {
				node(p_node).fields[first_field].remove_end = comma + 1;
			}
		}
		const String label = p_get_label(p_elements.size());
		if (!label.is_empty() && p_close >= 0) {
			add_missing_field(p_node, label, HEBlueprint::FIELD_EXPRESSION, last_end >= 0 ? last_end : p_open + 1, last_end >= 0 ? ", " : "", next_row(p_node));
		}
	}

	// The bracket that matches the one that ends the span.
	int find_open(const TextSpan &p_span) const {
		int depth = 0;
		for (int i = p_span.end - 1; i >= p_span.start; i--) {
			if (text->mask[i] != TEXT_CODE) {
				continue;
			}
			const char32_t c = text->source[i];
			if (c == ')' || c == ']' || c == '}') {
				depth++;
			} else if ((c == '(' || c == '[' || c == '{') && --depth == 0) {
				return i;
			}
		}
		return p_span.start;
	}

	void add_call(int p_node, const P::CallNode *p_call) {
		node(p_node).kind = HEBlueprint::NODE_CALL;
		String title = p_call->function_name;
		if (p_call->is_super) {
			title = "super." + title;
		} else if (p_call->get_callee_type() == P::Node::SUBSCRIPT) {
			const P::SubscriptNode *callee = static_cast<const P::SubscriptNode *>(p_call->callee);
			if (callee->is_attribute) {
				add_expression_field(p_node, "Target", callee->base, true, next_row(p_node));
			} else {
				title = "Call";
				add_expression_field(p_node, "Target", callee, true, next_row(p_node));
			}
		} else if (p_call->get_callee_type() != P::Node::IDENTIFIER) {
			title = "Call";
			add_expression_field(p_node, "Target", p_call->callee, true, next_row(p_node));
		}
		node(p_node).title = title;

		const HEBlueprintSignature signature = get_signature(p_call);
		const TextSpan span = text->get_span(p_call);
		add_list(p_node, p_call->arguments, find_open(span), span.end - 1, [&](uint32_t p_index) {
			if (p_index < signature.names.size()) {
				return signature.names[p_index].is_empty() ? vformat("Argument %d", p_index + 1) : signature.names[p_index];
			}
			return p_index == p_call->arguments.size() && signature.known && !signature.vararg ? String() : vformat("Argument %d", p_index + 1);
		});
		for (uint32_t i = 0, argument = 0; i < node(p_node).fields.size(); i++) {
			HEBlueprint::Field &field = node(p_node).fields[i];
			if (field.kind == HEBlueprint::FIELD_EXPRESSION && field.label != "Target") {
				if (field.type == Variant::NIL && argument < signature.types.size()) {
					field.type = signature.types[argument];
				}
				argument++;
			}
		}
	}

	void add_operator(int p_node, const P::ExpressionNode *p_left, const P::ExpressionNode *p_right, const String &p_left_label, const String &p_right_label, bool p_operand) {
		const TextSpan left = text->expand_group(text->get_span(p_left));
		const TextSpan right = text->expand_group(text->get_span(p_right));
		add_expression_field(p_node, p_left_label, p_left, p_operand, next_row(p_node));
		TextSpan between;
		between.start = text->next(left.end);
		between.end = text->previous(right.start) + 1;
		add_text_field(p_node, String(), HEBlueprint::FIELD_OPERATOR, between, next_row(p_node));
		add_expression_field(p_node, p_right_label, p_right, p_operand, next_row(p_node));
	}

	int add_expression(const P::ExpressionNode *p_expression, int p_parent, const String &p_path) {
		bool negated = false;
		if (p_expression->type == P::Node::UNARY_OPERATOR) {
			// The parser reads `a not in b` and `a is not B` as a negation around the whole text.
			const P::UnaryOpNode *operation = static_cast<const P::UnaryOpNode *>(p_expression);
			if (operation->operation == P::UnaryOpNode::OP_LOGIC_NOT && operation->operand && operation->operand->start_line == operation->start_line && operation->operand->start_column == operation->start_column) {
				p_expression = operation->operand;
				negated = true;
			}
		}
		const TextSpan span = text->get_span(p_expression);
		const int id = add_node(HEBlueprint::NODE_VALUE, span, p_path);
		node(id).statement = false;
		node(id).flows = false;
		node(id).owner = node(p_parent).statement ? p_parent : node(p_parent).owner;
		node(id).parent = p_parent;
		add_output(id, "Value", String(), p_expression->type_constraint, 0);

		switch (p_expression->type) {
			case P::Node::CALL: {
				add_call(id, static_cast<const P::CallNode *>(p_expression));
			} break;
			case P::Node::BINARY_OPERATOR: {
				const P::BinaryOpNode *operation = static_cast<const P::BinaryOpNode *>(p_expression);
				node(id).kind = HEBlueprint::NODE_OPERATOR;
				add_operator(id, operation->left_operand, operation->right_operand, "A", "B", true);
				node(id).title = "Operator";
			} break;
			case P::Node::UNARY_OPERATOR: {
				const P::UnaryOpNode *operation = static_cast<const P::UnaryOpNode *>(p_expression);
				node(id).kind = HEBlueprint::NODE_OPERATOR;
				switch (operation->operation) {
					case P::UnaryOpNode::OP_LOGIC_NOT:
						node(id).title = "Not";
						break;
					case P::UnaryOpNode::OP_NEGATIVE:
						node(id).title = "Negate";
						break;
					case P::UnaryOpNode::OP_COMPLEMENT:
						node(id).title = "Bitwise Not";
						break;
					case P::UnaryOpNode::OP_POSITIVE:
						node(id).title = "Positive";
						break;
				}
				add_expression_field(id, "Value", operation->operand, true, next_row(id));
			} break;
			case P::Node::TERNARY_OPERATOR: {
				const P::TernaryOpNode *ternary = static_cast<const P::TernaryOpNode *>(p_expression);
				node(id).title = "Select";
				add_expression_field(id, "Condition", ternary->condition, true, next_row(id));
				add_expression_field(id, "True", ternary->true_expr, true, next_row(id));
				add_expression_field(id, "False", ternary->false_expr, true, next_row(id));
			} break;
			case P::Node::SUBSCRIPT: {
				const P::SubscriptNode *subscript = static_cast<const P::SubscriptNode *>(p_expression);
				if (subscript->is_attribute) {
					node(id).title = "Get " + String(subscript->attribute->name);
					add_expression_field(id, "Target", subscript->base, true, next_row(id));
				} else {
					node(id).title = "Get Element";
					add_expression_field(id, "Target", subscript->base, true, next_row(id));
					add_expression_field(id, "Index", subscript->index, false, next_row(id));
				}
			} break;
			case P::Node::ARRAY: {
				node(id).title = "Array";
				add_list(id, static_cast<const P::ArrayNode *>(p_expression)->elements, span.start, span.end - 1, [](uint32_t p_index) { return itos(p_index); });
			} break;
			case P::Node::DICTIONARY: {
				const P::DictionaryNode *dictionary = static_cast<const P::DictionaryNode *>(p_expression);
				node(id).title = "Dictionary";
				for (const P::DictionaryNode::Pair &pair : dictionary->elements) {
					if (dictionary->style == P::DictionaryNode::PYTHON_DICT) {
						add_expression_field(id, "Key", pair.key, false, next_row(id));
						add_expression_field(id, "Value", pair.value, false, next_row(id));
					} else {
						add_expression_field(id, text->get(text->get_span(pair.key)), pair.value, false, next_row(id));
					}
				}
			} break;
			case P::Node::CAST: {
				const P::CastNode *cast = static_cast<const P::CastNode *>(p_expression);
				node(id).title = "Cast";
				add_expression_field(id, "Value", cast->operand, true, next_row(id));
				if (cast->cast_type) {
					add_text_field(id, "Type", HEBlueprint::FIELD_TYPE, text->get_span(cast->cast_type), next_row(id));
				}
			} break;
			case P::Node::TYPE_TEST: {
				const P::TypeTestNode *test = static_cast<const P::TypeTestNode *>(p_expression);
				node(id).title = negated ? "Is Not Type" : "Is Type";
				add_expression_field(id, "Value", test->operand, true, next_row(id));
				if (test->test_type) {
					add_text_field(id, "Type", HEBlueprint::FIELD_TYPE, text->get_span(test->test_type), next_row(id));
				}
			} break;
			case P::Node::AWAIT: {
				node(id).title = "Await";
				add_expression_field(id, "Value", static_cast<const P::AwaitNode *>(p_expression)->to_await, true, next_row(id));
			} break;
			default: {
				node(id).kind = HEBlueprint::NODE_CODE;
				node(id).title = p_expression->type == P::Node::LAMBDA ? "Lambda" : "Code";
			} break;
		}
		return id;
	}

	void set_block(int &r_block_start, int &r_block_end, bool &r_own_lines, int p_start, int p_end) const {
		const int first = text->get_line_start(p_start);
		const int previous = text->previous(p_start);
		int following = text->next(p_end);
		r_block_end = text->get_line_end(p_end);
		if (following < r_block_end && text->is_code(following, ';')) {
			following = text->next(following + 1);
		}
		r_own_lines = previous < first && following >= r_block_end;
		r_block_start = first;
		if (r_own_lines) {
			const String indent = text->get_indent(p_start);
			int line = text->get_line_index(p_start);
			while (line > 0 && text->is_comment_line(line - 1) && text->get_indent(text->lines[line - 1]) == indent) {
				const String comment = text->source.substr(text->lines[line - 1] + indent.length(), 10);
				if (comment.begins_with("#region") || comment.begins_with("#endregion")) {
					break;
				}
				line--;
			}
			r_block_start = text->lines[line];
		}
	}

	String get_comment(int p_from, int p_start, int p_end) const {
		Vector<String> comments;
		const auto add_range = [&](int p_range_start, int p_range_end) {
			for (int i = MAX(0, p_range_start); i < p_range_end; i++) {
				if (text->mask[i] == TEXT_COMMENT) {
					int end = i;
					while (end < p_range_end && text->mask[end] == TEXT_COMMENT) {
						end++;
					}
					comments.push_back(text->source.substr(i, end - i).lstrip("#").strip_edges());
					i = end;
				}
			}
		};
		const int from = MAX(p_from, 0);
		// A comment that shares the line with the previous code belongs to that code.
		add_range(from > 0 ? MIN(text->get_line_end(from), p_start) : 0, p_start);
		if (text->next(p_end) >= text->get_line_end(p_end)) {
			add_range(p_end, text->get_line_end(p_end));
		}
		return String("\n").join(comments);
	}

	void add_declaration(int p_node, const P::AssignableNode *p_assignable, const String &p_title) {
		node(p_node).title = p_title;
		const int row = next_row(p_node);
		const TextSpan name = text->get_span(p_assignable->identifier);
		add_text_field(p_node, "Name", HEBlueprint::FIELD_NAME, name, row);
		if (p_assignable->datatype_specifier) {
			const TextSpan type = text->get_span(p_assignable->datatype_specifier);
			const int field = add_text_field(p_node, "Type", HEBlueprint::FIELD_TYPE, type, row);
			set_removable(p_node, field, name.end, type.end);
		} else if (!p_assignable->infer_datatype) {
			add_missing_field(p_node, "Type", HEBlueprint::FIELD_TYPE, name.end, ": ", row);
		}
		add_output(p_node, String(), p_assignable->identifier->name, p_assignable->type_constraint, row, p_assignable);
		if (p_assignable->initializer) {
			const int field = add_expression_field(p_node, "Value", p_assignable->initializer, false, next_row(p_node));
			if (p_assignable->type == P::Node::VARIABLE && !p_assignable->infer_datatype) {
				const int equal = text->previous(node(p_node).fields[field].start);
				set_removable(p_node, field, text->previous(equal) + 1, node(p_node).fields[field].end);
			}
		} else {
			add_missing_field(p_node, "Value", HEBlueprint::FIELD_EXPRESSION, node(p_node).end, " = ", next_row(p_node));
		}
	}

	void add_branch(int p_node, const String &p_label, const P::SuiteNode *p_suite, int p_header, int p_row) {
		HEBlueprint::Branch branch;
		branch.label = p_label;
		branch.row = p_row;
		branch.header = p_header;
		const int index = node(p_node).branches.size();
		node(p_node).branches.push_back(branch);
		add_suite(p_node, index, p_suite);
	}

	TextSpan get_statement_span(const P::Node *p_statement) const {
		TextSpan span = text->get_span(p_statement);
		if (p_statement->is_expression()) {
			span = text->expand_group(span);
		}
		if (!p_statement->annotations.is_empty()) {
			span.start = MIN(span.start, text->get_span(p_statement->annotations.front()->get()).start);
		}
		return span;
	}

	void add_suite(int p_node, int p_branch, const P::SuiteNode *p_suite) {
		if (!p_suite || p_suite->statements.is_empty()) {
			node(p_node).branches[p_branch].present = false;
			return;
		}
		const LocalVector<P::Node *> &statements = p_suite->statements;
		const TextSpan first = get_statement_span(statements[0]);
		const int colon = text->previous(first.start);
		{
			HEBlueprint::Branch &branch = node(p_node).branches[p_branch];
			branch.colon = colon;
			branch.inline_body = text->get_line_index(colon) == text->get_line_index(first.start);
		}
		int previous_end = colon;
		if (statements.size() == 1 && statements[0]->type == P::Node::PASS) {
			if (get_comment(previous_end, first.start, first.end).is_empty()) {
				node(p_node).branches[p_branch].pass_start = first.start;
				node(p_node).branches[p_branch].pass_end = first.end;
				return;
			}
		}
		const String path = node(p_node).path;
		for (uint32_t i = 0; i < statements.size(); i++) {
			TextSpan span = get_statement_span(statements[i]);
			if (i + 1 < statements.size()) {
				const int limit = get_statement_span(statements[i + 1]).start;
				if (span.end > limit) {
					span.end = limit;
					span = text->balance(span);
				}
			}
			const int id = add_node(HEBlueprint::NODE_CODE, span, vformat("%s.%d.%d", path, p_branch, i));
			node(id).parent = p_node;
			node(id).branch = p_branch;
			node(id).index = i;
			node(id).comment = get_comment(previous_end, span.start, span.end);
			set_block(node(id).block_start, node(id).block_end, node(id).own_lines, span.start, span.end);
			node(p_node).branches[p_branch].statements.push_back(id);
			const int comments_start = previous_end;
			previous_end = span.end;
			add_statement(id, statements[i]);
			if (!node(id).branches.is_empty()) {
				// What follows the last line belongs to the statements inside.
				const HEBlueprint::Branch &block = node(id).branches[0];
				node(id).comment = get_comment(comments_start, span.start, block.inline_body ? span.start : block.colon + 1);
			}
		}
	}

	void add_statement(int p_id, const P::Node *p_statement) {
		const int header = text->get_line_start(node(p_id).start);
		switch (p_statement->type) {
			case P::Node::VARIABLE: {
				node(p_id).kind = HEBlueprint::NODE_VARIABLE;
				add_declaration(p_id, static_cast<const P::VariableNode *>(p_statement), "Local Variable");
			} break;
			case P::Node::CONSTANT: {
				node(p_id).kind = HEBlueprint::NODE_CONSTANT;
				add_declaration(p_id, static_cast<const P::ConstantNode *>(p_statement), "Local Constant");
			} break;
			case P::Node::ASSIGNMENT: {
				const P::AssignmentNode *assignment = static_cast<const P::AssignmentNode *>(p_statement);
				node(p_id).kind = HEBlueprint::NODE_ASSIGNMENT;
				node(p_id).title = "Set";
				add_operator(p_id, assignment->assignee, assignment->assigned_value, "Target", "Value", false);
			} break;
			case P::Node::CALL: {
				add_call(p_id, static_cast<const P::CallNode *>(p_statement));
			} break;
			case P::Node::AWAIT: {
				node(p_id).kind = HEBlueprint::NODE_AWAIT;
				node(p_id).title = "Await";
				add_expression_field(p_id, "Value", static_cast<const P::AwaitNode *>(p_statement)->to_await, true, next_row(p_id));
			} break;
			case P::Node::IF: {
				node(p_id).kind = HEBlueprint::NODE_IF;
				node(p_id).title = "If";
				const P::IfNode *conditional = static_cast<const P::IfNode *>(p_statement);
				bool chained = false;
				while (true) {
					const int row = next_row(p_id);
					add_expression_field(p_id, chained ? "Else If" : "Condition", conditional->condition, false, row);
					add_branch(p_id, "True", conditional->true_block, header, row);
					const P::SuiteNode *other = conditional->false_block;
					if (other && other->statements.size() == 1 && other->statements[0]->type == P::Node::IF && text->source.substr(text->get_span(other->statements[0]).start, 4) == "elif") {
						conditional = static_cast<const P::IfNode *>(other->statements[0]);
						chained = true;
						continue;
					}
					add_branch(p_id, "Else", other, header, next_row(p_id));
					break;
				}
			} break;
			case P::Node::FOR: {
				const P::ForNode *loop = static_cast<const P::ForNode *>(p_statement);
				node(p_id).kind = HEBlueprint::NODE_FOR;
				node(p_id).title = "For Each";
				const int row = next_row(p_id);
				const TextSpan name = text->get_span(loop->variable);
				add_text_field(p_id, "Name", HEBlueprint::FIELD_NAME, name, row);
				if (loop->datatype_specifier) {
					const TextSpan type = text->get_span(loop->datatype_specifier);
					const int field = add_text_field(p_id, "Type", HEBlueprint::FIELD_TYPE, type, row);
					set_removable(p_id, field, name.end, type.end);
				} else {
					add_missing_field(p_id, "Type", HEBlueprint::FIELD_TYPE, name.end, ": ", row);
				}
				add_output(p_id, String(), loop->variable->name, loop->variable->type_constraint, row, loop->variable);
				const int list_row = next_row(p_id);
				add_expression_field(p_id, "In", loop->list, false, list_row);
				add_branch(p_id, "Loop", loop->loop, header, list_row);
			} break;
			case P::Node::WHILE: {
				const P::WhileNode *loop = static_cast<const P::WhileNode *>(p_statement);
				node(p_id).kind = HEBlueprint::NODE_WHILE;
				node(p_id).title = "While";
				const int row = next_row(p_id);
				add_expression_field(p_id, "Condition", loop->condition, false, row);
				add_branch(p_id, "Loop", loop->loop, header, row);
			} break;
			case P::Node::MATCH: {
				const P::MatchNode *match = static_cast<const P::MatchNode *>(p_statement);
				node(p_id).kind = HEBlueprint::NODE_MATCH;
				node(p_id).title = "Match";
				add_expression_field(p_id, "Value", match->test, false, next_row(p_id));
				for (const P::MatchBranchNode *branch : match->branches) {
					if (branch->patterns.is_empty() || !branch->block || branch->block->statements.is_empty()) {
						continue;
					}
					const int row = next_row(p_id);
					TextSpan pattern;
					pattern.start = text->get_span(branch).start;
					pattern.end = text->previous(text->previous(get_statement_span(branch->block->statements[0]).start)) + 1;
					add_text_field(p_id, "Case", HEBlueprint::FIELD_TEXT, pattern, row);
					const int id = node(p_id).branches.size();
					for (const KeyValue<StringName, P::IdentifierNode *> &bind : branch->patterns[0]->binds) {
						add_output(p_id, String(), bind.key, bind.value->type_constraint, next_row(p_id), bind.value);
					}
					add_branch(p_id, String(), branch->block, text->get_line_start(pattern.start), row);
					node(p_id).branches[id].label = String();
				}
			} break;
			case P::Node::RETURN: {
				const P::ReturnNode *result = static_cast<const P::ReturnNode *>(p_statement);
				node(p_id).kind = HEBlueprint::NODE_RETURN;
				node(p_id).title = "Return";
				node(p_id).flows = false;
				if (result->return_value) {
					const int field = add_expression_field(p_id, "Value", result->return_value, false, next_row(p_id));
					set_removable(p_id, field, text->previous(node(p_id).fields[field].start) + 1, node(p_id).fields[field].end);
				} else {
					add_missing_field(p_id, "Value", HEBlueprint::FIELD_EXPRESSION, node(p_id).end, " ", next_row(p_id));
				}
			} break;
			case P::Node::ASSERT: {
				const P::AssertNode *check = static_cast<const P::AssertNode *>(p_statement);
				node(p_id).kind = HEBlueprint::NODE_ASSERT;
				node(p_id).title = "Assert";
				const int condition = add_expression_field(p_id, "Condition", check->condition, false, next_row(p_id));
				const int end = node(p_id).fields[condition].end;
				if (check->message) {
					const int field = add_expression_field(p_id, "Message", check->message, false, next_row(p_id));
					set_removable(p_id, field, end, node(p_id).fields[field].end);
				} else {
					add_missing_field(p_id, "Message", HEBlueprint::FIELD_EXPRESSION, end, ", ", next_row(p_id));
				}
			} break;
			case P::Node::BREAK: {
				node(p_id).kind = HEBlueprint::NODE_BREAK;
				node(p_id).title = "Break";
				node(p_id).flows = false;
			} break;
			case P::Node::CONTINUE: {
				node(p_id).kind = HEBlueprint::NODE_CONTINUE;
				node(p_id).title = "Continue";
				node(p_id).flows = false;
			} break;
			case P::Node::PASS: {
				node(p_id).kind = HEBlueprint::NODE_PASS;
				node(p_id).title = "Pass";
			} break;
			default: {
				node(p_id).title = "Code";
			} break;
		}
	}

	int add_graph(const P::FunctionNode *p_function, int p_member, const String &p_name, bool p_accessor) {
		if (!p_function || !p_function->body || p_function->body->statements.is_empty()) {
			return -1;
		}
		blueprint->graphs.push_back(HEBlueprint::Graph());
		graph = &blueprint->graphs[blueprint->graphs.size() - 1];
		graph->name = p_name;
		graph->member = p_member;
		origins.clear();
		uses.clear();

		const TextSpan span = text->get_span(p_function);
		const int entry = add_node(HEBlueprint::NODE_ENTRY, span, "0");
		node(entry).title = p_name;
		if (p_accessor) {
			for (const P::ParameterNode *parameter : p_function->parameters) {
				add_output(entry, parameter->identifier->name, parameter->identifier->name, parameter->type_constraint, next_row(entry), parameter);
			}
		} else {
			add_signature(entry, p_function);
		}
		const int first = get_statement_span(p_function->body->statements[0]).start;
		const int header = p_accessor ? text->get_line_start(text->previous(first)) : text->get_line_start(span.start);
		add_branch(entry, String(), p_function->body, header, 0);

		for (const Use &use : uses) {
			if (const Origin *origin = origins.getptr(use.local)) {
				node(use.node).fields[use.field].from_node = origin->node;
				node(use.node).fields[use.field].from_output = origin->output;
			}
		}
		return blueprint->graphs.size() - 1;
	}

	void add_signature(int p_entry, const P::FunctionNode *p_function) {
		const TextSpan name = text->get_span(p_function->identifier);
		const int open = text->next(name.end);
		int depth = 0;
		int close = open;
		for (; close < text->source.length(); close++) {
			if (text->mask[close] != TEXT_CODE) {
				continue;
			}
			if (text->source[close] == '(') {
				depth++;
			} else if (text->source[close] == ')' && --depth == 0) {
				break;
			}
		}
		int previous_end = open + 1;
		for (uint32_t i = 0; i < p_function->parameters.size(); i++) {
			const P::ParameterNode *parameter = p_function->parameters[i];
			const int row = next_row(p_entry);
			const TextSpan parameter_name = text->get_span(parameter->identifier);
			int end = parameter_name.end;
			const int name_field = add_text_field(p_entry, "Name", HEBlueprint::FIELD_NAME, parameter_name, row);
			if (parameter->datatype_specifier) {
				const TextSpan type = text->get_span(parameter->datatype_specifier);
				const int field = add_text_field(p_entry, "Type", HEBlueprint::FIELD_TYPE, type, row);
				set_removable(p_entry, field, parameter_name.end, type.end);
				end = type.end;
			} else if (!parameter->infer_datatype) {
				add_missing_field(p_entry, "Type", HEBlueprint::FIELD_TYPE, parameter_name.end, ": ", row);
			}
			if (parameter->initializer) {
				const TextSpan value = text->expand_group(text->get_span(parameter->initializer));
				const int field = add_text_field(p_entry, "Default", HEBlueprint::FIELD_TEXT, value, row);
				if (!parameter->infer_datatype) {
					set_removable(p_entry, field, end, value.end);
				}
				end = value.end;
			} else {
				add_missing_field(p_entry, "Default", HEBlueprint::FIELD_TEXT, end, " = ", row);
			}
			int remove_end = end;
			int remove_start = previous_end;
			if (i == 0 && p_function->parameters.size() > 1) {
				remove_start = parameter_name.start;
				remove_end = text->get_span(p_function->parameters[1]->identifier).start;
			} else if (i == 0 && p_function->rest_parameter) {
				remove_start = remove_end = -1;
			}
			set_removable(p_entry, name_field, remove_start, remove_end);
			previous_end = end;
			add_output(p_entry, String(), parameter->identifier->name, parameter->type_constraint, row, parameter);
		}
		if (p_function->rest_parameter) {
			add_output(p_entry, "..." + String(p_function->rest_parameter->identifier->name), p_function->rest_parameter->identifier->name, p_function->rest_parameter->type_constraint, next_row(p_entry), p_function->rest_parameter);
		} else {
			add_missing_field(p_entry, "New Parameter", HEBlueprint::FIELD_TEXT, p_function->parameters.is_empty() ? open + 1 : previous_end, p_function->parameters.is_empty() ? "" : ", ", next_row(p_entry));
		}
		const int row = next_row(p_entry);
		if (p_function->return_type) {
			const TextSpan type = text->get_span(p_function->return_type);
			const int field = add_text_field(p_entry, "Returns", HEBlueprint::FIELD_TYPE, type, row);
			set_removable(p_entry, field, close + 1, type.end);
		} else {
			add_missing_field(p_entry, "Returns", HEBlueprint::FIELD_TYPE, close + 1, " -> ", row);
		}
	}

	int add_member(HEBlueprint::MemberKind p_kind, const String &p_name, const P::Node *p_node, const P::IdentifierNode *p_identifier, int p_parent, const P::DataType &p_type) {
		HEBlueprint::Member member;
		member.kind = p_kind;
		member.name = p_name;
		member.parent = p_parent;
		member.type = _get_type(p_type);
		member.detail = _get_type_name(p_type);
		TextSpan span = get_statement_span(p_node);
		// The parser leaves `static` out.
		const int previous = text->previous(span.start);
		if (previous >= 5 && text->source.substr(previous - 5, 6) == "static" && (previous == 5 || !is_unicode_identifier_continue(text->source[previous - 6]))) {
			span.start = previous - 5;
		}
		member.start = span.start;
		member.end = span.end;
		if (p_identifier) {
			const TextSpan name = text->get_span(p_identifier);
			member.name_start = name.start;
			member.name_end = name.end;
		}
		set_block(member.block_start, member.block_end, member.own_lines, member.start, member.end);
		blueprint->members.push_back(member);
		return blueprint->members.size() - 1;
	}

	void add_class(const P::ClassNode *p_class, int p_parent) {
		const P::ClassNode *previous_class = current_class;
		HashSet<const P::Node *> enums;
		for (const P::ClassNode::Member &member : p_class->members) {
			current_class = p_class;
			switch (member.type) {
				case P::ClassNode::Member::CLASS: {
					const int id = add_member(HEBlueprint::MEMBER_CLASS, member.get_name(), member.m_class, member.m_class->identifier, p_parent, P::DataType());
					add_class(member.m_class, id);
				} break;
				case P::ClassNode::Member::CONSTANT: {
					add_member(HEBlueprint::MEMBER_CONSTANT, member.get_name(), member.constant, member.constant->identifier, p_parent, member.constant->type_constraint);
				} break;
				case P::ClassNode::Member::SIGNAL: {
					add_member(HEBlueprint::MEMBER_SIGNAL, member.get_name(), member.signal, member.signal->identifier, p_parent, P::DataType());
				} break;
				case P::ClassNode::Member::ENUM: {
					add_member(HEBlueprint::MEMBER_ENUM, member.get_name(), member.m_enum, member.m_enum->identifier, p_parent, P::DataType());
				} break;
				case P::ClassNode::Member::ENUM_VALUE: {
					// The values of an unnamed enum share a declaration.
					const P::EnumNode *parent = member.enum_value.parent_enum;
					if (parent && !enums.has(parent)) {
						enums.insert(parent);
						add_member(HEBlueprint::MEMBER_ENUM, "enum", parent, nullptr, p_parent, P::DataType());
					}
				} break;
				case P::ClassNode::Member::GROUP: {
					add_member(HEBlueprint::MEMBER_GROUP, member.get_name(), member.annotation, nullptr, p_parent, P::DataType());
				} break;
				case P::ClassNode::Member::VARIABLE: {
					const P::VariableNode *variable = member.variable;
					const int id = add_member(HEBlueprint::MEMBER_VARIABLE, member.get_name(), variable, variable->identifier, p_parent, variable->type_constraint);
					if (variable->property == P::VariableNode::PROP_INLINE) {
						for (const P::FunctionNode *accessor : { variable->getter, variable->setter }) {
							if (!accessor) {
								continue;
							}
							const String name = vformat(accessor == variable->getter ? "%s (get)" : "%s (set)", member.get_name());
							const int accessor_id = add_member(HEBlueprint::MEMBER_ACCESSOR, name, accessor, nullptr, id, P::DataType());
							const int graph_id = add_graph(accessor, accessor_id, name, true);
							blueprint->members[accessor_id].graph = graph_id;
						}
					}
				} break;
				case P::ClassNode::Member::FUNCTION: {
					const int id = add_member(HEBlueprint::MEMBER_FUNCTION, member.get_name(), member.function, member.function->identifier, p_parent, member.function->return_type_constraint);
					const int graph_id = add_graph(member.function, id, member.get_name(), false);
					blueprint->members[id].graph = graph_id;
				} break;
				default:
					break;
			}
		}
		current_class = previous_class;
	}
};

int HEBlueprint::get_line(int p_offset) const {
	return source.substr(0, MAX(0, p_offset)).count("\n");
}

String HEBlueprint::_line_indent(int p_offset) const {
	int start = MIN(p_offset, source.length());
	while (start > 0 && source[start - 1] != '\n') {
		start--;
	}
	int end = start;
	while (end < source.length() && (source[end] == ' ' || source[end] == '\t')) {
		end++;
	}
	return source.substr(start, end - start);
}

String HEBlueprint::get_indent_unit() const {
	for (const Graph &graph : graphs) {
		const Branch &body = graph.nodes[0].branches[0];
		if (body.inline_body || !body.present) {
			continue;
		}
		const int first = body.pass_start >= 0 ? body.pass_start : graph.nodes[body.statements[0]].start;
		const String outer = _line_indent(body.header);
		const String inner = _line_indent(first);
		if (inner.length() > outer.length() && inner.begins_with(outer)) {
			return inner.substr(outer.length());
		}
	}
	return "\t";
}

Error HEBlueprint::_fail(const String &p_message) {
	error_message = p_message;
	return FAILED;
}

Error HEBlueprint::set_source(const String &p_source, const String &p_path, bool p_resolve_types) {
	source = p_source;
	path = p_path;
	resolve_types = p_resolve_types;
	graphs.clear();
	members.clear();
	error_message = String();
	error_line = -1;
	base_class = "RefCounted";

	P parser;
	const Error error = parser.parse(_close(p_source), p_path, false);
	if (error != OK || !parser.get_tree()) {
		error_message = "The script can't be parsed.";
		if (!parser.get_errors().is_empty()) {
			error_message = parser.get_errors().front()->get().message;
			error_line = parser.get_errors().front()->get().start_line;
		}
		return ERR_PARSE_ERROR;
	}
	const P::ClassNode *head = parser.get_tree();
	if (p_resolve_types) {
		// Errors here only mean that some types are unknown.
		GDScriptAnalyzer analyzer(&parser);
		analyzer.analyze();
	}
	if (head->base_type.native_type != StringName()) {
		base_class = head->base_type.native_type;
	} else if (head->extends_path.is_empty() && head->extends.size() == 1) {
		base_class = head->extends[0]->name;
		if (!ClassDB::class_exists(base_class) && ScriptServer::is_global_class(base_class)) {
			base_class = ScriptServer::get_global_class_native_base(base_class);
		}
	}

	const HEBlueprintText text(source);
	Member header;
	header.kind = MEMBER_HEADER;
	header.name = head->identifier ? String(head->identifier->name) : String("Script");
	header.detail = base_class;
	header.start = 0;
	header.block_start = 0;
	members.push_back(header);

	HEBlueprintBuilder builder;
	builder.blueprint = this;
	builder.text = &text;
	builder.add_class(head, -1);

	int end = source.length();
	for (const Member &member : members) {
		if (member.kind != MEMBER_HEADER) {
			end = MIN(end, member.block_start);
		}
	}
	members[0].end = end;
	members[0].block_end = end;
	return OK;
}

/* Editing. */

bool HEBlueprint::is_atomic(const String &p_expression) {
	const String prefix = "var a = ";
	const String expression = p_expression.strip_edges();
	const String test = prefix + expression + "\n";
	P parser;
	if (parser.parse(test, String(), false) != OK) {
		return false;
	}
	const P::ClassNode *head = parser.get_tree();
	if (!head || head->members.size() != 1 || head->members[0].type != P::ClassNode::Member::VARIABLE || !head->members[0].variable->initializer) {
		return false;
	}
	const P::ExpressionNode *value = head->members[0].variable->initializer;
	switch (value->type) {
		case P::Node::ARRAY:
		case P::Node::CALL:
		case P::Node::DICTIONARY:
		case P::Node::GET_NODE:
		case P::Node::IDENTIFIER:
		case P::Node::LITERAL:
		case P::Node::PRELOAD:
		case P::Node::SELF:
		case P::Node::SUBSCRIPT:
			return true;
		default:
			// Already between parentheses.
			return HEBlueprintText(test).get_span(value).start > prefix.length();
	}
}

Error HEBlueprint::_commit(const String &p_source) {
	if (p_source == source) {
		return OK;
	}
	HEBlueprint result;
	if (result.set_source(p_source, path, resolve_types) != OK) {
		return _fail(result.error_line > 0 ? vformat("Line %d: %s", result.error_line, result.error_message) : result.error_message);
	}
	*this = result;
	return OK;
}

Error HEBlueprint::_apply(LocalVector<Edit> &p_edits) {
	// Whole lines are easier to move around when all of them end with a line break.
	const bool closed = source.ends_with("\n");
	const String text = closed ? source : source + "\n";

	struct EditOrder {
		bool operator()(const Edit &p_a, const Edit &p_b) const {
			return p_a.start != p_b.start ? p_a.start < p_b.start : p_a.end < p_b.end;
		}
	};
	if (!closed) {
		// Whole lines go after the line break added above.
		for (Edit &edit : p_edits) {
			const bool removes_lines = edit.text.is_empty() && edit.start < edit.end && (edit.start == 0 || source[edit.start - 1] == '\n');
			if (edit.end == source.length() && (removes_lines || edit.text.ends_with("\n"))) {
				if (edit.start == edit.end) {
					edit.start++;
				}
				edit.end++;
			}
		}
	}
	p_edits.sort_custom<EditOrder>();

	String result;
	int from = 0;
	for (const Edit &edit : p_edits) {
		if (edit.start < from) {
			return _fail("The nodes overlap.");
		}
		result += text.substr(from, edit.start - from) + edit.text;
		from = edit.end;
	}
	result += text.substr(from);
	if (!closed && result.ends_with("\n")) {
		result = result.substr(0, result.length() - 1);
	}
	return _commit(result);
}

// Gives each statement of a block its own lines.
Error HEBlueprint::_expand_branch(int p_graph, int p_node, int p_branch) {
	const Graph &graph = graphs[p_graph];
	const Branch &branch = graph.nodes[p_node].branches[p_branch];
	const HEBlueprintText text(source);
	const String indent = branch.inline_body ? _line_indent(branch.header) + get_indent_unit() : String();
	LocalVector<Edit> edits;

	if (branch.pass_start >= 0) {
		if (branch.inline_body) {
			edits.push_back({ branch.colon + 1, branch.pass_start, "\n" + indent });
		}
		return _apply(edits);
	}
	for (uint32_t i = 0; i < branch.statements.size(); i++) {
		const GraphNode &statement = graph.nodes[branch.statements[i]];
		if (i == 0) {
			if (branch.inline_body) {
				edits.push_back({ branch.colon + 1, statement.start, "\n" + indent });
			}
		} else {
			const GraphNode &before = graph.nodes[branch.statements[i - 1]];
			if (text.get_line_index(before.end) == text.get_line_index(statement.start)) {
				edits.push_back({ before.end, statement.start, "\n" + (branch.inline_body ? indent : _line_indent(branch.statements.is_empty() ? 0 : graph.nodes[branch.statements[0]].start)) });
			}
		}
		if (i + 1 == branch.statements.size()) {
			const int following = text.next(statement.end);
			if (text.is_code(following, ';') && following < text.get_line_end(statement.end)) {
				edits.push_back({ statement.end, following + 1, String() });
			}
		}
	}
	return _apply(edits);
}

Error HEBlueprint::_expand_statement(int p_graph, int p_node) {
	// Blocks are expanded from the outside in. The structure stays the same, so the nodes keep their ids.
	for (int attempt = 0; attempt < 32 && !graphs[p_graph].nodes[p_node].own_lines; attempt++) {
		LocalVector<int> parents;
		for (int i = p_node; i > 0; i = graphs[p_graph].nodes[i].parent) {
			parents.push_back(i);
		}
		parents.reverse();
		for (const int i : parents) {
			const GraphNode &node = graphs[p_graph].nodes[i];
			if (!node.own_lines) {
				const Error error = _expand_branch(p_graph, node.parent, node.branch);
				if (error != OK) {
					return error;
				}
				break;
			}
		}
	}
	return graphs[p_graph].nodes[p_node].own_lines ? OK : _fail("This statement shares its line with other code. Edit it in the script.");
}

Error HEBlueprint::_get_insertion(int p_graph, int p_node, int p_branch, int p_index, const String &p_text, LocalVector<Edit> &r_edits) {
	const GraphNode &node = graphs[p_graph].nodes[p_node];
	const Branch &branch = node.branches[p_branch];
	const String unit = get_indent_unit();
	String block = p_text.rstrip(" \t\n");
	if (unit != "\t") {
		// Snippets are written with tabs.
		const HEBlueprintText snippet(block);
		String converted;
		for (uint32_t i = 0; i < snippet.lines.size(); i++) {
			int start = snippet.lines[i];
			const int end = i + 1 < snippet.lines.size() ? snippet.lines[i + 1] : block.length();
			while (start < end && snippet.mask[start] == TEXT_CODE && block[start] == '\t') {
				converted += unit;
				start++;
			}
			converted += block.substr(start, end - start);
		}
		block = converted;
	}

	if (!branch.present) {
		const String indent = _line_indent(branch.header);
		r_edits.push_back({ node.block_end, node.block_end, indent + "else:\n" + reindent(block, String(), indent + unit) + "\n" });
	} else if (branch.pass_start >= 0) {
		const String indent = _line_indent(branch.pass_start);
		r_edits.push_back({ branch.pass_start, branch.pass_end, reindent(block, String(), indent).substr(indent.length()) });
	} else {
		const String indent = _line_indent(graphs[p_graph].nodes[branch.statements[0]].start);
		const int index = CLAMP(p_index, 0, int(branch.statements.size()));
		const int offset = index == 0 ? graphs[p_graph].nodes[branch.statements[0]].block_start : graphs[p_graph].nodes[branch.statements[index - 1]].block_end;
		r_edits.push_back({ offset, offset, reindent(block, String(), indent) + "\n" });
	}
	return OK;
}

Error HEBlueprint::insert_statement(int p_graph, int p_node, int p_branch, int p_index, const String &p_text) {
	ERR_FAIL_INDEX_V(p_graph, int(graphs.size()), ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_node, int(graphs[p_graph].nodes.size()), ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_branch, int(graphs[p_graph].nodes[p_node].branches.size()), ERR_INVALID_PARAMETER);
	const HEBlueprint backup = *this;
	const auto restore = [&]() {
		const String message = error_message;
		*this = backup;
		return _fail(message);
	};
	if (p_node > 0 && _expand_statement(p_graph, p_node) != OK) {
		return restore();
	}
	const Branch branch = graphs[p_graph].nodes[p_node].branches[p_branch];
	const int neighbor = branch.statements.is_empty() ? -1 : branch.statements[CLAMP(p_index - 1, 0, int(branch.statements.size()) - 1)];
	const bool expand = branch.inline_body || (neighbor >= 0 && !graphs[p_graph].nodes[neighbor].own_lines);
	if (branch.present && expand && _expand_branch(p_graph, p_node, p_branch) != OK) {
		return restore();
	}
	LocalVector<Edit> edits;
	if (_get_insertion(p_graph, p_node, p_branch, p_index, p_text, edits) != OK || _apply(edits) != OK) {
		return restore();
	}
	return OK;
}

void HEBlueprint::_get_removal(int p_graph, const LocalVector<int> &p_nodes, LocalVector<Edit> &r_edits) const {
	const Graph &graph = graphs[p_graph];
	HashSet<int> removed;
	for (const int id : p_nodes) {
		if (id > 0 && graph.nodes[id].statement) {
			removed.insert(id);
		}
	}
	HashSet<String> emptied;
	for (const int id : p_nodes) {
		if (!removed.has(id)) {
			continue;
		}
		const GraphNode &node = graph.nodes[id];
		bool nested = false;
		for (int parent = node.parent; parent > 0; parent = graph.nodes[parent].parent) {
			nested = nested || removed.has(parent);
		}
		if (nested) {
			continue;
		}
		bool empty = true;
		for (const int sibling : graph.nodes[node.parent].branches[node.branch].statements) {
			empty = empty && removed.has(sibling);
		}
		String replacement;
		if (empty) {
			const String key = vformat("%d.%d", node.parent, node.branch);
			if (!emptied.has(key)) {
				emptied.insert(key);
				replacement = _line_indent(node.start) + "pass\n";
			}
		}
		r_edits.push_back({ node.block_start, node.block_end, replacement });
	}
}

Error HEBlueprint::remove_nodes(int p_graph, const LocalVector<int> &p_nodes) {
	ERR_FAIL_INDEX_V(p_graph, int(graphs.size()), ERR_INVALID_PARAMETER);
	for (const int id : p_nodes) {
		ERR_FAIL_INDEX_V(id, int(graphs[p_graph].nodes.size()), ERR_INVALID_PARAMETER);
	}
	const HEBlueprint backup = *this;
	const auto restore = [&]() {
		const String message = error_message;
		*this = backup;
		return _fail(message);
	};
	HashSet<int> selected;
	HashSet<String> statement_paths;
	for (const int id : p_nodes) {
		selected.insert(id);
		if (id > 0 && graphs[p_graph].nodes[id].statement) {
			if (_expand_statement(p_graph, id) != OK) {
				return restore();
			}
			statement_paths.insert(graphs[p_graph].nodes[id].path);
		}
	}

	LocalVector<int> values;
	for (const int id : selected) {
		const LocalVector<GraphNode> &nodes = graphs[p_graph].nodes;
		if (nodes[id].statement) {
			continue;
		}
		// An expression goes away with whatever contains it.
		bool contained = false;
		for (int i = nodes[id].parent; i > 0; i = nodes[i].parent) {
			contained = contained || selected.has(i);
		}
		if (!contained) {
			values.push_back(id);
		}
	}
	// From the last one, so the ids of the others stay valid.
	values.sort();
	values.reverse();
	for (const int id : values) {
		LocalVector<Edit> edits;
		const Graph &graph = graphs[p_graph];
		for (const Field &field : graph.nodes[graph.nodes[id].parent].fields) {
			if (field.from_node == id) {
				if (field.remove_start >= 0) {
					edits.push_back({ field.remove_start, field.remove_end, String() });
				} else {
					edits.push_back({ field.start, field.end, "null" });
				}
			}
		}
		if (_apply(edits) != OK) {
			return restore();
		}
	}

	LocalVector<int> statements;
	for (uint32_t i = 0; i < graphs[p_graph].nodes.size(); i++) {
		if (statement_paths.has(graphs[p_graph].nodes[i].path)) {
			statements.push_back(i);
		}
	}
	LocalVector<Edit> edits;
	_get_removal(p_graph, statements, edits);
	return _apply(edits) == OK ? OK : restore();
}

Error HEBlueprint::move_statement(int p_graph, int p_statement, int p_node, int p_branch, int p_index) {
	ERR_FAIL_INDEX_V(p_graph, int(graphs.size()), ERR_INVALID_PARAMETER);
	const int count = graphs[p_graph].nodes.size();
	ERR_FAIL_INDEX_V(p_statement, count, ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_node, count, ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_branch, int(graphs[p_graph].nodes[p_node].branches.size()), ERR_INVALID_PARAMETER);
	if (p_statement == 0 || !graphs[p_graph].nodes[p_statement].statement) {
		return _fail("Only statements can be moved.");
	}
	for (int i = p_node; i >= 0; i = graphs[p_graph].nodes[i].parent) {
		if (i == p_statement) {
			return _fail("A node can't be moved inside itself.");
		}
	}
	const HEBlueprint backup = *this;
	const auto restore = [&]() {
		const String message = error_message;
		*this = backup;
		return _fail(message);
	};
	if (_expand_statement(p_graph, p_statement) != OK || (p_node > 0 && _expand_statement(p_graph, p_node) != OK)) {
		return restore();
	}
	{
		const Branch branch = graphs[p_graph].nodes[p_node].branches[p_branch];
		const int neighbor = branch.statements.is_empty() ? -1 : branch.statements[CLAMP(p_index - 1, 0, int(branch.statements.size()) - 1)];
		const bool expand = branch.inline_body || (neighbor >= 0 && !graphs[p_graph].nodes[neighbor].own_lines);
		if (branch.present && expand && _expand_branch(p_graph, p_node, p_branch) != OK) {
			return restore();
		}
	}
	const GraphNode &node = graphs[p_graph].nodes[p_statement];
	if (node.parent == p_node && node.branch == p_branch && (p_index == node.index || p_index == node.index + 1)) {
		*this = backup;
		return OK;
	}
	LocalVector<int> moved;
	moved.push_back(p_statement);
	LocalVector<Edit> edits;
	_get_removal(p_graph, moved, edits);

	const String indent = _line_indent(node.start);
	const String text = reindent(source.substr(node.block_start, node.block_end - node.block_start), indent, String()).rstrip("\n");
	LocalVector<Edit> insertion;
	_get_insertion(p_graph, p_node, p_branch, p_index, String(), insertion);
	const String target = !graphs[p_graph].nodes[p_node].branches[p_branch].present
			? _line_indent(graphs[p_graph].nodes[p_node].branches[p_branch].header)
			: String();
	const Branch &branch = graphs[p_graph].nodes[p_node].branches[p_branch];
	if (!branch.present) {
		insertion[0].text = target + "else:\n" + reindent(text, String(), target + get_indent_unit()) + "\n";
	} else if (branch.pass_start >= 0) {
		const String pass_indent = _line_indent(branch.pass_start);
		insertion[0].text = reindent(text, String(), pass_indent).substr(pass_indent.length());
	} else {
		insertion[0].text = reindent(text, String(), _line_indent(graphs[p_graph].nodes[branch.statements[0]].start)) + "\n";
	}
	// The end of a block can also be the end of the blocks around it, where the moved lines start.
	if (insertion[0].start == edits[0].start && insertion[0].end == insertion[0].start) {
		edits[0].text = insertion[0].text + edits[0].text;
	} else {
		edits.push_back(insertion[0]);
	}
	return _apply(edits) == OK ? OK : restore();
}

Error HEBlueprint::add_branch(int p_graph, int p_node) {
	ERR_FAIL_INDEX_V(p_graph, int(graphs.size()), ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_node, int(graphs[p_graph].nodes.size()), ERR_INVALID_PARAMETER);
	const NodeKind kind = graphs[p_graph].nodes[p_node].kind;
	if (kind != NODE_IF && kind != NODE_MATCH) {
		return _fail("This node has no branches to add.");
	}
	if (kind == NODE_IF && !graphs[p_graph].nodes[p_node].branches[graphs[p_graph].nodes[p_node].branches.size() - 2].present) {
		return _fail("The block before the new one is empty.");
	}
	const HEBlueprint backup = *this;
	const auto restore = [&]() {
		const String message = error_message;
		*this = backup;
		return _fail(message);
	};
	if (_expand_statement(p_graph, p_node) != OK) {
		return restore();
	}
	const String unit = get_indent_unit();
	const GraphNode &node = graphs[p_graph].nodes[p_node];
	LocalVector<Edit> edits;
	if (kind == NODE_MATCH) {
		String indent = _line_indent(node.start) + unit;
		int offset = node.block_end;
		String last_case;
		for (const Field &field : node.fields) {
			if (field.label == "Case") {
				last_case = field.text;
			}
		}
		if (last_case == "_" || (last_case.begins_with("var ") && last_case.substr(4).strip_edges().is_valid_unicode_identifier())) {
			// Nothing runs after a case that accepts any value.
			const HEBlueprintText text(source);
			const int header = node.branches[node.branches.size() - 1].header;
			indent = _line_indent(header);
			int line = text.get_line_index(header);
			while (line > 0 && text.get_indent(text.lines[line - 1]) == indent) {
				const char32_t first = source[text.lines[line - 1] + indent.length()];
				if (first != '#' && first != '@') {
					break;
				}
				line--;
			}
			offset = text.lines[line];
		}
		edits.push_back({ offset, offset, indent + "null:\n" + indent + unit + "pass\n" });
	} else {
		// Right after the last condition, before any `else`.
		const Branch &last = node.branches[node.branches.size() - 2];
		const HEBlueprintText text(source);
		const int end = last.pass_start >= 0 ? last.pass_end : graphs[p_graph].nodes[last.statements[last.statements.size() - 1]].end;
		const int offset = text.get_line_end(end);
		const String indent = _line_indent(node.start);
		edits.push_back({ offset, offset, indent + "elif true:\n" + indent + unit + "pass\n" });
	}
	return _apply(edits) == OK ? OK : restore();
}

Error HEBlueprint::_rename(int p_offset, const String &p_name) {
	if (!p_name.is_valid_unicode_identifier()) {
		return _fail(vformat("\"%s\" is not a valid name.", p_name));
	}
	P parser;
	if (parser.parse(_close(source), path, false) != OK) {
		return _fail("The script can't be parsed.");
	}
	const HEBlueprintText text(source);
	const auto is_target = [&](const P::IdentifierNode *p_identifier) {
		return p_identifier && text.get_span(p_identifier).start == p_offset;
	};

	const P::Node *local = nullptr;
	const P::ClassNode *owner = nullptr;
	StringName old_name;
	bool shared = false; // Whether inner classes can use the member.
	const P::Node *container = nullptr; // Member of a class where the name is.
	auto find = [&](const P::Node *p_node) {
		switch (p_node->type) {
			case P::Node::VARIABLE:
			case P::Node::CONSTANT:
			case P::Node::PARAMETER: {
				const P::AssignableNode *assignable = static_cast<const P::AssignableNode *>(p_node);
				if (is_target(assignable->identifier)) {
					local = p_node;
					old_name = assignable->identifier->name;
				}
			} break;
			case P::Node::FOR: {
				const P::ForNode *loop = static_cast<const P::ForNode *>(p_node);
				if (is_target(loop->variable)) {
					local = loop->variable;
					old_name = loop->variable->name;
				}
			} break;
			case P::Node::CLASS: {
				const P::ClassNode *candidate = static_cast<const P::ClassNode *>(p_node);
				for (const P::ClassNode::Member &member : candidate->members) {
					const P::IdentifierNode *identifier = nullptr;
					bool is_shared = true;
					switch (member.type) {
						case P::ClassNode::Member::CLASS:
							identifier = member.m_class->identifier;
							break;
						case P::ClassNode::Member::CONSTANT:
							identifier = member.constant->identifier;
							break;
						case P::ClassNode::Member::ENUM:
							identifier = member.m_enum->identifier;
							break;
						case P::ClassNode::Member::FUNCTION:
							identifier = member.function->identifier;
							is_shared = member.function->is_static;
							break;
						case P::ClassNode::Member::SIGNAL:
							identifier = member.signal->identifier;
							is_shared = false;
							break;
						case P::ClassNode::Member::VARIABLE:
							identifier = member.variable->identifier;
							is_shared = member.variable->is_static;
							break;
						default:
							break;
					}
					if (is_target(identifier)) {
						owner = candidate;
						old_name = identifier->name;
						shared = is_shared;
					}
					if (member.type != P::ClassNode::Member::GROUP) {
						const TextSpan span = text.get_span(member.get_source_node());
						if (span.start <= p_offset && p_offset < span.end) {
							container = member.get_source_node();
						}
					}
				}
			} break;
			default:
				break;
		}
		return true;
	};
	_visit(parser.get_tree(), find);
	if (old_name == StringName()) {
		return _fail("The name can't be changed here.");
	}
	const StringName new_name = p_name;
	if (new_name == old_name) {
		return OK;
	}

	// Inside some inner classes the name is out of reach, or it is another member.
	const auto is_reachable = [&](const P::ClassNode *p_class) {
		return !owner || p_class == owner || (shared && !p_class->has_member(old_name));
	};
	const P::Node *scope = parser.get_tree();
	if (owner) {
		scope = owner;
	} else if (container) {
		scope = container;
	}

	// The script would still be valid if the new name hid something else, but it would do another thing.
	bool taken = false;
	auto find_new_name = [&](const P::Node *p_node) {
		switch (p_node->type) {
			case P::Node::IDENTIFIER: {
				taken = taken || static_cast<const P::IdentifierNode *>(p_node)->name == new_name;
			} break;
			case P::Node::VARIABLE:
			case P::Node::CONSTANT:
			case P::Node::PARAMETER: {
				const P::IdentifierNode *identifier = static_cast<const P::AssignableNode *>(p_node)->identifier;
				taken = taken || (identifier && identifier->name == new_name);
			} break;
			case P::Node::FOR: {
				const P::IdentifierNode *variable = static_cast<const P::ForNode *>(p_node)->variable;
				taken = taken || (variable && variable->name == new_name);
			} break;
			case P::Node::MATCH_BRANCH: {
				for (const P::PatternNode *pattern : static_cast<const P::MatchBranchNode *>(p_node)->patterns) {
					taken = taken || pattern->binds.has(new_name);
				}
			} break;
			case P::Node::CLASS: {
				const P::ClassNode *candidate = static_cast<const P::ClassNode *>(p_node);
				if (!is_reachable(candidate)) {
					return false;
				}
				taken = taken || candidate->has_member(new_name);
			} break;
			default:
				break;
		}
		return true;
	};
	_visit(scope, find_new_name);
	if (taken) {
		return _fail(vformat("The name \"%s\" is already used here.", p_name));
	}

	LocalVector<Edit> edits;
	HashSet<int> starts;
	const auto add_identifier = [&](const P::IdentifierNode *p_identifier) {
		const TextSpan span = text.get_span(p_identifier);
		if (!starts.has(span.start) && text.get(span) == old_name) {
			starts.insert(span.start);
			edits.push_back({ span.start, span.end, p_name });
		}
	};
	{
		const int end = p_offset + String(old_name).length();
		starts.insert(p_offset);
		edits.push_back({ p_offset, end, p_name });
	}
	auto collect = [&](const P::Node *p_node) {
		if (p_node->type == P::Node::IDENTIFIER) {
			const P::IdentifierNode *identifier = static_cast<const P::IdentifierNode *>(p_node);
			const P::Node *used = _get_local(identifier);
			if (identifier->name == old_name && (owner ? used == nullptr : used == local)) {
				add_identifier(identifier);
			}
		} else if (owner && p_node->type == P::Node::SUBSCRIPT) {
			const P::SubscriptNode *subscript = static_cast<const P::SubscriptNode *>(p_node);
			if (subscript->is_attribute && subscript->base && subscript->base->type == P::Node::SELF && static_cast<const P::SelfNode *>(subscript->base)->current_class == owner && subscript->attribute && subscript->attribute->name == old_name) {
				add_identifier(subscript->attribute);
			}
		} else if (p_node->type == P::Node::CLASS) {
			const P::ClassNode *candidate = static_cast<const P::ClassNode *>(p_node);
			if (shared && candidate != owner && !candidate->extends.is_empty() && candidate->extends[0]->name == old_name) {
				add_identifier(candidate->extends[0]);
			}
			return is_reachable(candidate);
		}
		return true;
	};
	_visit(scope, collect);
	return _apply(edits);
}

Error HEBlueprint::_set_operator(int p_graph, int p_node, int p_field, const String &p_operator) {
	const GraphNode &node = graphs[p_graph].nodes[p_node];
	const Field *left = nullptr;
	const Field *right = nullptr;
	for (const Field &field : node.fields) {
		if (field.kind == FIELD_EXPRESSION) {
			(left ? right : left) = &field;
		}
	}
	ERR_FAIL_COND_V(!left || !right, ERR_BUG);

	// Another operator can bind in another way, so the parts keep their meaning with parentheses.
	const auto needs_parentheses = [&](const Field *p_operand) {
		return node.kind != NODE_ASSIGNMENT && !is_atomic(source.substr(p_operand->start, p_operand->end - p_operand->start));
	};
	const bool wrap_left = needs_parentheses(left);
	const bool wrap_right = needs_parentheses(right);
	bool wrap = false;
	if (node.kind != NODE_ASSIGNMENT) {
		for (const Field &field : graphs[p_graph].nodes[node.parent].fields) {
			wrap = wrap || (field.from_node == p_node && field.operand && field.start == node.start && field.end == node.end);
		}
	}

	const Field &old = node.fields[p_field];
	String text = p_operator.strip_edges();
	if (old.start > 0 && !_is_space(source[old.start - 1])) {
		text = " " + text;
	}
	if (old.end < source.length() && !_is_space(source[old.end])) {
		text += " ";
	}
	LocalVector<Edit> edits;
	edits.push_back({ old.start, old.end, text });
	if (wrap || wrap_left) {
		edits.push_back({ left->start, left->start, wrap && wrap_left ? "((" : "(" });
	}
	if (wrap_left) {
		edits.push_back({ left->end, left->end, ")" });
	}
	if (wrap_right) {
		edits.push_back({ right->start, right->start, "(" });
	}
	if (wrap || wrap_right) {
		edits.push_back({ right->end, right->end, wrap && wrap_right ? "))" : ")" });
	}
	return _apply(edits);
}

Error HEBlueprint::set_field(int p_graph, int p_node, int p_field, const String &p_text) {
	ERR_FAIL_INDEX_V(p_graph, int(graphs.size()), ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_node, int(graphs[p_graph].nodes.size()), ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_field, int(graphs[p_graph].nodes[p_node].fields.size()), ERR_INVALID_PARAMETER);
	const Field field = graphs[p_graph].nodes[p_node].fields[p_field];
	const String text = p_text.strip_edges();
	if (field.present && text == field.text) {
		return OK;
	}
	LocalVector<Edit> edits;
	if (text.is_empty()) {
		if (!field.present) {
			return OK;
		}
		if (field.remove_start < 0) {
			return _fail(vformat("\"%s\" can't be empty.", field.label));
		}
		edits.push_back({ field.remove_start, field.remove_end, String() });
		return _apply(edits);
	}
	if (field.kind == FIELD_NAME && field.present) {
		return _rename(field.start, text);
	}
	if (field.kind == FIELD_OPERATOR) {
		return _set_operator(p_graph, p_node, p_field, text);
	}
	// The text of a field leaves out the parentheses around it, which code with several lines can need.
	const bool grouped = field.present && field.end - field.start != field.text.length();
	const bool is_lambda = text.begins_with("func(") || text.begins_with("func ");
	const bool needs_group = field.operand || (grouped && !is_lambda && text.contains_char('\n'));
	const bool wrap = field.kind == FIELD_EXPRESSION && needs_group && !is_atomic(text);
	edits.push_back({ field.start, field.end, field.prefix + (wrap ? "(" + text + ")" : text) + field.suffix });
	return _apply(edits);
}

Error HEBlueprint::connect_value(int p_graph, int p_from, int p_output, int p_to, int p_field) {
	ERR_FAIL_INDEX_V(p_graph, int(graphs.size()), ERR_INVALID_PARAMETER);
	const Graph &graph = graphs[p_graph];
	ERR_FAIL_INDEX_V(p_from, int(graph.nodes.size()), ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_output, int(graph.nodes[p_from].outputs.size()), ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_to, int(graph.nodes.size()), ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_field, int(graph.nodes[p_to].fields.size()), ERR_INVALID_PARAMETER);
	const Output &output = graph.nodes[p_from].outputs[p_output];
	if (!output.name.is_empty()) {
		return set_field(p_graph, p_to, p_field, output.name);
	}
	const GraphNode &from = graph.nodes[p_from];
	for (int i = p_to; i >= 0 && !graph.nodes[i].statement; i = graph.nodes[i].parent) {
		if (i == p_from) {
			return _fail("A value can't depend on itself.");
		}
	}
	return set_field(p_graph, p_to, p_field, source.substr(from.start, from.end - from.start));
}

String HEBlueprint::get_node_text(int p_graph, int p_node) const {
	ERR_FAIL_INDEX_V(p_graph, int(graphs.size()), String());
	ERR_FAIL_INDEX_V(p_node, int(graphs[p_graph].nodes.size()), String());
	const GraphNode &node = graphs[p_graph].nodes[p_node];
	if (node.kind == NODE_ENTRY) {
		return get_member_text(graphs[p_graph].member);
	}
	if (!node.statement || !node.own_lines) {
		return source.substr(node.start, node.end - node.start);
	}
	return reindent(source.substr(node.block_start, node.block_end - node.block_start), _line_indent(node.start), String()).rstrip("\n");
}

String HEBlueprint::get_nodes_text(int p_graph, const LocalVector<int> &p_nodes) const {
	ERR_FAIL_INDEX_V(p_graph, int(graphs.size()), String());
	const Graph &graph = graphs[p_graph];
	HashSet<int> selected;
	for (const int id : p_nodes) {
		selected.insert(id);
	}
	Vector<String> texts;
	// The nodes are stored in the order of the script.
	for (uint32_t i = 1; i < graph.nodes.size(); i++) {
		if (!selected.has(i) || !graph.nodes[i].statement) {
			continue;
		}
		bool nested = false;
		for (int parent = graph.nodes[i].parent; parent > 0; parent = graph.nodes[parent].parent) {
			nested = nested || selected.has(parent);
		}
		if (!nested) {
			texts.push_back(get_node_text(p_graph, i));
		}
	}
	return String("\n").join(texts);
}

Error HEBlueprint::set_node_text(int p_graph, int p_node, const String &p_text) {
	ERR_FAIL_INDEX_V(p_graph, int(graphs.size()), ERR_INVALID_PARAMETER);
	ERR_FAIL_INDEX_V(p_node, int(graphs[p_graph].nodes.size()), ERR_INVALID_PARAMETER);
	const GraphNode &node = graphs[p_graph].nodes[p_node];
	if (node.kind == NODE_ENTRY) {
		return set_member_text(graphs[p_graph].member, p_text);
	}
	if (p_text == get_node_text(p_graph, p_node)) {
		return OK;
	}
	if (p_text.strip_edges().is_empty()) {
		LocalVector<int> removed;
		removed.push_back(p_node);
		return remove_nodes(p_graph, removed);
	}
	LocalVector<Edit> edits;
	if (!node.statement) {
		for (uint32_t i = 0; i < graphs[p_graph].nodes[node.parent].fields.size(); i++) {
			if (graphs[p_graph].nodes[node.parent].fields[i].from_node == p_node) {
				return set_field(p_graph, node.parent, i, p_text);
			}
		}
		return _fail("The value is not in use.");
	}
	if (node.own_lines) {
		edits.push_back({ node.block_start, node.block_end, reindent(p_text.rstrip(" \t\n"), String(), _line_indent(node.start)) + "\n" });
	} else {
		edits.push_back({ node.start, node.end, p_text.strip_edges() });
	}
	return _apply(edits);
}

String HEBlueprint::get_member_text(int p_member) const {
	ERR_FAIL_INDEX_V(p_member, int(members.size()), String());
	const Member &member = members[p_member];
	if (!member.own_lines) {
		return source.substr(member.start, member.end - member.start);
	}
	return reindent(source.substr(member.block_start, member.block_end - member.block_start), _line_indent(member.start), String()).rstrip("\n");
}

Error HEBlueprint::set_member_text(int p_member, const String &p_text) {
	ERR_FAIL_INDEX_V(p_member, int(members.size()), ERR_INVALID_PARAMETER);
	const Member &member = members[p_member];
	if (p_text == get_member_text(p_member)) {
		return OK;
	}
	LocalVector<Edit> edits;
	if (member.kind == MEMBER_HEADER) {
		// Keeps the blank lines before the first member.
		const String old = source.substr(member.block_start, member.block_end - member.block_start);
		const String gap = old.substr(old.rstrip("\n").length());
		edits.push_back({ member.block_start, member.block_end, p_text.rstrip("\n") + (gap.is_empty() ? "\n" : gap) });
	} else if (member.own_lines) {
		edits.push_back({ member.block_start, member.block_end, p_text.strip_edges().is_empty() ? String() : reindent(p_text.rstrip(" \t\n"), String(), _line_indent(member.start)) + "\n" });
	} else {
		edits.push_back({ member.start, member.end, p_text.strip_edges() });
	}
	return _apply(edits);
}

Error HEBlueprint::rename_member(int p_member, const String &p_name) {
	ERR_FAIL_INDEX_V(p_member, int(members.size()), ERR_INVALID_PARAMETER);
	if (members[p_member].name_start < 0) {
		return _fail("The name can't be changed here.");
	}
	return p_name == members[p_member].name ? OK : _rename(members[p_member].name_start, p_name);
}

Error HEBlueprint::remove_member(int p_member) {
	ERR_FAIL_INDEX_V(p_member, int(members.size()), ERR_INVALID_PARAMETER);
	const Member &member = members[p_member];
	if (member.kind == MEMBER_HEADER) {
		return _fail("The script itself can't be removed.");
	}
	LocalVector<Edit> edits;
	if (member.own_lines) {
		int start = member.block_start;
		// Leaves the same space there was between the members around it.
		while (start > 1 && source[start - 1] == '\n' && source[start - 2] == '\n') {
			start--;
		}
		edits.push_back({ start, member.block_end, String() });
		if (member.parent >= 0) {
			bool alone = true;
			for (uint32_t i = 0; i < members.size(); i++) {
				alone = alone && (int(i) == p_member || members[i].parent != member.parent);
			}
			if (alone && members[member.parent].kind == MEMBER_CLASS) {
				edits[0].text = _line_indent(member.start) + "pass\n";
			}
		}
	} else {
		return _fail("This member shares its line with other code. Edit it in the script.");
	}
	return _apply(edits);
}

String HEBlueprint::get_unique_name(const String &p_base) const {
	HashSet<String> names;
	for (const Member &member : members) {
		names.insert(member.name);
	}
	String name = p_base;
	for (int i = 2; names.has(name); i++) {
		name = vformat("%s_%d", p_base, i);
	}
	return name;
}

Error HEBlueprint::add_member(MemberKind p_kind, const String &p_text, int p_parent) {
	const Member *last = nullptr; // Last one of its kind.
	const Member *first_function = nullptr;
	const Member *final = nullptr;
	for (const Member &member : members) {
		if (member.kind == MEMBER_HEADER || member.parent != p_parent) {
			continue;
		}
		if (member.kind == p_kind) {
			last = &member;
		}
		if (member.kind == MEMBER_FUNCTION && !first_function) {
			first_function = &member;
		}
		final = &member;
	}
	const bool is_function = p_kind == MEMBER_FUNCTION || p_kind == MEMBER_CLASS;
	const String indent = p_parent >= 0 ? _line_indent(members[p_parent].start) + get_indent_unit() : String();
	const String separation = p_parent >= 0 ? "\n" : "\n\n";
	const String unit = get_indent_unit();
	String text = p_text;
	if (unit != "\t") {
		text = text.replace("\t", unit);
	}
	text = reindent(text, String(), indent) + "\n";

	LocalVector<Edit> edits;
	if (is_function) {
		const Member *anchor = final;
		const int offset = anchor ? anchor->block_end : (p_parent >= 0 ? members[p_parent].block_end : source.length() + (source.ends_with("\n") || source.is_empty() ? 0 : 1));
		edits.push_back({ offset, offset, (offset > 0 ? separation : String()) + text });
	} else if (last) {
		edits.push_back({ last->block_end, last->block_end, text });
	} else if (first_function) {
		edits.push_back({ first_function->block_start, first_function->block_start, text + separation });
	} else {
		const int offset = final ? final->block_end : (p_parent >= 0 ? members[p_parent].block_end : source.length() + (source.ends_with("\n") || source.is_empty() ? 0 : 1));
		edits.push_back({ offset, offset, (final || offset == 0 ? String() : String("\n")) + text });
	}
	return _apply(edits);
}
