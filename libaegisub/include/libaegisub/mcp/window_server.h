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

/// @file window_server.h
/// @brief Aegisub's end of the connections with MCP bridges
/// @ingroup libaegisub

#pragma once

#include <libaegisub/cajun/elements.h>
#include <libaegisub/fs.h>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace agi::mcp {

struct Tool;

/// Accepts connections from MCP bridges and hands their tool calls to Aegisub.
///
/// Each window has its own. It runs in a separate thread. Its methods and those of Call can be
/// called from any thread, even after the server has been destroyed for the
/// latter.
class WindowServer final {
	struct Impl;
	std::shared_ptr<Impl> impl;

public:
	/// A tool call, whose arguments are valid
	struct Call {
		Call() = default;
		// See Tool
		Call(Call&&) = default;
		Call& operator=(Call&&) = default;

		Tool const* tool;
		json::Object arguments;
		/// Send the result. Must be called exactly once.
		std::function<void (json::Object)> finish;
		/// Report progress, as the part done and if known the total
		std::function<void (double, std::optional<double>, std::string)> progress;
		/// Set when nobody is waiting for the result any longer
		std::shared_ptr<const std::atomic<bool>> cancelled;
	};

	/// Called from the server's thread, so it must return quickly
	using Handler = std::function<void (Call)>;
	/// Called from the server's thread with the number of connections
	using ConnectionsHandler = std::function<void (size_t)>;

	/// @param directory Where to create the socket, see SocketDirectory()
	/// @param id Identifies this window, see local_socket.h
	/// @throws EnvironmentError if the socket can't be created
	WindowServer(fs::path const& directory, std::string id, std::string version, Handler handler, ConnectionsHandler on_connections = nullptr);
	~WindowServer();

	/// Set what to show the user to tell this window from others
	void SetTitle(std::string title);
};

}
