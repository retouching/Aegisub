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

/// @file tools_draw.cpp
/// @brief MCP tools which place lines on the video and draw
/// @ingroup mcp

#include "edit_lines.h"
#include "request.h"

#include "../ass_style.h"
#include "../compat.h"
#include "../include/aegisub/context.h"
#include "../override_edit.h"
#include "../subs_controller.h"

#include <libaegisub/ass/drawing.h>
#include <libaegisub/format.h>
#include <libaegisub/json.h>
#include <libaegisub/of_type_adaptor.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace mcp {
namespace {
using agi::ass::Drawing;
using agi::ass::FormatNumber;
using agi::ass::Point;
using agi::mcp::GetArgument;
using Tags = std::vector<std::pair<std::string, std::string>>;

std::string FormatPoint(double x, double y) {
	return FormatNumber(x) + "," + FormatNumber(y);
}

json::Object DescribePoint(Vector2D point) {
	json::Object ret;
	ret["x"] = point.X();
	ret["y"] = point.Y();
	return ret;
}

bool HasTag(AssDialogue const& line, std::string_view name) {
	auto blocks = line.ParseTags();
	for (auto block : blocks | agi::of_type<AssDialogueBlockOverride>()) {
		if (std::ranges::any_of(block->Tags, [&](auto const& tag) { return tag.Name == name; }))
			return true;
	}
	return false;
}

json::Object GetLineGeometry(Request& request) {
	auto& file = *request.c->ass;
	json::Array lines;
	for (auto line : request.FindLines(*request.Get<std::vector<int>>("ids"))) {
		json::Object entry;
		entry["id"] = line->Id;
		entry["position"] = DescribePoint(override_edit::GetPosition(file, *line));
		entry["alignment"] = override_edit::GetAlignment(file, *line);

		Vector2D from, to;
		int start, end;
		if (override_edit::GetMove(*line, from, to, start, end)) {
			json::Object move;
			move["to"] = DescribePoint(to);
			if (start || end) {
				move["from_ms"] = start;
				move["to_ms"] = end;
			}
			entry["move"] = std::move(move);
		}
		else
			entry["has_position"] = HasTag(*line, "\\pos");
		if (auto origin = override_edit::GetOrigin(*line)) entry["origin"] = DescribePoint(origin);

		float x, y, z;
		override_edit::GetRotation(file, *line, x, y, z);
		json::Object rotation;
		rotation["x"] = x;
		rotation["y"] = y;
		rotation["z"] = z;
		entry["rotation"] = std::move(rotation);

		Vector2D scale;
		override_edit::GetScale(file, *line, scale);
		entry["scale"] = DescribePoint(scale);
		override_edit::GetShear(*line, x, y);
		if (x || y) entry["shear"] = DescribePoint(Vector2D(x, y));

		int clip_scale;
		bool inverse;
		if (auto path = override_edit::GetVectorClip(*line, clip_scale, inverse); !path.empty()) {
			Drawing drawing(path);
			double factor = std::pow(2, 1 - clip_scale);
			drawing.Transform([&](Point p) { return p * factor; });
			json::Object clip;
			clip["path"] = drawing.ToString();
			clip["inverse"] = inverse;
			entry["clip"] = std::move(clip);
		}
		lines.push_back(std::move(entry));
	}

	json::Object result;
	result["revision"] = request.c->subsController->GetRevision();
	result["lines"] = std::move(lines);
	return JsonResult(result);
}

/// Split the tags a client gave into names and values
Tags ParseTags(std::string text) {
	std::erase_if(text, [](char c) { return c == '{' || c == '}' || c == '\r' || c == '\n'; });
	Tags tags;
	if (text.empty()) return tags;
	if (text[0] != '\\')
		throw ToolError("Tags start with a backslash, unlike \"" + text + "\".");

	AssDialogueBlockOverride block(text);
	block.ParseTags();
	for (auto const& tag : block.Tags) {
		if (!tag.IsValid())
			throw ToolError(agi::format("%s isn't an override tag.", tag.Name));
		tags.emplace_back(tag.Name, std::string(tag).substr(tag.Name.size()));
	}
	return tags;
}

json::Object SetTags(Request& request) {
	auto lines = request.FindLines(*request.Get<std::vector<int>>("ids"));
	auto tags = ParseTags(request.Get<std::string>("tags").value_or(""));
	auto remove = request.Get<std::vector<std::string>>("remove").value_or(std::vector<std::string>());
	if (tags.empty() && remove.empty())
		throw ToolError("Give tags to set, or to remove.");
	for (auto& name : remove) {
		if (!name.starts_with('\\')) name.insert(0, 1, '\\');
	}

	for (auto line : lines) {
		if (!remove.empty()) {
			auto blocks = line->ParseTags();
			std::erase_if(blocks, [&](auto& block) {
				auto override = dynamic_cast<AssDialogueBlockOverride *>(block.get());
				return override && std::erase_if(override->Tags, [&](auto const& tag) {
					return std::ranges::find(remove, tag.Name) != remove.end();
				}) && override->Tags.empty();
			});
			if (blocks.empty()) line->Text = "";
			line->UpdateText(blocks);
		}
		if (!tags.empty()) override_edit::Set(*line, tags);
	}
	Commit(request.c, _("edit tags"), AssFile::COMMIT_DIAG_TEXT);
	return EditResult(request.c, {}, false);
}

/// Get the value of a clip. Only rectangles can be animated, so those stay such.
std::string FormatClip(Drawing const& drawing) {
	if (!drawing.IsRectangle()) return "(" + drawing.ToString() + ")";
	auto bounds = drawing.GetBounds();
	return "(" + FormatPoint(bounds.left, bounds.top) + "," + FormatPoint(bounds.right, bounds.bottom) + ")";
}

json::Object OffsetPosition(Request& request) {
	auto& file = *request.c->ass;
	auto lines = request.FindLines(*request.Get<std::vector<int>>("ids"));
	// The same line must not move twice
	std::unordered_set<AssDialogue *> unique(lines.begin(), lines.end());
	double dx = *request.Get<double>("x"), dy = *request.Get<double>("y");
	auto moved = [&](Vector2D p) { return FormatPoint(p.X() + dx, p.Y() + dy); };

	for (auto line : unique) {
		Vector2D from, to;
		int start, end;
		if (override_edit::GetMove(*line, from, to, start, end)) {
			auto times = start || end ? agi::format(",%d,%d", start, end) : "";
			override_edit::Set(*line, "\\move", agi::format("(%s,%s%s)", moved(from), moved(to), times));
		}
		else
			override_edit::Set(*line, "\\pos", "(" + moved(override_edit::GetPosition(file, *line)) + ")");
		if (auto origin = override_edit::GetOrigin(*line))
			override_edit::Set(*line, "\\org", "(" + moved(origin) + ")");

		if (!request.Get<bool>("move_clip").value_or(true)) continue;
		int scale;
		bool inverse;
		auto path = override_edit::GetVectorClip(*line, scale, inverse);
		if (path.empty()) continue;

		auto tag = inverse ? "\\iclip" : "\\clip";
		Drawing drawing(path);
		double factor = std::pow(2, scale - 1);
		drawing.Transform([&](Point p) { return p + Point{dx, dy} * factor; });
		if (scale == 1)
			override_edit::Set(*line, tag, FormatClip(drawing));
		else
			override_edit::Set(*line, tag, agi::format("(%d,%s)", scale, drawing.ToString()));
	}
	Commit(request.c, _("positioning"), AssFile::COMMIT_DIAG_TEXT);
	return EditResult(request.c, {}, false);
}

/// Build a drawing from the shapes a client gave
Drawing GetShapes(Request const& request) {
	Drawing drawing;
	int index = 0;
	for (json::Object const& shape : static_cast<json::Array const&>(*agi::json_util::find(request.Arguments(), "shapes"))) {
		auto number = [&](const char *name) {
			auto value = GetArgument<double>(shape, name);
			if (!value) throw ToolError(agi::format("shapes[%d] needs %s.", index, name));
			return *value;
		};
		auto type = *GetArgument<std::string>(shape, "type");

		if (type == "rectangle" || type == "ellipse") {
			double x = number("x"), y = number("y"), width = number("width"), height = number("height");
			if (type == "rectangle")
				drawing.AddRectangle(x, y, width, height, GetArgument<double>(shape, "radius").value_or(0));
			else
				drawing.AddEllipse(x, y, width, height);
		}
		else if (type == "path") {
			Drawing path(GetArgument<std::string>(shape, "path").value_or(""));
			if (path.Empty()) throw ToolError(agi::format("shapes[%d] needs a path, such as m 0 0 l 10 0 10 10.", index));
			drawing.Append(path);
		}
		else {
			auto numbers = GetArgument<std::vector<double>>(shape, "points").value_or(std::vector<double>());
			if (numbers.empty() || numbers.size() % 2)
				throw ToolError(agi::format("shapes[%d] needs points, with two numbers for each.", index));
			std::vector<Point> points;
			for (size_t i = 0; i < numbers.size(); i += 2) points.push_back({numbers[i], numbers[i + 1]});
			if (type == "polygon")
				drawing.AddPolygon(points);
			else
				drawing.AddCurve(points);
		}
		++index;
	}
	return drawing;
}

json::Object SetClip(Request& request) {
	auto lines = request.FindLines(*request.Get<std::vector<int>>("ids"));
	auto tag = request.Get<bool>("inverse").value_or(false) ? "\\iclip" : "\\clip";
	auto value = FormatClip(GetShapes(request));
	for (auto line : lines) override_edit::Set(*line, tag, value);
	Commit(request.c, _("edit clip"), AssFile::COMMIT_DIAG_TEXT);
	return EditResult(request.c, {}, false);
}

json::Object DrawShape(Request& request) {
	auto c = request.c;
	auto drawing = GetShapes(request);
	auto tags = ParseTags(request.Get<std::string>("tags").value_or(""));

	// Have the drawing start at its top left corner: renderers disagree on
	// what to do with negative coordinates
	auto bounds = drawing.GetBounds();
	drawing.Transform([&](Point p) { return p - Point{bounds.left, bounds.top}; });
	auto position = "(" + FormatPoint(bounds.left, bounds.top) + ")";

	auto id = request.Get<int>("id");
	AssDialogue *line = nullptr;
	int type = AssFile::COMMIT_DIAG_TEXT;
	if (id) {
		line = request.FindLine(*id);
		AssDialogueBase edited = *line;
		type |= EditLine(c, request.Arguments(), edited);
		if (edited.End < edited.Start) throw ToolError("The line would end before it starts.");

		// Keep its other tags
		auto blocks = line->ParseTags();
		auto override = dynamic_cast<AssDialogueBlockOverride *>(blocks.front().get());
		if (!override || std::ranges::none_of(override->Tags, [](auto const& tag) { return tag.Name == "\\p"; }))
			throw ToolError(agi::format("Line %d isn't a drawing.", *id));
		static_cast<AssDialogueBase&>(*line) = edited;
		line->Text = override->GetText();
		tags.insert(tags.begin(), {"\\pos", position});
	}
	else {
		auto position_in_script = GetPosition(request).value_or(c->ass->Events.end());
		line = MakeLine(c, request.Arguments(), "The drawing").release();
		c->ass->Events.insert(position_in_script, *line);
		type = AssFile::COMMIT_DIAG_ADDREM;

		// Undo what the style would do to it
		Tags defaults{{"\\an", "7"}, {"\\pos", position}, {"\\bord", "0"}, {"\\shad", "0"}};
		if (auto style = c->ass->GetStyle(line->Style)) {
			if (style->scalex != 100) defaults.emplace_back("\\fscx", "100");
			if (style->scaley != 100) defaults.emplace_back("\\fscy", "100");
			if (style->angle != 0) defaults.emplace_back("\\frz", "0");
		}
		defaults.emplace_back("\\p", "1");
		override_edit::Set(*line, defaults);
	}
	if (!tags.empty()) override_edit::Set(*line, tags);
	line->Text = line->Text.get() + drawing.ToString();

	Commit(c, _("draw a shape"), type);
	return EditResult(c, {line}, true);
}
}

void AddDrawTools(ToolMap& tools) {
	tools["get_line_geometry"] = Immediate(GetLineGeometry);
	tools["set_tags"] = Immediate(SetTags);
	tools["offset_position"] = Immediate(OffsetPosition);
	tools["set_clip"] = Immediate(SetClip);
	tools["draw_shape"] = Immediate(DrawShape);
}

}
