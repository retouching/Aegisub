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

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace agi::mcp {

class Connection;

/// What the MCP client talks to. It finds the Aegisub windows, connects to one
/// of them when needed and passes the tool calls on to it.
///
/// Everything happens in the thread running the io_context.
class Bridge final {
public:
	/// @param directory Where to look for sockets, see SocketDirectory()
	/// @param version Version to report to the client
	/// @param send Sends a message to the client
	/// @param launch Starts Aegisub and returns right away, or throws an agi::Exception
	Bridge(boost::asio::io_context& context, fs::path directory, std::string version, std::function<void (std::string)> send, std::function<void ()> launch);
	~Bridge();

	/// Handle a message from the client
	void Receive(std::string_view message) { session.Receive(message); }

private:
	/// An Aegisub window which has introduced itself
	struct Window {
		std::shared_ptr<Connection> connection;
		std::string id;
		std::string version;
		std::string title;
		/// Speaks the same version of the protocol as this bridge
		bool compatible = false;
	};

	boost::asio::io_context& context;
	fs::path directory;
	Session session;
	std::function<void ()> launch;

	/// The window in use. The connection is null if there is none.
	Window current;
	/// The window in use was closed, and the client hasn't looked at what
	/// has replaced it yet
	bool lost = false;

	void Call(ToolCall call);
	void Cancel(int64_t call);
	void ListWindows(int64_t call);
	void SelectWindow(int64_t call, std::string const& id);
	void Launch(int64_t call);
	/// Wait for a window which isn't one of the old ones
	void WaitForWindow(int64_t call, std::vector<std::string> old, std::chrono::steady_clock::time_point deadline);

	/// Connect to each window, then pass them on
	void FindWindows(std::function<void (std::vector<Window>)> callback);
	void Use(Window window);
	void Forward(ToolCall const& call);
	void ReceiveFromWindow(std::string_view message);
	void WindowClosed();

	/// Calls passed on to the current window
	std::vector<int64_t> forwarded;
};

}
