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

/// @file tools_perspective.cpp
/// @brief MCP tool which lays lines on a surface of the video
/// @ingroup mcp

#include "edit_lines.h"
#include "request.h"

#include "../ass_attachment.h"
#include "../ass_info.h"
#include "../ass_style.h"
#include "../async_video_provider.h"
#include "../compat.h"
#include "../include/aegisub/context.h"
#include "../line_follower.h"
#include "../override_edit.h"
#include "../project.h"
#include "../subs_controller.h"
#include "../video_frame.h"

#include <libaegisub/dispatch.h>
#include <libaegisub/format.h>
#include <libaegisub/image.h>
#include <libaegisub/motion/transform.h>
#include <libaegisub/of_type_adaptor.h>
#include <libaegisub/vfr.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace mcp {
namespace {
using agi::ass::Bounds;
using agi::ass::FormatNumber;
using agi::motion::Corners;
using agi::motion::Point;
using agi::motion::Quad;
using agi::motion::Transform;

template<size_t N>
bool IsOneOf(std::string const& name, const char *const (&names)[N]) {
	return std::ranges::find(names, name) != std::end(names);
}

/// Remove the override tags of a line for which a function returns true
template<typename Predicate>
void RemoveTags(AssDialogue& line, Predicate&& remove) {
	auto blocks = line.ParseTags();
	for (auto block : blocks | agi::of_type<AssDialogueBlockOverride>())
		std::erase_if(block->Tags, remove);
	line.UpdateText(blocks);
}

/// How to measure a line
struct Setup {
	/// Only has the letters and drawings of the line, without borders or
	/// effects, and flat on the screen
	std::shared_ptr<AssFile> script;
	/// Position of the line, in pixels of the video
	Point anchor;
	/// How many times larger than usual things are
	double zoom;
};

Setup GetSetup(agi::Context *c, AssDialogue const& line, double zoom) {
	auto subs = std::make_shared<AssFile>();
	subs->Info = c->ass->Info;
	subs->Attachments = c->ass->Attachments;

	// The same text takes a larger part of a smaller screen
	int script_width, script_height;
	c->ass->GetResolution(script_width, script_height);
	int width = std::max(1, static_cast<int>(std::lround(script_width / zoom)));
	int height = std::max(1, static_cast<int>(std::lround(script_height / zoom)));
	subs->SetScriptInfo("PlayResX", std::to_string(width));
	subs->SetScriptInfo("PlayResY", std::to_string(height));

	int alignment = override_edit::GetAlignment(*c->ass, line);
	// Letters can go a bit further than where they should start
	auto place = [](int column, int size) { return std::floor(size * std::array{.05, .5, .95}[column]); };
	Point position{place((alignment - 1) % 3, width), place(2 - (alignment - 1) / 3, height)};

	for (auto const& style : c->ass->Styles) {
		auto flat = new AssStyle(style);
		flat->primary = agi::Color(255, 255, 255);
		flat->outline_w = flat->shadow_w = flat->angle = 0;
		flat->borderstyle = 1;
		flat->UpdateData();
		subs->Styles.push_back(*flat);
	}

	auto flat = new AssDialogue(line);
	subs->Events.push_back(*flat);
	flat->Comment = false;
	flat->Effect = "";
	RemoveTags(*flat, [](AssOverrideTag const& tag) {
		return !IsOneOf(tag.Name, {
			"\\fn", "\\fs", "\\fscx", "\\fscy", "\\fsp", "\\fe", "\\b", "\\i", "\\u", "\\s", "\\p", "\\pbo", "\\r", "\\an", "\\a"
		});
	});
	override_edit::Set(*flat, {{"\\pos", "(" + FormatNumber(position.x) + "," + FormatNumber(position.y) + ")"}, {"\\q", "2"}});

	auto const& video = Video(c);
	return {subs, {position.x * video.GetWidth() / width, position.y * video.GetHeight() / height}, static_cast<double>(script_height) / height};
}

/// Find where something is in a transparent picture, in pixels. The pixels at
/// its edges are only partly covered, which tells where the edges really are.
/// @return Nothing if there is nothing, or if it may go on out of the picture
std::optional<Bounds> Measure(VideoFrame const& frame, bool& visible) {
	auto rect = agi::VisibleBounds(frame.data.data(), frame.width, frame.height, frame.pitch, frame.flipped);
	visible = rect.has_value();
	if (!rect) return {};
	int right = rect->x + rect->width, bottom = rect->y + rect->height;
	if (rect->x == 0 || rect->y == 0 || right == static_cast<int>(frame.width) || bottom == static_cast<int>(frame.height)) return {};

	int left_alpha = 0, right_alpha = 0, top_alpha = 0, bottom_alpha = 0;
	auto alpha = [&](int x, int y) -> int { return frame.data[(frame.flipped ? frame.height - 1 - y : y) * frame.pitch + x * 4 + 3]; };
	for (int y = rect->y; y < bottom; ++y) {
		left_alpha = std::max(left_alpha, alpha(rect->x, y));
		right_alpha = std::max(right_alpha, alpha(right - 1, y));
	}
	for (int x = rect->x; x < right; ++x) {
		top_alpha = std::max(top_alpha, alpha(x, rect->y));
		bottom_alpha = std::max(bottom_alpha, alpha(x, bottom - 1));
	}
	Bounds bounds{
		rect->x + 1 - left_alpha / 255., rect->y + 1 - top_alpha / 255.,
		right - 1 + right_alpha / 255., bottom - 1 + bottom_alpha / 255.
	};
	// Lines thinner than a pixel
	bounds.right = std::max(bounds.right, bounds.left + .1);
	bounds.bottom = std::max(bounds.bottom, bounds.top + .1);
	return bounds;
}

/// What a client asked for
struct Surface {
	/// In pixels of the video
	Quad corners;
	/// What it would be if it was seen from the front
	double width, height;
	std::string fit;
	double size;

	explicit Surface(Request const& request) {
		auto points = *request.Get<std::vector<double>>("points");
		auto const& video = Video(request.c);
		int script_width, script_height;
		request.c->ass->GetResolution(script_width, script_height);
		for (size_t i = 0; i < 4; ++i)
			corners[i] = {points[2 * i] * video.GetWidth() / script_width, points[2 * i + 1] * video.GetHeight() / script_height};

		std::array<double, 4> sides;
		for (size_t i = 0; i < 4; ++i) {
			auto side = corners[(i + 1) % 4] - corners[i], next = corners[(i + 2) % 4] - corners[(i + 1) % 4];
			sides[i] = std::hypot(side.x, side.y);
			if (side.x * next.y - side.y * next.x < 1)
				throw ToolError("The corners must go clockwise around the surface, starting where the top left corner of the text goes, and no three of them can be aligned.");
		}
		width = (sides[0] + sides[2]) / 2;
		height = (sides[1] + sides[3]) / 2;
		if (auto ratio = request.Get<double>("aspect_ratio")) width = height * *ratio;
		fit = request.Get<std::string>("fit").value_or("inside");
		size = request.Get<double>("size").value_or(100) / 100;
	}

	/// Get how to lay something on the surface
	/// @param bounds Where it is, in pixels of the video
	/// @return Nothing if part of it would be behind the camera
	std::optional<Transform> Place(Bounds const& bounds) const {
		double x = size, y = size;
		double fill_x = width / (bounds.right - bounds.left), fill_y = height / (bounds.bottom - bounds.top);
		if (fit == "stretch") {
			x *= fill_x;
			y *= fill_y;
		}
		else if (fit == "inside") {
			x *= std::min(fill_x, fill_y);
			y = x;
		}
		Transform move{{
			x, 0, width / 2 - x * (bounds.left + bounds.right) / 2,
			0, y, height / 2 - y * (bounds.top + bounds.bottom) / 2,
			0, 0, 1
		}};
		auto view = Transform::FromQuads(Corners({0, 0, width, height}), corners);
		if (!view) return {};

		auto ret = *view * move;
		auto depth = [&](Point p) { return ret.m[6] * p.x + ret.m[7] * p.y + ret.m[8]; };
		// The lines are measured with their position at the origin
		auto points = Corners(bounds);
		if (depth({0, 0}) < .01 || std::ranges::any_of(points, [&](Point p) { return depth(p) < .01; })) return {};
		double scale = ret.m[8];
		for (auto& value : ret.m) value /= scale;
		return ret;
	}
};

/// Lays lines on a surface, once it knows how large they are
struct Layout {
	std::shared_ptr<Request> request;
	Surface surface;
	int revision;
	std::vector<int> ids;
	/// Where the lines are relative to their position, in pixels of the video.
	/// These are the first ones, up to the one which is being measured.
	std::vector<Bounds> sizes;
};

json::Object LayLines(Layout const& layout) {
	auto c = layout.request->c;
	auto lines = layout.request->FindLines(layout.ids);
	bool wraps = c->ass->GetScriptInfoAsInt("WrapStyle") != 2;

	std::vector<std::string> texts;
	json::Array notes;
	for (size_t i = 0; i < lines.size(); ++i) {
		auto transform = layout.surface.Place(layout.sizes[i]);
		if (!transform)
			throw ToolError(agi::format("Line %d is too large for this surface. Use a smaller size, or let it fit inside.", lines[i]->Id));

		AssDialogue flat(*lines[i]);
		bool moves = false;
		RemoveTags(flat, [&](AssOverrideTag const& tag) {
			if (tag.Name == "\\move") moves = true;
			return IsOneOf(tag.Name, {"\\pos", "\\move", "\\org", "\\frx", "\\fry", "\\frz", "\\fr", "\\fax", "\\fay"});
		});
		std::vector<std::pair<std::string, std::string>> tags{{"\\pos", "(0,0)"}};
		if (auto style = c->ass->GetStyle(flat.Style); style && style->angle != 0) tags.emplace_back("\\frz", "0");
		// Rows were measured without a limit to their length
		if (wraps) tags.emplace_back("\\q", "2");
		override_edit::Set(flat, tags);
		texts.push_back(line_follower::Place(c, flat, *transform));
		if (moves) notes.push_back(agi::format("Line %d had a \\move, which is gone.", lines[i]->Id));
	}

	for (size_t i = 0; i < lines.size(); ++i) lines[i]->Text = texts[i];
	Commit(c, _("set perspective"), AssFile::COMMIT_DIAG_TEXT);

	json::Object result;
	result["revision"] = c->subsController->GetRevision();
	json::Array changed;
	for (auto line : lines) {
		json::Object entry;
		entry["id"] = line->Id;
		entry["text"] = line->Text.get();
		changed.push_back(std::move(entry));
	}
	result["lines"] = std::move(changed);
	if (!notes.empty()) result["notes"] = std::move(notes);
	return JsonResult(result);
}

/// Measure the next line, or finish if there are no more
/// @param zoom How much larger than usual to render it
/// @param last Is this zoom the right one? It is a guess otherwise.
void Continue(std::shared_ptr<Layout> const& layout, double zoom = 1, bool last = false) {
	auto const& request = layout->request;
	auto c = request->c;
	if (request->IsCancelled()) return request->Finish({});
	if (c->subsController->GetRevision() != layout->revision)
		throw ToolError("The script changed in the meantime. Try again.");
	if (layout->sizes.size() == layout->ids.size()) return request->Finish(LayLines(*layout));

	auto line = request->FindLine(layout->ids[layout->sizes.size()]);
	auto setup = GetSetup(c, *line, zoom);
	auto& event = setup.script->Events.front();
	event.End = std::max<int>(event.End, event.Start + 1000);
	auto& video = Video(c);
	int frame = std::clamp(c->project->Timecodes().FrameAtTime(line->Start, agi::vfr::START), 0, video.GetFrameCount() - 1);
	double time = line->Start;

	video.RenderAsync({.frame = frame, .time = time, .video = false, .replacement = setup.script}, [=](std::shared_ptr<const VideoFrame> rendered, std::string const& error) {
		bool visible = false;
		std::optional<Bounds> found;
		double width = 0, height = 0;
		if (rendered) {
			found = Measure(*rendered, visible);
			width = rendered->width;
			height = rendered->height;
		}

		agi::dispatch::Main().Async([=, failed = !rendered] {
			try {
				if (failed) throw ToolError("Could not render the line: " + error);
				if (!visible) throw ToolError(agi::format("Line %d has nothing to show.", layout->ids[layout->sizes.size()]));
				if (!found) {
					// It goes out of the screen
					if (zoom < .02) throw ToolError(agi::format("Line %d is too large to be measured.", layout->ids[layout->sizes.size()]));
					return Continue(layout, last ? zoom * .8 : zoom / 3, last);
				}

				auto [x, y] = setup.anchor;
				Bounds bounds{found->left - x, found->top - y, found->right - x, found->bottom - y};
				if (!last) {
					// Do it again with the largest size which fits, to be more precise
					double room = 20;
					auto limit = [&](double used, double available) { if (used > 0) room = std::min(room, available * .95 / used); };
					limit(-bounds.left, x);
					limit(-bounds.top, y);
					limit(bounds.right, width - x);
					limit(bounds.bottom, height - y);
					if (room > 1.3) return Continue(layout, setup.zoom * room, true);
				}
				layout->sizes.push_back({bounds.left / setup.zoom, bounds.top / setup.zoom, bounds.right / setup.zoom, bounds.bottom / setup.zoom});
				Continue(layout);
			}
			catch (agi::Exception const& e) {
				layout->request->Fail(e.GetMessage());
			}
		});
	});
}

void SetPerspective(std::shared_ptr<Request> const& request) {
	auto layout = std::make_shared<Layout>(request, Surface(*request), request->c->subsController->GetRevision());
	for (auto line : InScriptOrder(request->FindLines(*request->Get<std::vector<int>>("ids"))))
		layout->ids.push_back(line->Id);
	Continue(layout);
}
}

void AddPerspectiveTools(ToolMap& tools) {
	tools["set_perspective"] = SetPerspective;
}

}
