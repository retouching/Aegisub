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

/// @file tools.h
/// @brief The tools offered to MCP clients
/// @ingroup libaegisub

#pragma once

#include <libaegisub/cajun/elements.h>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace agi::mcp {

struct Tool {
	std::string name;
	/// Tells the model what the tool does and when to use it
	std::string description;
	/// JSON Schema of the arguments, limited to what CheckArguments supports
	json::Object schema;
	/// The tool changes nothing, neither in the script nor on disk
	bool read_only;
	/// The tool may lose something which can't be undone in Aegisub. Clients
	/// usually ask the user before calling these.
	bool destructive;
	/// The tool is implemented by the bridge rather than by Aegisub
	bool bridge;

	// JSON can't be copied, but MSVC tries to when a vector grows unless this
	// says that it can only be moved
	Tool(std::string name, std::string description, json::Object schema, bool read_only, bool destructive, bool bridge)
	: name(std::move(name)), description(std::move(description)), schema(std::move(schema))
	, read_only(read_only), destructive(destructive), bridge(bridge) { }
	Tool(Tool&&) = default;
	Tool& operator=(Tool&&) = default;
};

/// All tools. Aegisub and the bridge share this list, so that the bridge can
/// describe the tools even when Aegisub isn't running.
std::span<const Tool> Tools();

/// How to replace the text of a sign, for models
std::string_view SignGuide();

/// @return nullptr if there is no such tool
Tool const* FindTool(std::string_view name);

/// Build the result of a tools/list request
json::Object ListTools();

/// Check a tool's arguments against its schema.
///
/// The supported keywords are type, enum, properties, required, items,
/// minimum, maximum, minItems and maxItems. Members which aren't listed in
/// properties are always rejected, to catch misspelled arguments.
///
/// @return A description of the first problem, or nothing if they are valid
std::optional<std::string> CheckArguments(json::Object const& schema, json::Object const& arguments);

/// Get an argument of a tool whose arguments have been checked
/// @tparam T bool, int, double, std::string, or a std::vector of int, double or std::string
/// @return Nothing if the argument is missing
template<typename T>
std::optional<T> GetArgument(json::Object const& arguments, std::string_view name);

/// Build the result of a tool call which consists of a piece of text
json::Object TextResult(std::string text, bool is_error = false);

}
