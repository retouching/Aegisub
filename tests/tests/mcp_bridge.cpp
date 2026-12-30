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

#include <main.h>

#include <libaegisub/json.h>
#include <libaegisub/mcp/bridge.h>
#include <libaegisub/mcp/window_server.h>
#include <libaegisub/mcp/local_socket.h>
#include <libaegisub/mcp/tools.h>

#include <boost/asio/executor_work_guard.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

using namespace agi::mcp;

namespace {
/// What Aegisub does with the calls
struct FakeAegisub {
	std::mutex mutex;
	std::vector<WindowServer::Call> calls;
	std::atomic<size_t> connections = 0;
	std::unique_ptr<WindowServer> server;

	FakeAegisub(agi::fs::path const& directory, std::string id, std::string title) {
		server = std::make_unique<WindowServer>(directory, std::move(id), "9.9", [this](WindowServer::Call call) {
			std::lock_guard lock(mutex);
			calls.push_back(std::move(call));
		}, [this](size_t count) { connections = count; });
		server->SetTitle(std::move(title));
	}

	size_t Calls() {
		std::lock_guard lock(mutex);
		return calls.size();
	}
};

class lagi_mcp_bridge : public libagi {
protected:
	agi::fs::path directory{"data/mcp"};
	boost::asio::io_context context{1};
	boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work = boost::asio::make_work_guard(context);
	std::vector<std::string> sent;
	std::function<void ()> launch;
	std::unique_ptr<Bridge> bridge;
	int next_id = 1;

	void SetUp() override {
		std::filesystem::remove_all(directory);
		bridge = std::make_unique<Bridge>(context, directory, "1.0", [this](std::string message) { sent.push_back(std::move(message)); }, [this] { launch(); });
	}

	void TearDown() override {
		bridge.reset();
		context.poll();
		std::filesystem::remove_all(directory);
	}

	/// Run until something happens
	template<typename Condition>
	bool WaitFor(Condition&& condition) {
		auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!condition()) {
			if (std::chrono::steady_clock::now() > deadline) return false;
			context.run_one_for(std::chrono::milliseconds(5));
		}
		return true;
	}

	/// @return The client's request ID
	int Call(std::string const& tool, std::string const& arguments = "{}") {
		int id = next_id++;
		bridge->Receive(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"method":"tools/call","params":{"name":")" + tool +
			R"(","arguments":)" + arguments + R"(,"_meta":{"progressToken":)" + std::to_string(id) + "}}}");
		return id;
	}

	/// Wait for the only message the bridge sends
	std::string Answer() {
		EXPECT_TRUE(WaitFor([&] { return !sent.empty(); }));
		EXPECT_EQ(1u, sent.size());
		auto message = sent.empty() ? "" : sent.front();
		sent.clear();
		return message;
	}

	static bool Contains(std::string const& str, std::string_view part) { return str.find(part) != str.npos; }
};
}

TEST_F(lagi_mcp_bridge, not_running) {
	Call("get_status");
	auto answer = Answer();
	EXPECT_TRUE(Contains(answer, "No running Aegisub")) << answer;
	EXPECT_TRUE(Contains(answer, R"("isError":true)"));

	Call("list_windows");
	EXPECT_TRUE(Contains(Answer(), "No running Aegisub"));
}

TEST_F(lagi_mcp_bridge, connects_to_the_only_window) {
	FakeAegisub aegisub(directory, "10", "a.ass");
	int id = Call("get_status");
	ASSERT_TRUE(WaitFor([&] { return aegisub.Calls() == 1; }));
	EXPECT_EQ("get_status", aegisub.calls[0].tool->name);

	aegisub.calls[0].progress(1, 2, "Half");
	EXPECT_EQ(R"({"jsonrpc":"2.0","method":"notifications/progress","params":{"message":"Half","progress":1.0,"progressToken":)" + std::to_string(id) + R"(,"total":2.0}})", Answer());

	aegisub.calls[0].finish(TextResult("caf\xC3\xA9\n"));
	EXPECT_EQ(R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"result":{"content":[{"text":"café\n","type":"text"}]}})", Answer());

	// The connection is kept
	Call("get_status");
	ASSERT_TRUE(WaitFor([&] { return aegisub.Calls() == 2; }));
	EXPECT_EQ(1u, aegisub.connections);
}

TEST_F(lagi_mcp_bridge, simultaneous_calls_share_a_connection) {
	FakeAegisub aegisub(directory, "10", "");
	int first = Call("get_status"), second = Call("get_status");
	ASSERT_TRUE(WaitFor([&] { return aegisub.Calls() == 2; }));
	aegisub.calls[1].finish(TextResult("second"));
	auto answer = Answer();
	EXPECT_TRUE(Contains(answer, "\"id\":" + std::to_string(second))) << answer;
	aegisub.calls[0].finish(TextResult("first"));
	EXPECT_TRUE(Contains(Answer(), "\"id\":" + std::to_string(first)));
	EXPECT_TRUE(WaitFor([&] { return aegisub.connections == 1; }));
}

TEST_F(lagi_mcp_bridge, large_results) {
	FakeAegisub aegisub(directory, "10", "");
	Call("get_status");
	ASSERT_TRUE(WaitFor([&] { return aegisub.Calls() == 1; }));
	std::string text(5 * 1024 * 1024, 'x');
	aegisub.calls[0].finish(TextResult(text));
	EXPECT_TRUE(Contains(Answer(), text));
}

TEST_F(lagi_mcp_bridge, several_windows) {
	FakeAegisub first(directory, "10", "a.ass"), second(directory, "20", "b.ass");
	Call("get_status");
	EXPECT_TRUE(Contains(Answer(), "Several Aegisub windows"));

	Call("select_window", R"({"id":"30"})");
	EXPECT_TRUE(Contains(Answer(), R"("isError":true)"));

	Call("select_window", R"({"id":"20"})");
	EXPECT_TRUE(Contains(Answer(), "Connected to window 20: b.ass"));

	Call("list_windows");
	auto answer = agi::json_util::from_string(Answer());
	json::Object& message = answer;
	json::Object& result = message["result"];
	json::Array& content = result["content"];
	json::Object& block = content[0];
	EXPECT_EQ(R"([{"compatible":true,"id":"10","selected":false,"title":"a.ass","version":"9.9"},{"compatible":true,"id":"20","selected":true,"title":"b.ass","version":"9.9"}])",
		static_cast<json::String&>(block["text"]));

	Call("get_status");
	ASSERT_TRUE(WaitFor([&] { return second.Calls() == 1; }));
	EXPECT_EQ(0u, first.Calls());
	// Looking for windows leaves no connections behind
	EXPECT_TRUE(WaitFor([&] { return first.connections == 0 && second.connections == 1; }));
}

TEST_F(lagi_mcp_bridge, launch) {
	FakeAegisub old(directory, "10", "");
	std::unique_ptr<FakeAegisub> aegisub;
	launch = [&] { aegisub = std::make_unique<FakeAegisub>(directory, "11", ""); };
	Call("launch_aegisub");
	EXPECT_TRUE(Contains(Answer(), "Connected to window 11"));
	Call("get_status");
	EXPECT_TRUE(WaitFor([&] { return aegisub->Calls() == 1; }));

	launch = [] { throw agi::EnvironmentError("Not found"); };
	Call("launch_aegisub");
	EXPECT_TRUE(Contains(Answer(), "Could not start Aegisub: Not found"));
}

TEST_F(lagi_mcp_bridge, cancel) {
	FakeAegisub aegisub(directory, "10", "");
	int id = Call("get_status");
	ASSERT_TRUE(WaitFor([&] { return aegisub.Calls() == 1; }));
	EXPECT_FALSE(*aegisub.calls[0].cancelled);
	bridge->Receive(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":)" + std::to_string(id) + "}}");
	EXPECT_TRUE(WaitFor([&] { return aegisub.calls[0].cancelled->load(); }));
	aegisub.calls[0].finish(TextResult("too late"));

	// Cancelled before it reaches Aegisub
	id = Call("list_windows");
	bridge->Receive(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":)" + std::to_string(id) + "}}");
	bridge->Receive(R"({"jsonrpc":"2.0","id":"last","method":"ping"})");
	EXPECT_TRUE(Contains(Answer(), "\"last\""));
	context.run_for(std::chrono::milliseconds(50));
	EXPECT_TRUE(sent.empty());
}

TEST_F(lagi_mcp_bridge, window_closed_during_a_call) {
	auto aegisub = std::make_unique<FakeAegisub>(directory, "10", "");
	Call("get_status");
	ASSERT_TRUE(WaitFor([&] { return aegisub->Calls() == 1; }));
	auto call = std::move(aegisub->calls[0]);
	aegisub.reset();
	EXPECT_TRUE(call.cancelled->load());
	call.finish(TextResult("Nobody is listening")); // Must not crash
	auto answer = Answer();
	EXPECT_TRUE(Contains(answer, "Aegisub was closed")) << answer;
	EXPECT_TRUE(ListSockets(directory).empty());

	Call("get_status");
	EXPECT_TRUE(Contains(Answer(), "No running Aegisub"));

	FakeAegisub other(directory, "11", "");
	Call("get_status");
	EXPECT_TRUE(WaitFor([&] { return other.Calls() == 1; }));
}

TEST_F(lagi_mcp_bridge, bridge_closed_during_a_call) {
	FakeAegisub aegisub(directory, "10", "");
	Call("get_status");
	ASSERT_TRUE(WaitFor([&] { return aegisub.Calls() == 1; }));
	bridge.reset();
	EXPECT_TRUE(WaitFor([&] { return aegisub.connections == 0; }));
	EXPECT_TRUE(aegisub.calls[0].cancelled->load());
	aegisub.calls[0].finish(TextResult("Nobody is listening"));
}

TEST_F(lagi_mcp_bridge, crashed_and_foreign_windows) {
	boost::asio::io_context other;
	// Closes connections without introducing itself
	Listener stuck(other, SocketPath(directory, "5"), [](std::shared_ptr<Connection>) { });
	// Speaks another version of the protocol
	std::shared_ptr<Connection> connection;
	Listener newer(other, SocketPath(directory, "6"), [&](std::shared_ptr<Connection> accepted) {
		connection = std::move(accepted);
		connection->SetHandlers([](std::string_view) { }, [] { });
		connection->Send(R"({"hello":{"wire":999,"id":"6","version":"99","title":"new"}})");
	});
	// Not a socket at all
	std::ofstream(SocketPath(directory, "7")) << "file";
	std::jthread thread([&](std::stop_token stop) { while (!stop.stop_requested()) other.run_for(std::chrono::milliseconds(20)); });

	EXPECT_EQ((std::vector<std::string>{"5", "6", "7"}), ListSockets(directory));
	Call("get_status");
	auto answer = Answer();
	EXPECT_TRUE(Contains(answer, "different versions")) << answer;
	Call("select_window", R"({"id":"6"})");
	EXPECT_TRUE(Contains(Answer(), "different versions"));
}

TEST_F(lagi_mcp_bridge, server_rejects_garbage) {
	FakeAegisub aegisub(directory, "10", "");
	for (auto garbage : {"{nope", "[]", "{}", R"({"id":"x","tool":"get_status","arguments":{}})", R"({"id":1,"tool":"get_status"})"}) {
		Connection::Socket socket(context);
		socket.connect(boost::asio::local::stream_protocol::endpoint(SocketPath(directory, "10").string()));
		auto connection = std::make_shared<Connection>(std::move(socket));
		bool closed = false;
		connection->SetHandlers([](std::string_view) { }, [&] { closed = true; });
		connection->Send(garbage);
		EXPECT_TRUE(WaitFor([&] { return closed; })) << garbage;
	}
	EXPECT_EQ(0u, aegisub.Calls());
}

TEST_F(lagi_mcp_bridge, window_sends_garbage) {
	std::shared_ptr<Connection> connection;
	Listener broken(context, SocketPath(directory, "5"), [&](std::shared_ptr<Connection> accepted) {
		connection = std::move(accepted);
		connection->SetHandlers([&](std::string_view) { connection->Send(R"({"id":1})"); }, [] { });
		connection->Send(R"({"hello":{"wire":1}})");
	});
	Call("get_status");
	auto answer = Answer();
	EXPECT_TRUE(Contains(answer, "Aegisub was closed")) << answer;
}

TEST_F(lagi_mcp_bridge, server_checks_tools_and_arguments) {
	FakeAegisub aegisub(directory, "10", "");
	Connection::Socket socket(context);
	socket.connect(boost::asio::local::stream_protocol::endpoint(SocketPath(directory, "10").string()));
	auto connection = std::make_shared<Connection>(std::move(socket));
	std::vector<std::string> received;
	connection->SetHandlers([&](std::string_view message) { received.emplace_back(message); }, [] { });
	connection->Send(R"({"id":1,"tool":"nope","arguments":{}})");
	connection->Send(R"({"id":2,"tool":"select_window","arguments":{"id":"1"}})");
	connection->Send(R"({"id":3,"tool":"get_status","arguments":{"x":1}})");
	ASSERT_TRUE(WaitFor([&] { return received.size() == 4; }));
	EXPECT_TRUE(Contains(received[0], R"("hello":{"id":"10")"));
	EXPECT_TRUE(Contains(received[1], "doesn't have the tool nope"));
	EXPECT_TRUE(Contains(received[2], "doesn't have the tool select_window"));
	EXPECT_TRUE(Contains(received[3], "Unknown argument: x"));
	EXPECT_EQ(0u, aegisub.Calls());
	connection->Close();
}

#ifndef _WIN32
TEST_F(lagi_mcp_bridge, socket_is_private) {
	std::filesystem::create_directories(directory);
	std::filesystem::permissions(directory, std::filesystem::perms::all);
	FakeAegisub aegisub(directory, "10", "");
	using std::filesystem::perms;
	EXPECT_EQ(perms::owner_all, std::filesystem::status(directory).permissions());
	EXPECT_EQ(perms::owner_read | perms::owner_write, std::filesystem::status(SocketPath(directory, "10")).permissions());
}
#endif

TEST_F(lagi_mcp_bridge, stale_sockets_are_removed) {
	std::filesystem::create_directories(directory);
	for (auto id : {"1", "2-3"}) {
		// Closed without removing its file
		boost::asio::local::stream_protocol::acceptor acceptor(context);
		acceptor.open();
		acceptor.bind(boost::asio::local::stream_protocol::endpoint(SocketPath(directory, id).string()));
	}
	FakeAegisub other(directory, "4", "");
	FakeAegisub aegisub(directory, "10", "");
	EXPECT_EQ((std::vector<std::string>{"4", "10"}), ListSockets(directory));
}

TEST_F(lagi_mcp_bridge, sockets_of_a_starting_aegisub_are_kept) {
	std::filesystem::create_directories(directory);
	boost::asio::local::stream_protocol::acceptor acceptor(context);
	acceptor.open();
	acceptor.bind(boost::asio::local::stream_protocol::endpoint(SocketPath(directory, "1").string()));
	std::thread starting([&] {
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
		acceptor.listen();
	});
	FakeAegisub aegisub(directory, "10", "");
	EXPECT_EQ((std::vector<std::string>{"1", "10"}), ListSockets(directory));
	starting.join();
}

TEST_F(lagi_mcp_bridge, path_too_long_for_a_socket) {
	EXPECT_THROW(WindowServer(directory/std::string(120, 'a'), "1", "", nullptr), agi::EnvironmentError);
}
