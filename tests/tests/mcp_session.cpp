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
#include <libaegisub/mcp/session.h>
#include <libaegisub/mcp/tools.h>

using namespace agi::mcp;

namespace {
class lagi_mcp_session : public libagi {
protected:
	std::vector<std::string> sent;
	std::vector<ToolCall> calls;
	std::vector<int64_t> cancelled;
	Session session{"1.2.3", {
		[this](std::string message) { sent.push_back(std::move(message)); },
		[this](ToolCall call) { calls.push_back(std::move(call)); },
		[this](int64_t call) { cancelled.push_back(call); }}};

	/// Send a message which must get exactly one answer
	std::string Ask(std::string_view message) {
		sent.clear();
		session.Receive(message);
		EXPECT_EQ(1u, sent.size()) << message;
		return sent.empty() ? "" : sent.back();
	}

	static bool Contains(std::string const& str, std::string_view part) { return str.find(part) != str.npos; }
};
}

TEST_F(lagi_mcp_session, initialize) {
	auto root = agi::json_util::from_string(Ask(R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"test","version":"1"}}})"));
	json::Object& message = root;
	EXPECT_EQ("2.0", static_cast<json::String&>(message["jsonrpc"]));
	EXPECT_EQ(0, static_cast<json::Integer&>(message["id"]));
	json::Object& result = message["result"];
	EXPECT_EQ("2025-06-18", static_cast<json::String&>(result["protocolVersion"]));
	EXPECT_EQ(R"({"tools":{}})", agi::json_util::to_line(result["capabilities"]));
	json::Object& info = result["serverInfo"];
	EXPECT_EQ("1.2.3", static_cast<json::String&>(info["version"]));

	session.Receive(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
	EXPECT_EQ(1u, sent.size());
}

TEST_F(lagi_mcp_session, unsupported_version_gets_the_latest) {
	EXPECT_TRUE(Contains(Ask(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"1999-01-01"}})"),
		R"("protocolVersion":"2025-11-25")"));
	EXPECT_TRUE(Contains(Ask(R"({"jsonrpc":"2.0","id":1,"method":"initialize"})"), "-32602"));
}

TEST_F(lagi_mcp_session, ping_and_ids) {
	EXPECT_EQ(R"({"jsonrpc":"2.0","id":7,"result":{}})", Ask(R"({"jsonrpc":"2.0","id":7,"method":"ping"})"));
	EXPECT_EQ(R"({"jsonrpc":"2.0","id":"a\"b","result":{}})", Ask(R"({"jsonrpc":"2.0","id":"a\"b","method":"ping"})"));
}

TEST_F(lagi_mcp_session, list_tools) {
	EXPECT_TRUE(Contains(Ask(R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})"), R"("name":"get_status")"));
}

TEST_F(lagi_mcp_session, protocol_errors) {
	EXPECT_TRUE(Contains(Ask("{nope"), R"("id":null,"error":{"code":-32700)"));
	EXPECT_TRUE(Contains(Ask("[]"), "-32600"));
	EXPECT_TRUE(Contains(Ask("1"), "-32600"));
	EXPECT_TRUE(Contains(Ask(std::string(100000, '[')), "-32700"));
	EXPECT_TRUE(Contains(Ask(R"({"jsonrpc":"2.0","id":null,"method":"ping"})"), "-32600"));
	EXPECT_TRUE(Contains(Ask(R"({"jsonrpc":"2.0","id":1})"), R"("id":1,"error":{"code":-32600)"));
	EXPECT_TRUE(Contains(Ask(R"({"jsonrpc":"2.0","id":1,"method":"no/such"})"), "-32601"));
	EXPECT_TRUE(Contains(Ask(R"({"jsonrpc":"2.0","id":1,"method":"ping","params":[]})"), "-32602"));
	EXPECT_TRUE(Contains(Ask(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{}})"), "-32602"));
	EXPECT_TRUE(Contains(Ask(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"nope"}})"), "-32602"));
	EXPECT_TRUE(Contains(Ask(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"get_status","arguments":[]}})"), "-32602"));
	EXPECT_TRUE(calls.empty());
}

TEST_F(lagi_mcp_session, nothing_answers_notifications_and_responses) {
	session.Receive(R"({"jsonrpc":"2.0","method":"no/such"})");
	session.Receive(R"({"jsonrpc":"2.0","method":"notifications/cancelled"})");
	session.Receive(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":99}})");
	session.Receive(R"({"jsonrpc":"2.0","id":1,"result":{}})");
	EXPECT_TRUE(sent.empty());
}

TEST_F(lagi_mcp_session, call_and_finish) {
	session.Receive(R"({"jsonrpc":"2.0","id":"x","method":"tools/call","params":{"name":"select_instance","arguments":{"pid":5}}})");
	ASSERT_EQ(1u, calls.size());
	EXPECT_TRUE(sent.empty());
	EXPECT_EQ("select_instance", calls[0].tool->name);
	EXPECT_EQ(R"({"pid":5})", agi::json_util::to_line(calls[0].arguments));
	EXPECT_TRUE(session.IsPending(calls[0].id));

	session.Finish(calls[0].id, TextResult("done"));
	session.Finish(calls[0].id, TextResult("twice"));
	ASSERT_EQ(1u, sent.size());
	EXPECT_EQ(R"({"jsonrpc":"2.0","id":"x","result":{"content":[{"text":"done","type":"text"}]}})", sent[0]);
	EXPECT_FALSE(session.IsPending(calls[0].id));
}

TEST_F(lagi_mcp_session, the_model_sees_invalid_arguments) {
	auto answer = Ask(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"select_instance","arguments":{}}})");
	EXPECT_TRUE(Contains(answer, R"("isError":true)"));
	EXPECT_TRUE(Contains(answer, "Missing argument: pid"));
	EXPECT_TRUE(calls.empty());
}

TEST_F(lagi_mcp_session, cancelled_calls_get_no_answer) {
	session.Receive(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"get_status"}})");
	ASSERT_EQ(1u, calls.size());
	session.Receive(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":3,"reason":"changed my mind"}})");
	EXPECT_EQ(std::vector{calls[0].id}, cancelled);
	session.Finish(calls[0].id, TextResult("too late"));
	EXPECT_TRUE(sent.empty());
}

TEST_F(lagi_mcp_session, progress) {
	session.Receive(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"get_status","_meta":{"progressToken":"tok"}}})");
	session.Receive(R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"get_status"}})");
	ASSERT_EQ(2u, calls.size());
	session.Progress(calls[0].id, 1, 4, "Working");
	session.Progress(calls[1].id, 1, 4, "Working");
	ASSERT_EQ(1u, sent.size());
	EXPECT_EQ(R"({"jsonrpc":"2.0","method":"notifications/progress","params":{"message":"Working","progress":1.0,"progressToken":"tok","total":4.0}})", sent[0]);
}
