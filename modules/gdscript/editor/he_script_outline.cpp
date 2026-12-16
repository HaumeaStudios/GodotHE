/**************************************************************************/
/*  he_script_outline.cpp                                                 */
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

#include "he_script_outline.h"

#include "../gdscript.h"

using Token = GDScriptTokenizer::Token;

// Something of an unknown type, so it can be returned or assigned as any type.
static constexpr const char *UNKNOWN_VALUE = "str_to_var(\"\")";

static bool _opens(Token::Type p_type) {
	return p_type == Token::PARENTHESIS_OPEN || p_type == Token::BRACKET_OPEN || p_type == Token::BRACE_OPEN;
}

static bool _closes(Token::Type p_type) {
	return p_type == Token::PARENTHESIS_CLOSE || p_type == Token::BRACKET_CLOSE || p_type == Token::BRACE_CLOSE;
}

int HEScriptOutline::_get_start(uint32_t p_token) const {
	return MIN(lines[MIN(uint32_t(tokens[p_token].start_line), lines.size()) - 1] + tokens[p_token].start_column - 1, source.length());
}

int HEScriptOutline::_get_end(uint32_t p_token) const {
	return MIN(lines[MIN(uint32_t(tokens[p_token].end_line), lines.size()) - 1] + tokens[p_token].end_column - 1, source.length());
}

void HEScriptOutline::_tokenize() {
	lines.push_back(0);
	for (int i = 0; i < source.length(); i++) {
		if (source[i] == '\n') {
			lines.push_back(i + 1);
		}
	}
	GDScriptTokenizerText tokenizer;
	tokenizer.set_source_code(source);
	int depth = 0;
	while (true) {
		const Token token = tokenizer.scan();
		tokens.push_back(token);
		if (token.type == Token::TK_EOF) {
			break;
		}
		if (_opens(token.type) || _closes(token.type)) {
			depth = MAX(0, depth + (_opens(token.type) ? 1 : -1));
			tokenizer.set_multiline_mode(depth > 0);
		}
	}
}

// Every loop below stops at the end of the text, whose token is the last one.

uint32_t HEScriptOutline::_find(const GDScriptParser::Node *p_node) const {
	uint32_t first = 0;
	uint32_t last = tokens.size() - 1;
	while (first < last) {
		const uint32_t middle = (first + last) / 2;
		const Token &token = tokens[middle];
		if (token.start_line < p_node->start_line || (token.start_line == p_node->start_line && token.start_column < p_node->start_column)) {
			first = middle + 1;
		} else {
			last = middle;
		}
	}
	// Tokens without text can be at the same place.
	while (first + 1 < tokens.size() && (tokens[first].type == Token::NEWLINE || tokens[first].type == Token::INDENT || tokens[first].type == Token::DEDENT)) {
		first++;
	}
	return first;
}

uint32_t HEScriptOutline::_find_after(uint32_t p_token, Token::Type p_type) const {
	int depth = 0;
	uint32_t i = p_token;
	while (i + 1 < tokens.size() && (depth > 0 || tokens[i].type != p_type)) {
		depth += _opens(tokens[i].type) ? 1 : (_closes(tokens[i].type) ? -1 : 0);
		i++;
	}
	return i;
}

// From the token after the colon to the one after the block.
uint32_t HEScriptOutline::_skip_block(uint32_t p_token) const {
	int depth = 0;
	int indent = 0;
	uint32_t i = p_token;
	if (tokens[i].type == Token::NEWLINE && i + 1 < tokens.size() && tokens[i + 1].type == Token::INDENT) {
		indent = 1;
		i += 2;
	}
	const bool one_line = indent == 0;
	while (i + 1 < tokens.size()) {
		const Token::Type type = tokens[i].type;
		if (_opens(type)) {
			depth++;
		} else if (_closes(type)) {
			if (depth == 0) {
				return i; // A lambda in a call.
			}
			depth--;
		} else if (depth == 0) {
			if (type == Token::INDENT) {
				indent++;
			} else if (type == Token::DEDENT) {
				indent--;
				if (indent <= 0) {
					return i + 1;
				}
			} else if (type == Token::NEWLINE && one_line && indent == 0 && tokens[i + 1].type != Token::INDENT) {
				return i;
			}
		}
		i++;
	}
	return i;
}

// To the token after the expression.
uint32_t HEScriptOutline::_skip_expression(uint32_t p_token) const {
	int depth = 0;
	uint32_t i = p_token;
	while (i + 1 < tokens.size()) {
		const Token::Type type = tokens[i].type;
		if (_opens(type)) {
			depth++;
		} else if (_closes(type)) {
			if (depth == 0) {
				return i;
			}
			depth--;
		} else if (depth == 0) {
			if (type == Token::FUNC) {
				i = _skip_block(_find_after(i, Token::COLON) + 1);
				if (tokens[i - 1].type == Token::DEDENT) {
					return i;
				}
				continue;
			}
			if (type == Token::NEWLINE || type == Token::SEMICOLON || type == Token::COLON || type == Token::COMMA) {
				return i;
			}
		}
		i++;
	}
	return i;
}

void HEScriptOutline::_empty_body(uint32_t p_colon, bool p_returns) {
	uint32_t last = _skip_block(p_colon + 1) - 1;
	while (last > p_colon && (tokens[last].type == Token::NEWLINE || tokens[last].type == Token::INDENT || tokens[last].type == Token::DEDENT)) {
		last--;
	}
	Edit edit;
	edit.start = _get_end(p_colon);
	edit.end = _get_end(last);
	edit.text = p_returns ? String(" return ") + UNKNOWN_VALUE : String(" pass");
	edits.push_back(edit);
}

void HEScriptOutline::_remove_value(const GDScriptParser::AssignableNode *p_node, bool p_is_parameter) {
	// The constant values of parameters are part of the declaration of the method.
	if (!p_node->initializer || (p_is_parameter && p_node->initializer->is_constant)) {
		return;
	}
	if (p_node->initializer->is_constant && p_node->type_constraint.kind == GDScriptParser::DataType::ENUM) {
		return; // The information of the property has the enumeration.
	}
	const uint32_t name = _find(p_node->identifier);
	const uint32_t equal = _find_after(name, Token::EQUAL);
	const uint32_t after = _skip_expression(equal + 1);

	Edit edit;
	edit.start = _get_end(equal - 1);
	uint32_t last = after - 1;
	while (last > equal && (tokens[last].type == Token::NEWLINE || tokens[last].type == Token::DEDENT)) {
		last--;
	}
	edit.end = _get_end(last);

	if (p_node->infer_datatype) {
		const GDScriptParser::DataType &type = p_node->type_constraint;
		const bool is_simple = type.kind == GDScriptParser::DataType::BUILTIN || type.kind == GDScriptParser::DataType::NATIVE;
		if (!is_simple || type.is_meta_type || !type.is_hard_type()) {
			return; // The type can't be written, so it has to come from the value.
		}
		for (const GDScriptParser::DataType &element : type.container_element_types) {
			if (element.kind != GDScriptParser::DataType::BUILTIN && element.kind != GDScriptParser::DataType::NATIVE && element.kind != GDScriptParser::DataType::VARIANT) {
				return;
			}
		}
		edit.start = _get_end(name);
		edit.text = ": " + type.to_string();
	}
	if (p_is_parameter) {
		edit.text += String(" = ") + UNKNOWN_VALUE;
	}
	edits.push_back(edit);
}

void HEScriptOutline::_add_function(const GDScriptParser::FunctionNode *p_function) {
	for (const GDScriptParser::ParameterNode *parameter : p_function->parameters) {
		_remove_value(parameter, true);
	}
	if (p_function->is_abstract) {
		return;
	}
	const uint32_t name = _find(p_function->identifier);
	const StringName function = p_function->identifier->name;
	// It can also come from the method that is overridden.
	const GDScriptParser::DataType &type = p_function->return_type_constraint;
	const bool returns = type.is_hard_type() && !(type.kind == GDScriptParser::DataType::BUILTIN && type.builtin_type == Variant::NIL);
	_empty_body(_find_after(_find_after(name, Token::PARENTHESIS_OPEN), Token::COLON), returns && function != StringName("_init"));
}

void HEScriptOutline::_add_accessors(const GDScriptParser::VariableNode *p_variable) {
	uint32_t i = _find(p_variable->identifier) + 1;
	if (p_variable->infer_datatype) {
		i++; // The first colon is of the type.
	} else if (p_variable->datatype_specifier) {
		i = _find_after(i, Token::COLON) + 1;
	}
	if (p_variable->initializer) {
		i = _skip_expression(_find_after(i, Token::EQUAL) + 1);
	}
	i = _find_after(i, Token::COLON) + 1;
	for (int accessors = (p_variable->setter ? 1 : 0) + (p_variable->getter ? 1 : 0); accessors > 0; accessors--) {
		while (i + 1 < tokens.size() && !tokens[i].is_identifier()) {
			i++;
		}
		const bool is_getter = tokens[i].get_identifier() == StringName("get");
		const uint32_t colon = _find_after(i, Token::COLON);
		_empty_body(colon, is_getter);
		i = _skip_block(colon + 1);
	}
}

void HEScriptOutline::_add_class(const GDScriptParser::ClassNode *p_class) {
	for (const GDScriptParser::ClassNode::Member &member : p_class->members) {
		switch (member.type) {
			case GDScriptParser::ClassNode::Member::FUNCTION: {
				_add_function(member.function);
			} break;
			case GDScriptParser::ClassNode::Member::VARIABLE: {
				if (!member.variable->exported) { // The editor hints of the others can depend on the value.
					_remove_value(member.variable, false);
				}
				if (member.variable->property == GDScriptParser::VariableNode::PROP_INLINE) {
					_add_accessors(member.variable);
				}
			} break;
			case GDScriptParser::ClassNode::Member::CLASS: {
				_add_class(member.m_class);
			} break;
			default:
				break;
		}
	}
}

void HEScriptOutline::_remove_comments() {
	int from = 0;
	for (uint32_t i = 0; i < tokens.size(); i++) {
		const Token::Type type = tokens[i].type;
		if (type == Token::NEWLINE || type == Token::INDENT || type == Token::DEDENT) {
			continue;
		}
		const int to = type == Token::TK_EOF ? source.length() : _get_start(i);
		// There are only spaces and comments between two tokens.
		for (int start = from; start < to; start++) {
			if (source[start] == '#') {
				Edit edit;
				edit.start = start;
				while (start < to && source[start] != '\n') {
					start++;
				}
				edit.end = start;
				edits.push_back(edit);
			}
		}
		from = MAX(from, _get_end(i));
	}
}

HEScriptOutline::HEScriptOutline(const String &p_source) :
		source(p_source.replace("\r\n", "\n") + "\n") {
	_tokenize();
}

String HEScriptOutline::make(const String &p_source, const GDScriptParser::ClassNode *p_tree) {
	HEScriptOutline outline(p_source);
	outline._add_class(p_tree);
	outline._remove_comments();
	outline.edits.sort();

	String result;
	int from = 0;
	for (const Edit &edit : outline.edits) {
		if (edit.start < from) {
			continue; // Inside of what was already removed.
		}
		result += outline.source.substr(from, edit.start - from) + edit.text;
		from = edit.end;
	}
	return result + outline.source.substr(from);
}
