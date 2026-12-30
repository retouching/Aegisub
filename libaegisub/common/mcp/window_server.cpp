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

#include "libaegisub/mcp/window_server.h"

#include "libaegisub/json.h"
#include "libaegisub/mcp/local_socket.h"
#include "libaegisub/mcp/tools.h"
#include "libaegisub/util.h"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/post.hpp>

#include <map>
#include <set>
#include <thread>

namespace agi::mcp {
namespace {
using CancelFlag = std::shared_ptr<std::atomic<bool>>;

/// A bridge and its unfinished calls
struct Client {
	std::shared_ptr<Connection> connection;
	std::map<int64_t, CancelFlag> calls;

	~Client() {
		for (auto& [id, cancelled] : calls) *cancelled = true;
	}

	void Send(int64_t id, const char *name, json::Object value) {
		json::Object message;
		message["id"] = id;
		message[name] = std::move(value);
		connection->Send(json_util::to_line(message));
	}
};
}

struct WindowServer::Impl : std::enable_shared_from_this<WindowServer::Impl> {
	std::string id;
	std::string version;
	std::string title;
	Handler handler;
	ConnectionsHandler on_connections;

	boost::asio::io_context context{1};
	boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work = boost::asio::make_work_guard(context);
	std::unique_ptr<Listener> listener;
	std::set<std::shared_ptr<Client>> clients;
	std::thread thread;

	void Accept(std::shared_ptr<Connection> connection) {
		auto client = std::make_shared<Client>();
		client->connection = connection;
		clients.insert(client);

		connection->SetHandlers(
			[this, weak = std::weak_ptr(client)](std::string_view message) {
				if (auto client = weak.lock()) Receive(client, message);
			},
			[this, weak = std::weak_ptr(client)] { Remove(weak.lock()); });

		json::Object hello;
		hello["wire"] = WireVersion;
		hello["id"] = id;
		hello["version"] = version;
		hello["title"] = title;
		json::Object message;
		message["hello"] = std::move(hello);
		connection->Send(json_util::to_line(message));

		if (on_connections) on_connections(clients.size());
	}

	void Remove(std::shared_ptr<Client> const& client) {
		if (client && clients.erase(client) && on_connections)
			on_connections(clients.size());
	}

	void Receive(std::shared_ptr<Client> const& client, std::string_view line) {
		try {
			auto root = json_util::from_string(line);
			json::Object& message = root;

			if (auto cancel = json_util::find(message, "cancel")) {
				if (auto it = client->calls.find(static_cast<json::Integer const&>(*cancel)); it != client->calls.end()) {
					*it->second = true;
					client->calls.erase(it);
				}
				return;
			}

			Start(client, json_util::get<json::Integer>(message, "id"), json_util::get<json::String>(message, "tool"),
				json_util::get<json::Object>(message, "arguments"));
		}
		catch (json::Exception const&) {
			// Only a broken or hostile bridge sends anything else
			client->connection->Close();
			Remove(client);
		}
	}

	void Start(std::shared_ptr<Client> const& client, int64_t call_id, std::string const& name, json::Object& arguments) {
		auto tool = FindTool(name);
		if (!tool || tool->bridge)
			return client->Send(call_id, "result", TextResult("This Aegisub doesn't have the tool " + name, true));
		if (auto error = CheckArguments(tool->schema, arguments))
			return client->Send(call_id, "result", TextResult(*error, true));

		auto cancelled = std::make_shared<std::atomic<bool>>(false);
		client->calls[call_id] = cancelled;

		// Run a function in the server's thread, if the call isn't over
		auto post = [weak = weak_from_this(), weak_client = std::weak_ptr(client), cancelled](auto function) {
			auto self = weak.lock();
			if (!self) return;
			boost::asio::post(self->context, [=, function = std::move(function)]() mutable {
				if (auto client = weak_client.lock(); client && !*cancelled) function(*client);
			});
		};

		Call call;
		call.tool = tool;
		call.arguments = std::move(arguments);
		call.cancelled = cancelled;
		call.finish = [=](json::Object result) {
			// std::function needs functions which can be copied, unlike JSON values
			post([call_id, result = std::make_shared<json::Object>(std::move(result))](Client& client) {
				client.calls.erase(call_id);
				client.Send(call_id, "result", std::move(*result));
			});
		};
		call.progress = [=](double progress, std::optional<double> total, std::string text) {
			post([=](Client& client) {
				json::Object message;
				message["id"] = call_id;
				message["progress"] = progress;
				if (total) message["total"] = *total;
				message["message"] = text;
				client.connection->Send(json_util::to_line(message));
			});
		};
		handler(std::move(call));
	}
};

WindowServer::WindowServer(fs::path const& directory, std::string id, std::string version, Handler handler, ConnectionsHandler on_connections)
: impl(std::make_shared<Impl>())
{
	impl->id = std::move(id);
	impl->version = std::move(version);
	impl->handler = std::move(handler);
	impl->on_connections = std::move(on_connections);
	impl->listener = std::make_unique<Listener>(impl->context, SocketPath(directory, impl->id),
		[impl = impl.get()](std::shared_ptr<Connection> connection) { impl->Accept(std::move(connection)); });
	impl->thread = std::thread([impl = impl.get()] {
		util::SetThreadName("MCP Server");
		impl->context.run();
	});
}

WindowServer::~WindowServer() {
	boost::asio::post(impl->context, [impl = impl.get()] {
		impl->on_connections = nullptr;
		impl->listener.reset();
		for (auto& client : impl->clients) client->connection->Close();
		impl->clients.clear();
		impl->work.reset();
	});
	impl->thread.join();
}

void WindowServer::SetTitle(std::string title) {
	boost::asio::post(impl->context, [impl = impl.get(), title = std::move(title)]() mutable {
		impl->title = std::move(title);
	});
}

}
