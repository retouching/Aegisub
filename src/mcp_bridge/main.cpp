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

/// @file main.cpp
/// @brief MCP server which connects an MCP client, such as Claude Code or Codex, to Aegisub
///
/// The client starts this program, and talks to it over the standard input
/// and output. It can't talk to Aegisub itself this way, since Aegisub is
/// usually already running, and has no standard input and output on Windows.

#include "git_version.h"

#include "launch.h"

#include <libaegisub/exception.h>
#include <libaegisub/mcp/bridge.h>
#include <libaegisub/mcp/local_socket.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/post.hpp>

#include <cstdio>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

// windows.h, included by Boost, renames agi::Exception::GetMessage
#undef GetMessage

int main() try {
#ifdef _WIN32
	// Messages end with a newline alone
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(_fileno(stdout), _O_BINARY);
#endif

	boost::asio::io_context context(1);
	auto work = boost::asio::make_work_guard(context);

	agi::mcp::Bridge bridge(context, agi::mcp::SocketDirectory(), BUILD_GIT_VERSION_STRING, [&](std::string message) {
		message += '\n';
		if (std::fwrite(message.data(), 1, message.size(), stdout) != message.size() || std::fflush(stdout))
			context.stop(); // The client is gone
	}, LaunchAegisub);

	// Standard input can't be read asynchronously on all platforms
	std::thread reader([&] {
		std::string line;
		while (std::getline(std::cin, line)) {
			if (line.ends_with('\r')) line.pop_back();
			if (!line.empty())
				boost::asio::post(context, [&bridge, line = std::move(line)] { bridge.Receive(line); });
			line.clear();
		}
		// The client closes the standard input to end the session
		context.stop();
	});
	// It may be stuck reading if the client only closed the standard output
	reader.detach();

	context.run();
	std::fflush(stdout);
	// Don't destroy anything the reader may still use
	std::_Exit(0);
}
catch (agi::Exception const& e) {
	std::cerr << "aegisub-mcp: " << e.GetMessage() << std::endl;
	return 1;
}
catch (std::exception const& e) {
	std::cerr << "aegisub-mcp: " << e.what() << std::endl;
	return 1;
}
