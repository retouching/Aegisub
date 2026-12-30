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

#include "libaegisub/mcp/tools.h"

#include "libaegisub/exception.h"
#include "libaegisub/format.h"
#include "libaegisub/json.h"

#include <algorithm>
#include <cmath>

namespace agi::mcp {
namespace {
using json_util::Type;

constexpr bool ReadOnly = true;

/// A tool implemented by Aegisub
Tool AppTool(bool read_only, const char *name, const char *description, const char *properties, std::vector<std::string> required = {}) {
	json::Object schema;
	schema["type"] = "object";
	schema["properties"] = json_util::from_string(properties);
	schema["additionalProperties"] = false;
	if (!required.empty()) {
		json::Array names;
		for (auto& argument : required)
			names.push_back(std::move(argument));
		schema["required"] = std::move(names);
	}
	return {name, description, std::move(schema), read_only, false};
}

/// A tool implemented by the bridge. These only affect the connection.
Tool BridgeTool(const char *name, const char *description, const char *properties, std::vector<std::string> required = {}) {
	auto tool = AppTool(ReadOnly, name, description, properties, std::move(required));
	tool.bridge = true;
	return tool;
}

std::vector<Tool> MakeTools() {
	std::vector<Tool> tools;

	tools.push_back(BridgeTool("list_instances",
		"List the running Aegisub windows that accept connections, with the process ID and the open script of each. "
		"Only needed when several are running: with a single one, the other tools connect to it by themselves.",
		"{}"));

	tools.push_back(BridgeTool("select_instance",
		"Choose which running Aegisub the other tools act on.",
		R"({"pid": {"type": "integer", "description": "Process ID, from list_instances"}})",
		{"pid"}));

	tools.push_back(AppTool(ReadOnly, "get_status",
		"Get the state of Aegisub: the open script, video and audio files, the video's resolution and frame rate, "
		"the script's resolution, the current frame, the selected lines, unsaved changes, and whether a dialog or "
		"macro is keeping it busy. Call this first.",
		"{}"));

	return tools;
}

const char *TypeName(Type type) {
	switch (type) {
		case Type::Array:   return "array";
		case Type::Object:  return "object";
		case Type::Integer: return "integer";
		case Type::Double:  return "number";
		case Type::String:  return "string";
		case Type::Boolean: return "boolean";
		case Type::Null:    return "null";
	}
	throw InternalError("Unknown JSON type");
}

double ToDouble(json::UnknownElement const& number) {
	if (json_util::type_of(number) == Type::Integer)
		return static_cast<double>(static_cast<json::Integer const&>(number));
	return static_cast<json::Double const&>(number);
}

bool HasType(json::UnknownElement const& value, std::string_view expected) {
	auto type = json_util::type_of(value);
	if (expected == TypeName(type)) return true;
	if (expected == "number") return type == Type::Integer;
	// JSON makes no difference between 1 and 1.0
	if (expected == "integer" && type == Type::Double) {
		double d = static_cast<json::Double const&>(value), unused;
		return std::abs(d) < 1e15 && std::modf(d, &unused) == 0;
	}
	return false;
}

std::optional<std::string> Check(json::Object const& schema, json::UnknownElement const& value, std::string const& path);

std::optional<std::string> CheckObject(json::Object const& schema, json::Object const& object, std::string const& path) {
	auto prefix = path.empty() ? path : path + ".";

	if (auto required = json_util::find(schema, "required")) {
		for (auto const& name : static_cast<json::Array const&>(*required)) {
			auto const& str = static_cast<json::String const&>(name);
			if (!object.contains(str))
				return "Missing argument: " + prefix + str;
		}
	}

	auto properties = json_util::find(schema, "properties");
	for (auto const& [name, value] : object) {
		auto property = properties ? json_util::find(*properties, name) : nullptr;
		if (!property)
			return "Unknown argument: " + prefix + name;
		if (auto error = Check(*property, value, prefix + name))
			return error;
	}
	return {};
}

std::optional<std::string> CheckArray(json::Object const& schema, json::Array const& array, std::string const& path) {
	auto limit = [&](const char *name) -> std::optional<size_t> {
		if (auto value = json_util::find(schema, name))
			return static_cast<size_t>(static_cast<json::Integer const&>(*value));
		return {};
	};
	if (auto min = limit("minItems"); min && array.size() < *min)
		return agi::format("%s must have at least %d elements", path, *min);
	if (auto max = limit("maxItems"); max && array.size() > *max)
		return agi::format("%s must have at most %d elements", path, *max);

	if (auto items = json_util::find(schema, "items")) {
		for (size_t i = 0; i < array.size(); ++i) {
			if (auto error = Check(*items, array[i], agi::format("%s[%d]", path, i)))
				return error;
		}
	}
	return {};
}

std::optional<std::string> Check(json::Object const& schema, json::UnknownElement const& value, std::string const& path) {
	if (auto type = json_util::find_string(schema, "type"); type && !HasType(value, *type))
		return agi::format("%s must be of type %s, not %s", path, *type, TypeName(json_util::type_of(value)));

	if (auto values = json_util::find(schema, "enum")) {
		auto line = json_util::to_line(value);
		auto const& array = static_cast<json::Array const&>(*values);
		if (std::ranges::none_of(array, [&](auto const& allowed) { return json_util::to_line(allowed) == line; }))
			return agi::format("%s must be one of %s", path, json_util::to_line(array));
	}

	switch (json_util::type_of(value)) {
		case Type::Object:
			return CheckObject(schema, value, path);
		case Type::Array:
			return CheckArray(schema, value, path);
		case Type::Integer:
		case Type::Double:
			if (auto min = json_util::find(schema, "minimum"); min && ToDouble(value) < ToDouble(*min))
				return agi::format("%s must be at least %s", path, json_util::to_line(*min));
			if (auto max = json_util::find(schema, "maximum"); max && ToDouble(value) > ToDouble(*max))
				return agi::format("%s must be at most %s", path, json_util::to_line(*max));
			return {};
		default:
			return {};
	}
}
}

std::span<const Tool> Tools() {
	static const auto tools = MakeTools();
	return tools;
}

Tool const* FindTool(std::string_view name) {
	auto tools = Tools();
	auto it = std::ranges::find(tools, name, &Tool::name);
	return it == tools.end() ? nullptr : &*it;
}

json::Object ListTools() {
	json::Array list;
	for (auto const& tool : Tools()) {
		json::Object annotations;
		annotations["readOnlyHint"] = tool.read_only;
		// Everything happens within Aegisub and the user's files
		annotations["openWorldHint"] = false;

		json::Object entry;
		entry["name"] = tool.name;
		entry["description"] = tool.description;
		entry["inputSchema"] = json_util::from_string(json_util::to_line(tool.schema));
		entry["annotations"] = std::move(annotations);
		list.push_back(std::move(entry));
	}

	json::Object result;
	result["tools"] = std::move(list);
	return result;
}

std::optional<std::string> CheckArguments(json::Object const& schema, json::Object const& arguments) {
	return CheckObject(schema, arguments, "");
}

json::Object TextResult(std::string text, bool is_error) {
	json::Object block;
	block["type"] = "text";
	block["text"] = std::move(text);
	json::Array content;
	content.push_back(std::move(block));

	json::Object result;
	result["content"] = std::move(content);
	if (is_error) result["isError"] = true;
	return result;
}

}
