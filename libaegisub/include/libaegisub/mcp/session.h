// Copyright (c) 2026, Aegisub Sakiko Edition contributors
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

/// @file session.h
/// @brief Server side of the Model Context Protocol
/// @ingroup libaegisub

#pragma once

#include <libaegisub/cajun/elements.h>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace agi::mcp {

struct Tool;

/// A tool call requested by the MCP client, whose arguments are valid
struct ToolCall {
	/// Identifies the call in the calls to and from the session
	int64_t id;
	Tool const* tool;
	json::Object arguments;

	ToolCall(int64_t id, Tool const* tool, json::Object arguments)
	: id(id), tool(tool), arguments(std::move(arguments)) { }
	// See Tool
	ToolCall(ToolCall&&) = default;
	ToolCall& operator=(ToolCall&&) = default;
};

/// A session with an MCP client. This handles the protocol, but neither how
/// the messages are carried nor what the tools do.
class Session {
public:
	struct Handlers {
		/// Send a message, which has no newlines, to the client
		std::function<void (std::string)> send;
		/// Start a tool call. This must result in a call to Finish(), either
		/// right away or later, unless the call is cancelled.
		std::function<void (ToolCall)> call;
		/// The client is no longer interested in the result of a call
		std::function<void (int64_t)> cancel;
	};

	/// @param version Version of Aegisub to report to the client
	Session(std::string version, Handlers handlers);

	/// Handle a message from the client
	void Receive(std::string_view message);

	/// Send the result of a tool call. Does nothing if it was cancelled.
	void Finish(int64_t call, json::Object const& result);

	/// Report the progress of a tool call, if the client asked for it
	void Progress(int64_t call, double progress, std::optional<double> total, std::string const& message);

	/// Is this call neither finished nor cancelled?
	bool IsPending(int64_t call) const { return calls.contains(call); }

private:
	struct Pending {
		/// Serialized ID of the client's request
		std::string request;
		/// Serialized token for progress notifications, empty if not wanted
		std::string progress_token;
	};

	std::string version;
	Handlers handlers;
	std::map<int64_t, Pending> calls;
	int64_t next_call = 1;

	void Respond(std::string const& request, json::Object const& result);
	void RespondError(std::string const& request, int code, std::string message);
	void Request(std::string const& id, std::string const& method, json::Object params);
	void Notification(std::string const& method, json::Object const& params);
	void Initialize(std::string const& id, json::Object const& params);
	void CallTool(std::string const& id, json::Object params);
};

}
