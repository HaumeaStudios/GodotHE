/**************************************************************************/
/*  he_script_outline.h                                                   */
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

#include "../gdscript_parser.h"

// The text of a script with only its declarations: function bodies and the values that need code are gone, so
// it still has the same members, types and signatures. It is what is exported when a game only has native code.
class HEScriptOutline {
	struct Edit {
		int start = 0;
		int end = 0;
		String text;
		bool operator<(const Edit &p_other) const { return start < p_other.start; }
	};

	using Token = GDScriptTokenizer::Token;

	String source;
	LocalVector<int> lines;
	LocalVector<Token> tokens;
	LocalVector<Edit> edits;

	int _get_start(uint32_t p_token) const;
	int _get_end(uint32_t p_token) const;
	uint32_t _find(const GDScriptParser::Node *p_node) const;
	uint32_t _find_after(uint32_t p_token, Token::Type p_type) const;
	uint32_t _skip_block(uint32_t p_token) const;
	uint32_t _skip_expression(uint32_t p_token) const;

	void _tokenize();
	void _empty_body(uint32_t p_colon, bool p_returns);
	void _remove_value(const GDScriptParser::AssignableNode *p_node, bool p_is_parameter);
	void _add_function(const GDScriptParser::FunctionNode *p_function);
	void _add_accessors(const GDScriptParser::VariableNode *p_variable);
	void _add_class(const GDScriptParser::ClassNode *p_class);
	void _remove_comments();

	HEScriptOutline(const String &p_source);

public:
	// The tree has to be analyzed.
	static String make(const String &p_source, const GDScriptParser::ClassNode *p_tree);
};
