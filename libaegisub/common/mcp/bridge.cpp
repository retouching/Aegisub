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

#include "libaegisub/mcp/bridge.h"

#include "libaegisub/format.h"
#include "libaegisub/json.h"
#include "libaegisub/mcp/local_socket.h"
#include "libaegisub/mcp/tools.h"

#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>

#include <algorithm>
#include <optional>

namespace agi::mcp {
namespace {
/// How long an Aegisub has to introduce itself. The thread which does so is
/// never busy, so this only gets rid of processes which are stuck.
constexpr std::chrono::seconds HelloTimeout(3);

constexpr const char *not_running =
	"No running Aegisub accepts connections. Ask the user to start Aegisub Sakiko Edition, and to enable the MCP "
	"server in its preferences if they haven't yet.";

constexpr const char *incompatible =
	"The running Aegisub and this MCP server come from different versions of Aegisub Sakiko Edition. Ask the user to "
	"update them, then to restart both Aegisub and this conversation's connection.";
}

Bridge::Bridge(boost::asio::io_context& context, fs::path directory, std::string version, std::function<void (std::string)> send)
: context(context)
, directory(std::move(directory))
, session(std::move(version), {
	std::move(send),
	[this](ToolCall call) { Call(std::move(call)); },
	[this](int64_t call) { Cancel(call); }})
{
}

Bridge::~Bridge() {
	if (current.connection) current.connection->Close();
}

void Bridge::Call(ToolCall call) {
	if (call.tool->name == "list_instances")
		return ListInstances(call.id);
	if (call.tool->name == "select_instance")
		return SelectInstance(call.id, static_cast<int>(static_cast<json::Integer const&>(call.arguments["pid"])));

	if (current.connection)
		return Forward(call);

	FindInstances([this, call = std::make_shared<ToolCall>(std::move(call))](std::vector<Instance> instances) {
		if (!session.IsPending(call->id)) return; // Cancelled in the meantime
		auto fail = [&](std::string message) { session.Finish(call->id, TextResult(std::move(message), true)); };

		// Another call may have connected in the meantime
		if (!current.connection) {
			if (instances.empty())
				return fail(not_running);
			if (instances.size() > 1)
				return fail("Several Aegisub windows are running. Choose one with list_instances and select_instance.");
			if (!instances.front().compatible)
				return fail(incompatible);
			if (lost && !call->tool->read_only)
				return fail("The Aegisub in use was closed, and another one is running. Nothing was changed. "
					"Check what is open in it with get_status before going on.");
			Use(std::move(instances.front()));
		}
		Forward(*call);
	});
}

void Bridge::Cancel(int64_t call) {
	if (!std::erase(forwarded, call)) return;
	json::Object message;
	message["cancel"] = call;
	current.connection->Send(json_util::to_line(message));
}

void Bridge::ListInstances(int64_t call) {
	FindInstances([=, this](std::vector<Instance> instances) {
		if (instances.empty())
			return session.Finish(call, TextResult(not_running));

		json::Array list;
		for (auto const& instance : instances) {
			json::Object entry;
			entry["pid"] = instance.pid;
			entry["title"] = instance.title;
			entry["version"] = instance.version;
			entry["compatible"] = instance.compatible;
			entry["selected"] = current.connection && current.pid == instance.pid;
			list.push_back(std::move(entry));
		}
		session.Finish(call, TextResult(json_util::to_line(list)));
	});
}

void Bridge::SelectInstance(int64_t call, int pid) {
	FindInstances([=, this](std::vector<Instance> instances) {
		auto it = std::ranges::find(instances, pid, &Instance::pid);
		if (it == instances.end())
			return session.Finish(call, TextResult(agi::format("No Aegisub with process ID %d accepts connections.", pid), true));
		if (!it->compatible)
			return session.Finish(call, TextResult(incompatible, true));

		auto title = it->title;
		if (!current.connection || current.pid != pid)
			Use(std::move(*it));
		session.Finish(call, TextResult(agi::format("Connected to Aegisub %d: %s", pid, title)));
	});
}

void Bridge::FindInstances(std::function<void (std::vector<Instance>)> callback) {
	/// State shared by the attempts to connect
	struct Search {
		std::vector<Instance> found;
		size_t remaining;
		std::function<void (std::vector<Instance>)> callback;

		void Done(std::optional<Instance> instance) {
			if (instance) found.push_back(std::move(*instance));
			if (--remaining) return;

			std::ranges::sort(found, {}, &Instance::pid);
			callback(std::move(found));
		}
	};

	/// An attempt to connect to one Aegisub
	struct Attempt : std::enable_shared_from_this<Attempt> {
		std::shared_ptr<Search> search;
		std::shared_ptr<Connection> connection;
		Connection::Socket socket;
		boost::asio::steady_timer timer;
		int pid;
		bool done = false;

		Attempt(boost::asio::io_context& context, std::shared_ptr<Search> search, int pid)
		: search(std::move(search)), socket(context), timer(context), pid(pid) { }

		void Start(fs::path const& path) {
			timer.expires_after(HelloTimeout);
			timer.async_wait([self = shared_from_this()](boost::system::error_code error) {
				if (!error) self->Finish({});
			});
			socket.async_connect(boost::asio::local::stream_protocol::endpoint(path.string()), [self = shared_from_this()](boost::system::error_code error) {
				if (self->done) return;
				if (error) return self->Finish({});
				self->connection = std::make_shared<Connection>(std::move(self->socket));
				self->connection->SetHandlers(
					[self](std::string_view message) { self->Hello(message); },
					[self] { self->Finish({}); });
			});
		}

		void Hello(std::string_view line) {
			try {
				auto root = json_util::from_string(line);
				json::Object& message = root;
				auto& hello = json_util::get<json::Object>(message, "hello");
				Instance instance{connection, pid, "", "", false};
				instance.compatible = json_util::get<json::Integer>(hello, "wire") == WireVersion;
				if (auto version = json_util::find_string(hello, "version")) instance.version = *version;
				if (auto title = json_util::find_string(hello, "title")) instance.title = *title;
				Finish(std::move(instance));
			}
			catch (json::Exception const&) {
				Finish({});
			}
		}

		void Finish(std::optional<Instance> instance) {
			if (done) return;
			done = true;
			timer.cancel();

			auto self = shared_from_this();
			if (instance)
				// The connection is now in the instance, until someone uses it
				connection->SetHandlers([](std::string_view) { }, [] { });
			else {
				boost::system::error_code ignored;
				socket.close(ignored);
				if (connection) connection->Close();
			}
			connection.reset();
			search->Done(std::move(instance));
		}
	};

	auto pids = ListSockets(directory);
	if (pids.empty()) {
		// Never call back before returning, like when there is something to wait for
		boost::asio::post(context, [callback = std::move(callback)] { callback({}); });
		return;
	}

	auto search = std::make_shared<Search>();
	search->remaining = pids.size();
	search->callback = [this, callback = std::move(callback)](std::vector<Instance> found) {
		callback(found);
		// An unused connection stays open until it is closed, as it waits for messages
		for (auto& instance : found) {
			if (instance.connection != current.connection) instance.connection->Close();
		}
	};
	for (int pid : pids)
		std::make_shared<Attempt>(context, search, pid)->Start(SocketPath(directory, pid));
}

void Bridge::Use(Instance instance) {
	if (current.connection) {
		current.connection->Close();
		InstanceClosed();
	}

	current = std::move(instance);
	lost = false;
	current.connection->SetHandlers(
		[this](std::string_view message) { ReceiveFromInstance(message); },
		[this] { InstanceClosed(); });
}

void Bridge::Forward(ToolCall const& call) {
	forwarded.push_back(call.id);
	current.connection->Send(agi::format(R"({"id":%d,"tool":%s,"arguments":%s})",
		call.id, json_util::to_line(call.tool->name), json_util::to_line(call.arguments)));
}

void Bridge::ReceiveFromInstance(std::string_view line) {
	try {
		auto root = json_util::from_string(line);
		json::Object& message = root;
		int64_t call = json_util::get<json::Integer>(message, "id");

		if (auto progress = json_util::find(message, "progress")) {
			std::optional<double> total;
			if (auto value = json_util::find(message, "total")) total = static_cast<json::Double const&>(*value);
			auto text = json_util::find_string(message, "message");
			session.Progress(call, static_cast<json::Double const&>(*progress), total, text ? *text : "");
			return;
		}

		auto& result = json_util::get<json::Object>(message, "result");
		std::erase(forwarded, call);
		session.Finish(call, result);
	}
	catch (json::Exception const&) {
		current.connection->Close();
		InstanceClosed();
	}
}

void Bridge::InstanceClosed() {
	current = {};
	lost = true;
	// A new call may come in while the results are sent
	for (auto call : std::exchange(forwarded, {}))
		session.Finish(call, TextResult("Aegisub was closed before it finished. The change may or may not have been made.", true));
}

}
