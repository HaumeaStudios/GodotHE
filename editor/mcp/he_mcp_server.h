/**************************************************************************/
/*  he_mcp_server.h                                                       */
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

#include "core/io/tcp_server.h"
#include "editor/mcp/he_mcp_tools.h"
#include "scene/main/node.h"

// Model Context Protocol server of the editor. Only listens on this machine, and every request needs the user's token.
class HEMCPServer : public Node {
	GDCLASS(HEMCPServer, Node);

	struct Client {
		Ref<StreamPeerTCP> peer;
		Vector<uint8_t> input;
		Vector<uint8_t> output;
		int written = 0;
		uint64_t last_activity = 0;
		bool close_when_written = false;
		Ref<HEMCPCall> call;
		Variant call_id;
	};

	Ref<TCPServer> server;
	List<Client> clients;
	HEMCPTools *tools = nullptr;
	int port = 0;
	int calls_made = 0;
	String error;
	bool polling = false;
	bool update_pending = false;

	void _settings_changed();
	void _poll();
	bool _poll_client(Client &r_client);
	bool _take_request(Client &r_client);
	void _handle_message(Client &r_client, const Dictionary &p_message);
	void _finish_call(Client &r_client);
	void _respond(Client &r_client, int p_status, const Variant &p_body = Variant(), const String &p_headers = String());
	void _respond_error(Client &r_client, const Variant &p_id, int p_code, const String &p_message);

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	static String get_token();
	static void renew_token();

	bool is_listening() const;
	int get_port() const { return port; }
	String get_error() const { return error; }
	String get_url() const;
	int get_calls_made() const { return calls_made; }
	void update_state();

	HEMCPServer();
	~HEMCPServer();
};
