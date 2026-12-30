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

/// @file local_socket.h
/// @brief Connection between Aegisub and the MCP bridge
/// @ingroup libaegisub
///
/// Each Aegisub window which accepts MCP connections has a Unix domain socket,
/// in a directory only the user has access to. The socket is named after the
/// window's ID: the process ID, followed by a number if the process has
/// several windows, such as 123 and 123-2.
/// Both ends send JSON objects, one per line:
///
/// - Aegisub first introduces itself:
///   {"hello": {"wire": 1, "id": "123", "version": "...", "title": "..."}}
/// - The bridge calls a tool: {"id": 1, "tool": "...", "arguments": {...}}
/// - Aegisub may report progress:
///   {"id": 1, "progress": 5.0, "total": 10.0, "message": "..."}
/// - and answers: {"id": 1, "result": {...}}, an MCP tool result
/// - unless the bridge has cancelled the call: {"cancel": 1}

#pragma once

#include <libaegisub/fs.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/local/stream_protocol.hpp>

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace agi::mcp {

/// Version of the messages above, to be increased when they change
constexpr int WireVersion = 1;

/// Longest accepted message. Images are the largest thing to go through.
constexpr size_t MaxMessageSize = 64 * 1024 * 1024;

/// Directory with the sockets of the current user. The environment variable
/// AEGISUB_MCP_DIR replaces it, to keep tests away from the user's Aegisub.
fs::path SocketDirectory();

/// Socket of the window with the given ID
fs::path SocketPath(fs::path const& directory, std::string const& id);

/// IDs which have a socket. Some may be from an Aegisub which crashed.
std::vector<std::string> ListSockets(fs::path const& directory);

/// One end of a connection.
///
/// All methods must be called from the thread running the io_context, which
/// also calls the handlers.
class Connection final : public std::enable_shared_from_this<Connection> {
public:
	using Socket = boost::asio::local::stream_protocol::socket;

	/// Called with each message received, without the newline
	using MessageHandler = std::function<void (std::string_view)>;
	/// Called once when the other end closes the connection or breaks it
	using CloseHandler = std::function<void ()>;

	explicit Connection(Socket socket);

	/// Start receiving messages. The handlers are kept until the connection
	/// is closed, and can be replaced by calling this again.
	void SetHandlers(MessageHandler on_message, CloseHandler on_close);

	/// Send a message, which must not contain newlines
	void Send(std::string message);

	/// Close the connection, without calling the close handler
	void Close();

	bool IsOpen() const { return socket.is_open(); }

private:
	Socket socket;
	MessageHandler on_message;
	CloseHandler on_close;
	std::string input;
	std::deque<std::string> output;
	bool reading = false;

	void Read();
	void Write();
	void Fail();
};

/// Accepts connections on a socket, which it creates and removes
class Listener final {
public:
	using AcceptHandler = std::function<void (std::shared_ptr<Connection>)>;

	/// @throws EnvironmentError if the socket can't be created
	Listener(boost::asio::io_context& context, fs::path path, AcceptHandler on_accept);
	~Listener();

private:
	fs::path path;
	boost::asio::local::stream_protocol::acceptor acceptor;
	AcceptHandler on_accept;

	void Accept();
};

}
