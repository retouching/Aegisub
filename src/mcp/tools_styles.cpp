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

/// @file tools_styles.cpp
/// @brief MCP tools which edit the styles and the information about the script
/// @ingroup mcp

#include "describe.h"
#include "request.h"

#include "../ass_file.h"
#include "../ass_info.h"
#include "../ass_style.h"
#include "../compat.h"
#include "../include/aegisub/context.h"
#include "../style_renamer.h"
#include "../subs_controller.h"

#include <libaegisub/color.h>
#include <libaegisub/format.h>
#include <libaegisub/json.h>

#include <algorithm>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <set>

namespace mcp {
namespace {
AssStyle *FindStyle(agi::Context *c, std::string const& name) {
	auto style = c->ass->GetStyle(name);
	if (!style) throw ToolError(agi::format("There is no style named \"%s\".", name));
	return style;
}

void Edit(Request const& request, AssStyle& style) {
	auto set = [&]<typename T>(const char *name, T& member) {
		if (auto value = request.Get<T>(name)) member = std::move(*value);
	};
	auto set_color = [&](const char *name, agi::Color& member) {
		auto value = request.Get<std::string>(name);
		if (!value) return;
		auto color = agi::Color::Parse(*value);
		if (!color) throw ToolError(agi::format("%s isn't a color: \"%s\".", name, *value));
		member = *color;
	};

	set("font", style.font);
	set("size", style.fontsize);
	set_color("primary_color", style.primary);
	set_color("secondary_color", style.secondary);
	set_color("outline_color", style.outline);
	set_color("shadow_color", style.shadow);
	set("bold", style.bold);
	set("italic", style.italic);
	set("underline", style.underline);
	set("strikeout", style.strikeout);
	set("scale_x", style.scalex);
	set("scale_y", style.scaley);
	set("spacing", style.spacing);
	set("angle", style.angle);
	set("border_style", style.borderstyle);
	set("outline", style.outline_w);
	set("shadow", style.shadow_w);
	set("alignment", style.alignment);
	set("margin_left", style.Margin[0]);
	set("margin_right", style.Margin[1]);
	set("margin_vertical", style.Margin[2]);
	set("encoding", style.encoding);

	style.font = FieldValue(style.font);
	if (style.font.empty()) throw ToolError("The name of the font is empty.");
}

json::Object SetStyle(Request& request) {
	auto c = request.c;
	auto name = FieldValue(*request.Get<std::string>("name"));
	if (name.empty()) throw ToolError("The name of the style is empty.");
	auto style = c->ass->GetStyle(name);

	AssStyle edited;
	if (auto source = request.Get<std::string>("copy_from"))
		edited = *FindStyle(c, *source);
	else if (style)
		edited = *style;
	edited.name = style ? style->name : name;
	Edit(request, edited);

	bool rename = false;
	if (auto new_name = request.Get<std::string>("new_name")) {
		FindStyle(c, name);
		edited.name = FieldValue(*new_name);
		if (edited.name.empty()) throw ToolError("The new name of the style is empty.");
		auto existing = c->ass->GetStyle(edited.name);
		if (existing && existing != style)
			throw ToolError(agi::format("There is already a style named \"%s\".", edited.name));
		rename = edited.name != style->name;
	}
	edited.UpdateData();

	if (rename) StyleRenamer(*c->ass, style->name, edited.name).Replace();
	bool is_new = !style;
	if (is_new) {
		style = new AssStyle(edited);
		c->ass->Styles.push_back(*style);
	}
	else
		*style = edited;
	Commit(c, _("style change"), AssFile::COMMIT_STYLES | (rename ? AssFile::COMMIT_DIAG_FULL : 0));

	json::Object result;
	result["revision"] = c->subsController->GetRevision();
	result["created"] = is_new;
	result["style"] = DescribeStyle(*style);
	return JsonResult(result);
}

json::Object DeleteStyles(Request& request) {
	auto c = request.c;
	std::set<AssStyle *> styles;
	auto names = *request.Get<std::vector<std::string>>("names");
	for (auto const& name : names)
		styles.insert(FindStyle(c, name));

	int type = AssFile::COMMIT_STYLES;
	if (auto replacement = request.Get<std::string>("replace_with")) {
		auto new_style = FindStyle(c, *replacement);
		if (styles.contains(new_style))
			throw ToolError("The style to replace them with is one of those to delete.");
		for (auto style : styles)
			StyleRenamer(*c->ass, style->name, new_style->name).Replace();
		type |= AssFile::COMMIT_DIAG_FULL;
	}
	else {
		for (auto style : styles) {
			if (StyleRenamer(*c->ass, style->name, "").NeedsReplace())
				throw ToolError(agi::format("Lines use the style \"%s\": tell which one to give them with replace_with.", style->name));
		}
	}

	for (auto style : styles) delete style;
	Commit(c, _("style delete"), type);

	json::Object result;
	result["revision"] = c->subsController->GetRevision();
	return JsonResult(result);
}

json::Object SetScriptInfo(Request& request) {
	auto c = request.c;
	std::vector<std::pair<std::string, std::string>> entries;
	for (json::Object const& entry : static_cast<json::Array const&>(*agi::json_util::find(request.Arguments(), "entries"))) {
		auto name = boost::trim_copy(*agi::mcp::GetArgument<std::string>(entry, "name"));
		if (name.empty() || name.find_first_of(":\r\n") != std::string::npos || name[0] == ';' || name[0] == '[')
			throw ToolError(agi::format("\"%s\" can't be the name of an entry.", name));
		if (boost::iequals(name, "ScriptType"))
			throw ToolError("ScriptType depends on the format of the file, and can't be changed.");
		auto value = agi::mcp::GetArgument<std::string>(entry, "value").value_or("");
		if (value.find_first_of("\r\n") != std::string::npos)
			throw ToolError(agi::format("The value of %s has several lines.", name));
		entries.emplace_back(std::move(name), boost::trim_copy(value));
	}

	for (auto const& [name, value] : entries)
		c->ass->SetScriptInfo(name, value);
	Commit(c, _("property changes"), AssFile::COMMIT_SCRIPTINFO);

	json::Object info;
	for (auto const& entry : c->ass->Info)
		info[std::string(entry.Key())] = std::string(entry.Value());
	json::Object result;
	result["revision"] = c->subsController->GetRevision();
	result["info"] = std::move(info);
	return JsonResult(result);
}
}

void AddStyleTools(ToolMap& tools) {
	tools["set_style"] = Immediate(SetStyle);
	tools["delete_styles"] = Immediate(DeleteStyles);
	tools["set_script_info"] = Immediate(SetScriptInfo);
}

}
