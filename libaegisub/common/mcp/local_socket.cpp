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

#include "libaegisub/mcp/local_socket.h"

#include "libaegisub/exception.h"
#include "libaegisub/path.h"
#include "libaegisub/util.h"

#include <boost/asio/buffer.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/write.hpp>

#include <charconv>
#include <filesystem>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace agi::mcp {
namespace {
using Protocol = boost::asio::local::stream_protocol;

/// Remove the sockets left behind by crashed processes
void RemoveStaleSockets(boost::asio::io_context& context, fs::path const& directory) {
	for (int pid : ListSockets(directory)) {
		auto path = SocketPath(directory, pid);

		// Another Aegisub may be between creating its socket and listening
		std::error_code ec;
		auto age = std::filesystem::file_time_type::clock::now() - std::filesystem::last_write_time(path, ec);
		if (!ec && age < std::chrono::minutes(1)) continue;

		boost::system::error_code error;
		Protocol::socket socket(context);
		socket.connect(Protocol::endpoint(path.string()), error);
		if (error == boost::asio::error::connection_refused)
			std::filesystem::remove(path, ec);
	}
}
}

fs::path SocketDirectory() {
	if (auto directory = util::GetEnv("AEGISUB_MCP_DIR"); directory && !directory->empty())
		return *directory;
#if !defined(_WIN32) && !defined(__APPLE__)
	// Private to the user and cleaned up when they log out. This is usually
	// XDG_RUNTIME_DIR, but MCP clients such as Codex start the bridge without
	// most of the environment, and it has to look where Aegisub listens.
	auto runtime = "/run/user/" + std::to_string(getuid());
	if (fs::DirectoryExists(runtime))
		return fs::path(runtime)/"aegisub-mcp";
#endif
	// Not affected by AEGISUB_USER_DIR nor by portable installations, so that
	// any bridge can find any Aegisub
	return Path().Decode("?state/mcp");
}

fs::path SocketPath(fs::path const& directory, int pid) {
	return directory/(std::to_string(pid) + ".sock");
}

std::vector<int> ListSockets(fs::path const& directory) {
	std::vector<int> pids;
	std::error_code ec;
	for (std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
		auto file = fs::path(it->path().filename());
		if (file.extension().string() != ".sock") continue;

		auto stem = file.stem().string();
		int pid = 0;
		auto [last, error] = std::from_chars(stem.data(), stem.data() + stem.size(), pid);
		if (error == std::errc() && last == stem.data() + stem.size() && pid > 0)
			pids.push_back(pid);
	}
	std::ranges::sort(pids);
	return pids;
}

Connection::Connection(Socket socket) : socket(std::move(socket)) { }

void Connection::SetHandlers(MessageHandler message, CloseHandler close) {
	on_message = std::move(message);
	on_close = std::move(close);
	if (!reading && IsOpen()) Read();
}

void Connection::Read() {
	reading = true;
	boost::asio::async_read_until(socket, boost::asio::dynamic_buffer(input, MaxMessageSize), '\n',
		[self = shared_from_this()](boost::system::error_code error, size_t size) {
			self->reading = false;
			if (!self->IsOpen()) return;
			if (error) return self->Fail();

			auto message = self->input.substr(0, size - 1);
			self->input.erase(0, size);

			// The handler may replace the handlers or close the connection
			auto handler = self->on_message;
			handler(message);
			if (self->IsOpen() && !self->reading) self->Read();
		});
}

void Connection::Send(std::string message) {
	if (!IsOpen()) return;
	message += '\n';
	output.push_back(std::move(message));
	if (output.size() == 1) Write();
}

void Connection::Write() {
	boost::asio::async_write(socket, boost::asio::buffer(output.front()),
		[self = shared_from_this()](boost::system::error_code error, size_t) {
			if (!self->IsOpen()) return;
			if (error) return self->Fail();
			self->output.pop_front();
			if (!self->output.empty()) self->Write();
		});
}

void Connection::Fail() {
	auto handler = std::move(on_close);
	Close();
	if (handler) handler();
}

void Connection::Close() {
	boost::system::error_code ignored;
	socket.close(ignored);
	// These may own objects which own this connection
	on_message = nullptr;
	on_close = nullptr;
}

Listener::Listener(boost::asio::io_context& context, fs::path socket_path, AcceptHandler on_accept)
: path(std::move(socket_path))
, acceptor(context)
, on_accept(std::move(on_accept))
{
	try {
		auto directory = path.parent_path();
		fs::CreateDirectory(directory);
#ifndef _WIN32
		// Windows inherits the permissions of the user's profile
		std::filesystem::permissions(directory, std::filesystem::perms::owner_all);
#endif
		RemoveStaleSockets(context, directory);

		// From a previous process with the same ID
		std::filesystem::remove(path);

		acceptor.open();
		acceptor.bind(Protocol::endpoint(path.string()));
#ifndef _WIN32
		std::filesystem::permissions(path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
#endif
		acceptor.listen();
	}
	catch (std::exception const& e) {
		// This includes paths which are too long for a socket
		throw EnvironmentError("Could not create the socket " + path.string() + ": " + e.what());
	}
	Accept();
}

Listener::~Listener() {
	boost::system::error_code ignored;
	acceptor.close(ignored);
	std::error_code ec;
	std::filesystem::remove(path, ec);
}

void Listener::Accept() {
	acceptor.async_accept([this](boost::system::error_code error, Connection::Socket socket) {
		if (error == boost::asio::error::operation_aborted) return;
		if (!error) on_accept(std::make_shared<Connection>(std::move(socket)));
		Accept();
	});
}

}
