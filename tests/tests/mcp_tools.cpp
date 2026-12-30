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
#include <libaegisub/mcp/tools.h>

#include <map>
#include <set>

using namespace agi::mcp;
using agi::json_util::from_string;
using agi::json_util::to_line;

class lagi_mcp_tools : public libagi { };

namespace {
std::string check(const char *properties, const char *arguments, const char *extra = "") {
	auto schema = from_string(std::string(R"({"type":"object","properties":)") + properties + extra + "}");
	return CheckArguments(schema, from_string(arguments)).value_or("");
}
}

TEST(lagi_mcp_tools, tools_are_well_formed) {
	std::set<std::string> names;
	for (auto const& tool : Tools()) {
		EXPECT_TRUE(names.insert(tool.name).second) << tool.name;
		EXPECT_EQ(&tool, FindTool(tool.name));
		EXPECT_FALSE(tool.description.empty()) << tool.name;
		EXPECT_EQ(std::string::npos, tool.name.find_first_not_of("abcdefghijklmnopqrstuvwxyz_")) << tool.name;

		json::Object const& properties = *agi::json_util::find(tool.schema, "properties");
		for (auto const& [name, property] : properties) {
			EXPECT_NE(nullptr, agi::json_util::find_string(property, "type")) << tool.name << '.' << name;
			EXPECT_NE(nullptr, agi::json_util::find_string(property, "description")) << tool.name << '.' << name;
		}
		if (auto required = agi::json_util::find(tool.schema, "required")) {
			for (auto const& name : static_cast<json::Array const&>(*required))
				EXPECT_TRUE(properties.contains(static_cast<json::String const&>(name))) << tool.name;
		}
	}
	EXPECT_EQ(nullptr, FindTool("no_such_tool"));
}

TEST(lagi_mcp_tools, list_has_all_tools) {
	auto result = ListTools();
	json::Array& tools = result["tools"];
	ASSERT_EQ(Tools().size(), tools.size());
	json::Object& first = tools[0];
	EXPECT_EQ(Tools()[0].name, static_cast<json::String&>(first["name"]));
	EXPECT_EQ(to_line(Tools()[0].schema), to_line(first["inputSchema"]));
}

TEST(lagi_mcp_tools, annotations_tell_what_tools_do) {
	auto result = ListTools();
	std::map<std::string, std::string> annotations;
	for (json::Object const& tool : static_cast<json::Array const&>(result["tools"]))
		annotations[*agi::json_util::find_string(tool, "name")] = to_line(*agi::json_util::find(tool, "annotations"));

	EXPECT_EQ(R"({"openWorldHint":false,"readOnlyHint":true})", annotations["list_lines"]);
	EXPECT_EQ(R"({"destructiveHint":false,"openWorldHint":false,"readOnlyHint":false})", annotations["update_lines"]);
	EXPECT_EQ(R"({"destructiveHint":true,"openWorldHint":false,"readOnlyHint":false})", annotations["save_subtitles"]);
}

TEST(lagi_mcp_tools, valid_arguments) {
	EXPECT_EQ("", check(R"({"a":{"type":"integer"},"b":{"type":"string"}})", R"({"a":1})"));
	EXPECT_EQ("", check(R"({"a":{"type":"integer"}})", R"({"a":1.0})"));
	EXPECT_EQ("", check(R"({"a":{"type":"number"}})", R"({"a":1})"));
	EXPECT_EQ("", check(R"({"a":{"type":"number"}})", R"({"a":1.5})"));
	EXPECT_EQ("", check(R"({"a":{"type":"boolean"}})", R"({"a":false})"));
	EXPECT_EQ("", check(R"({"a":{"type":"string","enum":["x","y"]}})", R"({"a":"y"})"));
	EXPECT_EQ("", check(R"({"a":{"type":"number","minimum":0,"maximum":1}})", R"({"a":1})"));
}

TEST(lagi_mcp_tools, invalid_arguments) {
	EXPECT_EQ("Missing argument: a", check(R"({"a":{"type":"integer"}})", "{}", R"(,"required":["a"])"));
	EXPECT_EQ("Unknown argument: b", check(R"({"a":{"type":"integer"}})", R"({"b":1})"));
	EXPECT_EQ("a must be of type integer, not string", check(R"({"a":{"type":"integer"}})", R"({"a":"1"})"));
	EXPECT_EQ("a must be of type integer, not number", check(R"({"a":{"type":"integer"}})", R"({"a":1.5})"));
	EXPECT_EQ("a must be of type integer, not number", check(R"({"a":{"type":"integer"}})", R"({"a":1e300})"));
	EXPECT_EQ("a must be of type string, not null", check(R"({"a":{"type":"string"}})", R"({"a":null})"));
	EXPECT_EQ(R"(a must be one of ["x","y"])", check(R"({"a":{"type":"string","enum":["x","y"]}})", R"({"a":"z"})"));
	EXPECT_EQ("a must be at least 0", check(R"({"a":{"type":"number","minimum":0}})", R"({"a":-0.5})"));
	EXPECT_EQ("a must be at most 1", check(R"({"a":{"type":"number","maximum":1}})", R"({"a":2})"));
}

TEST(lagi_mcp_tools, nested_arguments) {
	auto properties = R"({"lines":{"type":"array","minItems":1,"maxItems":2,"items":{"type":"object","required":["id"],
		"properties":{"id":{"type":"integer"},"text":{"type":"string"}}}}})";
	EXPECT_EQ("", check(properties, R"({"lines":[{"id":1},{"id":2,"text":"a"}]})"));
	EXPECT_EQ("lines must have at least 1 elements", check(properties, R"({"lines":[]})"));
	EXPECT_EQ("lines must have at most 2 elements", check(properties, R"({"lines":[{"id":1},{"id":1},{"id":1}]})"));
	EXPECT_EQ("Missing argument: lines[1].id", check(properties, R"({"lines":[{"id":1},{"text":"a"}]})"));
	EXPECT_EQ("lines[0].text must be of type string, not integer", check(properties, R"({"lines":[{"id":1,"text":5}]})"));
	EXPECT_EQ("lines[0] must be of type object, not integer", check(properties, R"({"lines":[1]})"));
}
