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

/// @file bridge.h
/// @brief Connects an MCP client to a running Aegisub
/// @ingroup libaegisub

#pragma once

#include <libaegisub/fs.h>
#include <libaegisub/mcp/session.h>

#include <boost/asio/io_context.hpp>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace agi::mcp {

class Connection;

/// What the MCP client talks to. It finds the running Aegisubs, connects to
/// one of them when needed and passes the tool calls on to it.
///
/// Everything happens in the thread running the io_context.
class Bridge final {
public:
	/// @param directory Where to look for sockets, see SocketDirectory()
	/// @param version Version to report to the client
	/// @param send Sends a message to the client
	Bridge(boost::asio::io_context& context, fs::path directory, std::string version, std::function<void (std::string)> send);
	~Bridge();

	/// Handle a message from the client
	void Receive(std::string_view message) { session.Receive(message); }

private:
	/// An Aegisub which has introduced itself
	struct Instance {
		std::shared_ptr<Connection> connection;
		int pid;
		std::string version;
		std::string title;
		/// Speaks the same version of the protocol as this bridge
		bool compatible;
	};

	boost::asio::io_context& context;
	fs::path directory;
	Session session;

	/// The Aegisub in use. The connection is null if there is none.
	Instance current{};
	/// The Aegisub in use was closed, and the client hasn't looked at what
	/// has replaced it yet
	bool lost = false;

	void Call(ToolCall call);
	void Cancel(int64_t call);
	void ListInstances(int64_t call);
	void SelectInstance(int64_t call, int pid);

	/// Connect to each running Aegisub, then pass them on
	void FindInstances(std::function<void (std::vector<Instance>)> callback);
	void Use(Instance instance);
	void Forward(ToolCall const& call);
	void ReceiveFromInstance(std::string_view message);
	void InstanceClosed();

	/// Calls passed on to the current instance
	std::vector<int64_t> forwarded;
};

}
