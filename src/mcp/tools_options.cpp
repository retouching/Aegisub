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

/// @file tools_options.cpp
/// @brief MCP tools which use the preferences
/// @ingroup mcp

#include "command_policy.h"
#include "request.h"

#include "../compat.h"
#include "../options.h"

#include <libaegisub/color.h>
#include <libaegisub/format.h>
#include <libaegisub/json.h>
#include <libaegisub/option.h>
#include <libaegisub/option_value.h>
#include <libaegisub/util.h>

#include <sstream>
#include <wx/string.h>

namespace mcp {
namespace {
using agi::OptionType;

json::UnknownElement ToJson(std::string const& value) { return json::String(value); }
json::UnknownElement ToJson(int64_t value) { return json::Integer(value); }
json::UnknownElement ToJson(double value) { return json::Double(value); }
json::UnknownElement ToJson(bool value) { return json::Boolean(value); }
json::UnknownElement ToJson(agi::Color const& value) { return json::String(value.GetHexFormatted(true)); }

template<typename T>
json::UnknownElement ToJson(std::vector<T> const& values) {
	json::Array array;
	for (T value : values) array.push_back(ToJson(value));
	return array;
}

json::UnknownElement GetValue(agi::OptionValue const& option) {
	switch (option.GetType()) {
		case OptionType::String:     return ToJson(option.GetString());
		case OptionType::Int:        return ToJson(option.GetInt());
		case OptionType::Double:     return ToJson(option.GetDouble());
		case OptionType::Color:      return ToJson(option.GetColor());
		case OptionType::Bool:       return ToJson(option.GetBool());
		case OptionType::ListString: return ToJson(option.GetListString());
		case OptionType::ListInt:    return ToJson(option.GetListInt());
		case OptionType::ListDouble: return ToJson(option.GetListDouble());
		case OptionType::ListColor:  return ToJson(option.GetListColor());
		case OptionType::ListBool:   return ToJson(option.GetListBool());
	}
	return json::Null();
}

std::string Lower(std::string const& text) { return from_wx(to_wx(text).Lower()); }

json::Object GetOptions(Request& request) {
	auto search = Lower(request.Get<std::string>("search").value_or(""));
	json::Object options;
	json::Array protected_options;
	for (auto const& option : config::opt->GetAll()) {
		auto const& name = option->GetName();
		if (Lower(name).find(search) == std::string::npos) continue;
		options[name] = GetValue(*option);
		if (IsOptionProtected(name)) protected_options.push_back(name);
	}
	if (options.empty()) throw ToolError("There is no option with this in its name.");

	json::Object result;
	result["options"] = std::move(options);
	if (!protected_options.empty()) result["only_the_user_can_change"] = std::move(protected_options);
	return JsonResult(result);
}

/// Parse the value of an option
template<typename T>
T Parse(std::string const& value, const char *expected) {
	T ret;
	if (!agi::util::try_parse(value, &ret)) throw ToolError(agi::format("The value must be %s.", expected));
	return ret;
}

bool ParseBool(std::string const& value) {
	if (value != "true" && value != "false") throw ToolError("The value must be true or false.");
	return value == "true";
}

agi::Color ParseColor(std::string const& value) {
	auto color = agi::Color::Parse(value);
	if (!color) throw ToolError("The value must be a color, such as #FF8000.");
	return *color;
}

template<typename T, typename Element>
std::vector<T> ParseList(std::string const& value, std::vector<T> const&, Element&& parse) {
	json::UnknownElement root;
	try {
		root = agi::json_util::from_string(value);
		std::vector<T> ret;
		for (auto const& element : static_cast<json::Array const&>(root)) ret.push_back(parse(element));
		return ret;
	}
	catch (json::Exception const&) {
		throw ToolError("The value must be a JSON array like the one get_options shows.");
	}
}

json::Object SetOption(Request& request) {
	auto name = *request.Get<std::string>("name");
	agi::OptionValue *option = nullptr;
	for (auto const& other : config::opt->GetAll()) {
		if (other->GetName() == name) option = other.get();
	}
	if (!option) throw ToolError("There is no option with this name. get_options finds them.");
	if (IsOptionProtected(name))
		throw ToolError("Only the user can change this option, in the preferences of Aegisub.");

	json::Object result;
	result["name"] = name;
	result["previous_value"] = GetValue(*option);

	auto value = request.Get<std::string>("value");
	if (!value)
		option->Reset();
	else switch (option->GetType()) {
		case OptionType::String: option->SetString(*value); break;
		case OptionType::Int:    option->SetInt(Parse<int>(*value, "an integer")); break;
		case OptionType::Double: option->SetDouble(Parse<double>(*value, "a number")); break;
		case OptionType::Color:  option->SetColor(ParseColor(*value)); break;
		case OptionType::Bool:   option->SetBool(ParseBool(*value)); break;
		case OptionType::ListString:
			option->SetListString(ParseList(*value, option->GetListString(), [](auto const& e) { return static_cast<json::String const&>(e); }));
			break;
		case OptionType::ListInt:
			option->SetListInt(ParseList(*value, option->GetListInt(), [](auto const& e) { return static_cast<json::Integer const&>(e); }));
			break;
		case OptionType::ListDouble:
			option->SetListDouble(ParseList(*value, option->GetListDouble(), [](auto const& e) { return static_cast<json::Double const&>(e); }));
			break;
		case OptionType::ListColor:
			option->SetListColor(ParseList(*value, option->GetListColor(), [](auto const& e) { return ParseColor(static_cast<json::String const&>(e)); }));
			break;
		case OptionType::ListBool:
			option->SetListBool(ParseList(*value, option->GetListBool(), [](auto const& e) { return static_cast<json::Boolean const&>(e); }));
			break;
	}
	result["value"] = GetValue(*option);
	return JsonResult(result);
}
}

void AddOptionTools(ToolMap& tools) {
	tools["get_options"] = Immediate(GetOptions);
	tools["set_option"] = Immediate(SetOption);
}

}
