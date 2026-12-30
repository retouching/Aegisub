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

// windows.h, included by Boost, renames agi::Exception::GetMessage
#undef GetMessage

namespace agi::mcp {
namespace {
/// How long an Aegisub has to introduce itself. The thread which does so is
/// never busy, so this only gets rid of processes which are stuck.
constexpr std::chrono::seconds HelloTimeout(3);

/// How long Aegisub may take to start. The first time it has to go through all
/// fonts, but clients give up on a call after a minute or so.
constexpr std::chrono::seconds LaunchTimeout(40);

constexpr const char *not_running =
	"No running Aegisub accepts connections. If the user has Aegisub Sakiko Edition open, ask them to enable the MCP "
	"server in its preferences. Otherwise start it with launch_aegisub.";

constexpr const char *incompatible =
	"The running Aegisub and this MCP server come from different versions of Aegisub Sakiko Edition. Ask the user to "
	"update them, then to restart both Aegisub and this conversation's connection.";
}

Bridge::Bridge(boost::asio::io_context& context, fs::path directory, std::string version, std::function<void (std::string)> send, std::function<void ()> launch)
: context(context)
, directory(std::move(directory))
, session(std::move(version), {
	std::move(send),
	[this](ToolCall call) { Call(std::move(call)); },
	[this](int64_t call) { Cancel(call); }})
, launch(std::move(launch))
{
}

Bridge::~Bridge() {
	if (current.connection) current.connection->Close();
}

void Bridge::Call(ToolCall call) {
	if (call.tool->name == "list_windows")
		return ListWindows(call.id);
	if (call.tool->name == "select_window")
		return SelectWindow(call.id, json_util::get<json::String>(call.arguments, "id"));
	if (call.tool->name == "launch_aegisub")
		return Launch(call.id);

	if (current.connection)
		return Forward(call);

	FindWindows([this, call = std::make_shared<ToolCall>(std::move(call))](std::vector<Window> windows) {
		if (!session.IsPending(call->id)) return; // Cancelled in the meantime
		auto fail = [&](std::string message) { session.Finish(call->id, TextResult(std::move(message), true)); };

		// Another call may have connected in the meantime
		if (!current.connection) {
			if (windows.empty())
				return fail(not_running);
			if (windows.size() > 1)
				return fail("Several Aegisub windows are open. Choose one with list_windows and select_window.");
			if (!windows.front().compatible)
				return fail(incompatible);
			if (lost && !call->tool->read_only)
				return fail("The Aegisub window in use was closed, and another one is open. Nothing was changed. "
					"Check what is open in it with get_status before going on.");
			Use(std::move(windows.front()));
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

void Bridge::ListWindows(int64_t call) {
	FindWindows([=, this](std::vector<Window> windows) {
		if (windows.empty())
			return session.Finish(call, TextResult(not_running));

		json::Array list;
		for (auto const& window : windows) {
			json::Object entry;
			entry["id"] = window.id;
			entry["title"] = window.title;
			entry["version"] = window.version;
			entry["compatible"] = window.compatible;
			entry["selected"] = current.connection && current.id == window.id;
			list.push_back(std::move(entry));
		}
		session.Finish(call, TextResult(json_util::to_line(list)));
	});
}

void Bridge::SelectWindow(int64_t call, std::string const& id) {
	FindWindows([=, this](std::vector<Window> windows) {
		auto it = std::ranges::find(windows, id, &Window::id);
		if (it == windows.end())
			return session.Finish(call, TextResult(agi::format("No Aegisub window with ID %s accepts connections.", id), true));
		if (!it->compatible)
			return session.Finish(call, TextResult(incompatible, true));

		auto title = it->title;
		if (!current.connection || current.id != id)
			Use(std::move(*it));
		session.Finish(call, TextResult(agi::format("Connected to window %s: %s", id, title)));
	});
}

void Bridge::Launch(int64_t call) {
	auto old = ListSockets(directory);
	try {
		launch();
	}
	catch (agi::Exception const& e) {
		return session.Finish(call, TextResult("Could not start Aegisub: " + e.GetMessage(), true));
	}
	WaitForWindow(call, std::move(old), std::chrono::steady_clock::now() + LaunchTimeout);
}

void Bridge::WaitForWindow(int64_t call, std::vector<std::string> old, std::chrono::steady_clock::time_point deadline) {
	FindWindows([=, this](std::vector<Window> windows) {
		if (!session.IsPending(call)) return;

		auto it = std::ranges::find_if(windows, [&](auto const& window) {
			return window.compatible && std::ranges::find(old, window.id) == old.end();
		});
		if (it != windows.end()) {
			auto id = it->id;
			Use(std::move(*it));
			return session.Finish(call, TextResult("Aegisub was started. Connected to window " + id + "."));
		}

		if (std::chrono::steady_clock::now() >= deadline)
			return session.Finish(call, TextResult("Aegisub was started, but it doesn't accept connections. Ask the user "
				"to enable the MCP server in its preferences, or to close the dialog it shows if there is one.", true));

		auto timer = std::make_shared<boost::asio::steady_timer>(context, std::chrono::milliseconds(200));
		timer->async_wait([=, this](boost::system::error_code) { WaitForWindow(call, old, deadline); timer->cancel(); });
	});
}

void Bridge::FindWindows(std::function<void (std::vector<Window>)> callback) {
	/// State shared by the attempts to connect
	struct Search {
		std::vector<Window> found;
		size_t remaining;
		std::function<void (std::vector<Window>)> callback;

		void Done(std::optional<Window> window) {
			if (window) found.push_back(std::move(*window));
			if (--remaining) return;

			std::ranges::sort(found, {}, &Window::id);
			callback(std::move(found));
		}
	};

	/// An attempt to connect to one window
	struct Attempt : std::enable_shared_from_this<Attempt> {
		std::shared_ptr<Search> search;
		std::shared_ptr<Connection> connection;
		Connection::Socket socket;
		boost::asio::steady_timer timer;
		std::string id;
		bool done = false;

		Attempt(boost::asio::io_context& context, std::shared_ptr<Search> search, std::string id)
		: search(std::move(search)), socket(context), timer(context), id(std::move(id)) { }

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
				Window window{connection, id, "", "", false};
				window.compatible = json_util::get<json::Integer>(hello, "wire") == WireVersion;
				if (auto version = json_util::find_string(hello, "version")) window.version = *version;
				if (auto title = json_util::find_string(hello, "title")) window.title = *title;
				Finish(std::move(window));
			}
			catch (json::Exception const&) {
				Finish({});
			}
		}

		void Finish(std::optional<Window> window) {
			if (done) return;
			done = true;
			timer.cancel();

			auto self = shared_from_this();
			if (window)
				// The connection is now in the window, until someone uses it
				connection->SetHandlers([](std::string_view) { }, [] { });
			else {
				boost::system::error_code ignored;
				socket.close(ignored);
				if (connection) connection->Close();
			}
			connection.reset();
			search->Done(std::move(window));
		}
	};

	auto ids = ListSockets(directory);
	if (ids.empty()) {
		// Never call back before returning, like when there is something to wait for
		boost::asio::post(context, [callback = std::move(callback)] { callback({}); });
		return;
	}

	auto search = std::make_shared<Search>();
	search->remaining = ids.size();
	search->callback = [this, callback = std::move(callback)](std::vector<Window> found) {
		callback(found);
		// An unused connection stays open until it is closed, as it waits for messages
		for (auto& window : found) {
			if (window.connection != current.connection) window.connection->Close();
		}
	};
	for (auto const& id : ids)
		std::make_shared<Attempt>(context, search, id)->Start(SocketPath(directory, id));
}

void Bridge::Use(Window window) {
	if (current.connection) {
		current.connection->Close();
		WindowClosed();
	}

	current = std::move(window);
	lost = false;
	current.connection->SetHandlers(
		[this](std::string_view message) { ReceiveFromWindow(message); },
		[this] { WindowClosed(); });
}

void Bridge::Forward(ToolCall const& call) {
	forwarded.push_back(call.id);
	current.connection->Send(agi::format(R"({"id":%d,"tool":%s,"arguments":%s})",
		call.id, json_util::to_line(call.tool->name), json_util::to_line(call.arguments)));
}

void Bridge::ReceiveFromWindow(std::string_view line) {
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
		WindowClosed();
	}
}

void Bridge::WindowClosed() {
	current = {};
	lost = true;
	// A new call may come in while the results are sent
	for (auto call : std::exchange(forwarded, {}))
		session.Finish(call, TextResult("Aegisub was closed before it finished. The change may or may not have been made.", true));
}

}
