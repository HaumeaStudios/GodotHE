/**************************************************************************/
/*  he_mcp_server.cpp                                                     */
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

#include "he_mcp_server.h"

#include "core/config/engine.h"
#include "core/crypto/crypto.h"
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "editor/editor_node.h"
#include "editor/settings/editor_settings.h"

static constexpr int MAX_CLIENTS = 32;
static constexpr int MAX_HEADER = 16 * 1024;
static constexpr int MAX_BODY = 16 * 1024 * 1024;
static constexpr int PORT_ATTEMPTS = 10;
static constexpr uint64_t IDLE_TIMEOUT_MSEC = 120000;

static const char *PROTOCOL_VERSIONS[] = { "2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05" };

static const char *INSTRUCTIONS =
		"This server is the Godot HE editor that the user has open. Scene tools act on the open scene and go through the undo history of the editor. "
		"Nothing is written to scene files until scene_save. The project is a standard Godot project and must keep opening in official Godot. "
		"Check class_docs instead of guessing the API, and read the errors that script_write, run and logs return.";

String HEMCPServer::get_token() {
	const String token = EDITOR_GET("network/he_mcp/token");
	if (token.length() >= 32) {
		return token;
	}
	renew_token();
	return EDITOR_GET("network/he_mcp/token");
}

void HEMCPServer::renew_token() {
	Ref<Crypto> crypto = Crypto::create();
	ERR_FAIL_COND(crypto.is_null());
	const PackedByteArray bytes = crypto->generate_random_bytes(32);
	ERR_FAIL_COND(bytes.size() != 32);
	EditorSettings::get_singleton()->set_setting("network/he_mcp/token", String::hex_encode_buffer(bytes.ptr(), bytes.size()));
	EditorSettings::save();
}

static bool tokens_match(const String &p_given, const String &p_expected) {
	const CharString given = p_given.utf8();
	const CharString expected = p_expected.utf8();
	if (given.length() != expected.length() || expected.length() == 0) {
		return false;
	}
	uint8_t difference = 0;
	for (int i = 0; i < expected.length(); i++) {
		difference |= uint8_t(given[i]) ^ uint8_t(expected[i]);
	}
	return difference == 0;
}

static bool is_local_host(const String &p_host) {
	const String host = p_host.to_lower();
	return host == "127.0.0.1" || host == "localhost" || host.begins_with("127.0.0.1:") || host.begins_with("localhost:");
}

bool HEMCPServer::is_listening() const {
	return server.is_valid() && server->is_listening();
}

String HEMCPServer::get_url() const {
	return vformat("http://127.0.0.1:%d/mcp", is_listening() ? port : int(EDITOR_GET("network/he_mcp/port")));
}

void HEMCPServer::update_state() {
	const bool enabled = EDITOR_GET("network/he_mcp/enabled");
	const int wanted = EDITOR_GET("network/he_mcp/port");
	if (is_listening() && (!enabled || port < wanted || port >= wanted + PORT_ATTEMPTS)) {
		server->stop();
		clients.clear();
	}
	error = String();
	if (enabled && !is_listening()) {
		get_token();
		server.instantiate();
		// Other open editors may use the first ports.
		for (int i = 0; i < PORT_ATTEMPTS && !server->is_listening() && wanted + i <= 65535; i++) {
			if (server->listen(wanted + i, IPAddress("127.0.0.1")) == OK) {
				port = wanted + i;
			}
		}
		if (!server->is_listening()) {
			error = vformat(TTR("Ports %d to %d are in use."), wanted, MIN(wanted + PORT_ATTEMPTS - 1, 65535));
		}
	}
	set_process_internal(is_listening());
	emit_signal(SNAME("state_changed"));
}

void HEMCPServer::_settings_changed() {
	if (EditorSettings::get_singleton()->check_changed_settings_in_group("network/he_mcp")) {
		update_state();
	}
}

void HEMCPServer::_poll() {
	while (server->is_connection_available()) {
		Ref<StreamPeerTCP> peer = server->take_connection();
		if (peer.is_null() || clients.size() >= MAX_CLIENTS) {
			continue;
		}
		peer->set_no_delay(true);
		Client client;
		client.peer = peer;
		client.last_activity = OS::get_singleton()->get_ticks_msec();
		clients.push_back(client);
	}
	for (List<Client>::Element *E = clients.front(); E;) {
		List<Client>::Element *next = E->next();
		if (!_poll_client(E->get())) {
			clients.erase(E);
		}
		E = next;
	}
}

bool HEMCPServer::_poll_client(Client &r_client) {
	r_client.peer->poll();
	const bool connected = r_client.peer->get_status() == StreamPeerSocket::STATUS_CONNECTED;
	const uint64_t now = OS::get_singleton()->get_ticks_msec();

	if (r_client.call.is_valid()) {
		tools->poll(r_client.call);
		if (r_client.call->done) {
			_finish_call(r_client);
		}
		r_client.last_activity = now;
	}
	if (!connected) {
		return false;
	}

	const int available = r_client.peer->get_available_bytes();
	if (available > 0) {
		const int offset = r_client.input.size();
		if (offset + available > MAX_HEADER + MAX_BODY) {
			return false;
		}
		r_client.input.resize(offset + available);
		int received = 0;
		if (r_client.peer->get_partial_data(r_client.input.ptrw() + offset, available, received) != OK) {
			return false;
		}
		r_client.input.resize(offset + received);
		r_client.last_activity = now;
	}
	while (r_client.call.is_null() && r_client.output.is_empty() && !r_client.close_when_written && _take_request(r_client)) {
	}

	if (r_client.written < r_client.output.size()) {
		int sent = 0;
		if (r_client.peer->put_partial_data(r_client.output.ptr() + r_client.written, r_client.output.size() - r_client.written, sent) != OK) {
			return false;
		}
		r_client.written += sent;
		if (sent > 0) {
			r_client.last_activity = now;
		}
	}
	if (r_client.written == r_client.output.size() && r_client.written > 0) {
		r_client.output.clear();
		r_client.written = 0;
		if (r_client.close_when_written) {
			r_client.peer->disconnect_from_host();
			return false;
		}
	}
	return now - r_client.last_activity < IDLE_TIMEOUT_MSEC;
}

// Returns whether a whole request was taken from the input.
bool HEMCPServer::_take_request(Client &r_client) {
	const uint8_t *data = r_client.input.ptr();
	const int size = r_client.input.size();
	int header_end = -1;
	for (int i = 0; i + 3 < MIN(size, MAX_HEADER); i++) {
		if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' && data[i + 3] == '\n') {
			header_end = i;
			break;
		}
	}
	if (header_end < 0) {
		if (size >= MAX_HEADER) {
			r_client.close_when_written = true;
			_respond(r_client, 431);
		}
		return false;
	}

	const Vector<String> lines = String::utf8((const char *)data, header_end).split("\r\n");
	const Vector<String> request = lines[0].split(" ");
	HashMap<String, String> headers;
	for (int i = 1; i < lines.size(); i++) {
		const int colon = lines[i].find_char(':');
		if (colon > 0) {
			headers[lines[i].left(colon).to_lower()] = lines[i].substr(colon + 1).strip_edges();
		}
	}
	const auto get_header = [&](const char *p_name) {
		const String *value = headers.getptr(p_name);
		return value ? *value : String();
	};
	const String length_text = get_header("content-length");
	const int64_t length = length_text.is_empty() ? 0 : length_text.to_int();
	if (request.size() != 3 || length < 0 || length > MAX_BODY || (!length_text.is_empty() && !length_text.is_valid_int()) || headers.has("transfer-encoding")) {
		r_client.close_when_written = true;
		_respond(r_client, length > MAX_BODY ? 413 : 400);
		return false;
	}

	// Checked before waiting for the body. A web page can reach local ports, so browsers are kept out by origin and host.
	const String origin = get_header("origin");
	int refusal = 0;
	if (!is_local_host(get_header("host")) || (!origin.is_empty() && !is_local_host(origin.get_slice("://", 1)))) {
		refusal = 403;
	} else if (!tokens_match(get_header("authorization").trim_prefix("Bearer ").trim_prefix("bearer "), get_token())) {
		refusal = 401;
	} else if (request[1].get_slicec('?', 0) != "/mcp") {
		refusal = 404;
	}
	if (refusal) {
		r_client.close_when_written = true;
		_respond(r_client, refusal, Variant(), refusal == 401 ? "WWW-Authenticate: Bearer\r\n" : "");
		return false;
	}
	const int total = header_end + 4 + int(length);
	if (size < total) {
		return false;
	}
	const String body = String::utf8((const char *)data + header_end + 4, int(length));
	r_client.input = r_client.input.slice(total);
	r_client.close_when_written = get_header("connection").to_lower() == "close";

	if (request[0] == "DELETE") {
		_respond(r_client, 200);
		return true;
	}
	if (request[0] != "POST") {
		_respond(r_client, 405, Variant(), "Allow: POST, DELETE\r\n");
		return true;
	}
	JSON json;
	if (json.parse(body) != OK) {
		_respond_error(r_client, Variant(), -32700, "The body is not valid JSON.");
		return true;
	}
	if (json.get_data().get_type() != Variant::DICTIONARY) {
		_respond_error(r_client, Variant(), -32600, "Send one JSON-RPC message per request.");
		return true;
	}
	_handle_message(r_client, json.get_data());
	return true;
}

void HEMCPServer::_handle_message(Client &r_client, const Dictionary &p_message) {
	const String method = p_message.get("method", "");
	Variant id = p_message.get("id", Variant());
	if (id.get_type() == Variant::FLOAT && double(id) == Math::floor(double(id))) {
		id = int64_t(id);
	}
	if (id.get_type() == Variant::NIL) {
		// Notifications and responses have no answer.
		_respond(r_client, 202);
		return;
	}
	const Variant raw_params = p_message.get("params", Dictionary());
	const Dictionary params = raw_params.get_type() == Variant::DICTIONARY ? Dictionary(raw_params) : Dictionary();
	const HEMCPTools::Access access = HEMCPTools::Access(int(EDITOR_GET("network/he_mcp/access")));

	Dictionary result;
	if (method == "initialize") {
		const String requested = params.get("protocolVersion", "");
		String version = PROTOCOL_VERSIONS[0];
		for (const char *supported : PROTOCOL_VERSIONS) {
			if (requested == supported) {
				version = requested;
			}
		}
		Dictionary tools_capability;
		tools_capability["listChanged"] = false;
		Dictionary capabilities;
		capabilities["tools"] = tools_capability;
		Dictionary info;
		info["name"] = "godot-he";
		info["title"] = "Godot HE";
		info["version"] = Engine::get_singleton()->get_version_info()["string"];
		result["protocolVersion"] = version;
		result["capabilities"] = capabilities;
		result["serverInfo"] = info;
		result["instructions"] = INSTRUCTIONS;
	} else if (method == "tools/list") {
		result["tools"] = tools->list_tools(access);
	} else if (method == "tools/call") {
		const String name = params.get("name", "");
		if (!tools->has_tool(name)) {
			_respond_error(r_client, id, -32602, vformat("There is no tool \"%s\".", name));
			return;
		}
		const Variant arguments = params.get("arguments", Dictionary());
		Ref<HEMCPCall> call;
		call.instantiate();
		call->tool = name;
		call->read_only = access == HEMCPTools::ACCESS_READ_ONLY;
		if (arguments.get_type() == Variant::DICTIONARY) {
			call->arguments = arguments;
		}
		r_client.call = call;
		r_client.call_id = id;
		calls_made++;
		if (tools->get_tool_access(name) > access) {
			call->fail("The user only allows reading. The access can be changed in the MCP panel of the editor.");
		} else {
			tools->start(call);
		}
		if (call->done) {
			_finish_call(r_client);
		}
		return;
	} else if (method != "ping") {
		_respond_error(r_client, id, -32601, vformat("The method \"%s\" is not supported.", method));
		return;
	}

	Dictionary response;
	response["jsonrpc"] = "2.0";
	response["id"] = id;
	response["result"] = result;
	_respond(r_client, 200, response);
}

void HEMCPServer::_finish_call(Client &r_client) {
	const Ref<HEMCPCall> call = r_client.call;
	r_client.call.unref();
	Dictionary result;
	result["content"] = call->content;
	result["isError"] = call->failed;
	Dictionary response;
	response["jsonrpc"] = "2.0";
	response["id"] = r_client.call_id;
	response["result"] = result;
	_respond(r_client, 200, response);
	String summary = call->arguments.is_empty() ? String() : JSON::stringify(call->arguments);
	if (summary.length() > 160) {
		summary = summary.left(160) + "...";
	}
	emit_signal(SNAME("tool_called"), call->tool, summary, call->failed ? String(Dictionary(call->content[0])["text"]) : String());
}

void HEMCPServer::_respond_error(Client &r_client, const Variant &p_id, int p_code, const String &p_message) {
	Dictionary description;
	description["code"] = p_code;
	description["message"] = p_message;
	Dictionary response;
	response["jsonrpc"] = "2.0";
	response["id"] = p_id;
	response["error"] = description;
	_respond(r_client, 200, response);
}

void HEMCPServer::_respond(Client &r_client, int p_status, const Variant &p_body, const String &p_headers) {
	String reason = "OK";
	switch (p_status) {
		case 202:
			reason = "Accepted";
			break;
		case 400:
			reason = "Bad Request";
			break;
		case 401:
			reason = "Unauthorized";
			break;
		case 403:
			reason = "Forbidden";
			break;
		case 404:
			reason = "Not Found";
			break;
		case 405:
			reason = "Method Not Allowed";
			break;
		case 413:
			reason = "Content Too Large";
			break;
		case 431:
			reason = "Request Header Fields Too Large";
			break;
	}
	const CharString body = p_body.get_type() == Variant::NIL ? CharString() : JSON::stringify(p_body, "", false, true).utf8();
	const CharString head = vformat("HTTP/1.1 %d %s\r\n%sContent-Type: application/json\r\nContent-Length: %d\r\nCache-Control: no-store\r\nConnection: %s\r\n\r\n", p_status, reason, p_headers, body.length(), r_client.close_when_written ? "close" : "keep-alive").utf8();
	const int offset = r_client.output.size();
	r_client.output.resize(offset + head.length() + body.length());
	memcpy(r_client.output.ptrw() + offset, head.get_data(), head.length());
	if (body.length() > 0) {
		memcpy(r_client.output.ptrw() + offset + head.length(), body.get_data(), body.length());
	}
}

void HEMCPServer::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			// Skip the server for one-shot command-line tools, which run and quit. A headless
			// editor session that stays open (for example driven by an assistant) still gets it.
			static const char *one_shot_flags[] = { "--export-release", "--export-debug", "--export-pack", "--import",
				"--script", "--doctool", "--gdscript-docs", "--build-solutions", "--validate-extension-api",
				"--dump-extension-api", "--dump-gdextension-interface", "--convert-3to4", "--validate-conversion-3to4",
				"--he-compile-gdscript", "--he-test", nullptr };
			for (const List<String>::Element *E = OS::get_singleton()->get_cmdline_args().front(); E; E = E->next()) {
				for (int i = 0; one_shot_flags[i]; i++) {
					if (E->get() == one_shot_flags[i]) {
						return;
					}
				}
			}
			tools->setup();
			EditorSettings::get_singleton()->connect("settings_changed", callable_mp(this, &HEMCPServer::_settings_changed));
			update_state();
		} break;

		case NOTIFICATION_INTERNAL_PROCESS: {
			_poll();
		} break;

		case NOTIFICATION_EXIT_TREE: {
			clients.clear();
			if (server.is_valid()) {
				server->stop();
			}
		} break;
	}
}

void HEMCPServer::_bind_methods() {
	ADD_SIGNAL(MethodInfo("state_changed"));
	ADD_SIGNAL(MethodInfo("tool_called", PropertyInfo(Variant::STRING, "tool"), PropertyInfo(Variant::STRING, "arguments"), PropertyInfo(Variant::STRING, "error")));
}

HEMCPServer::HEMCPServer() {
	set_process_mode(PROCESS_MODE_ALWAYS);
	tools = memnew(HEMCPTools);
}

HEMCPServer::~HEMCPServer() {
	memdelete(tools);
}
