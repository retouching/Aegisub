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

/// @file visual_tool_track.cpp
/// @brief Shows what is followed in the video and lets the user correct it
/// @ingroup visual_ts

#include "visual_tool_track.h"

#include "compat.h"
#include "format.h"
#include "gl_text.h"
#include "include/aegisub/context.h"
#include "video_display.h"

#include <libaegisub/color.h>

#include <algorithm>
#include <chrono>
#include <cmath>

using namespace agi::motion;
using Object = TrackController::Object;
using Kind = TrackController::Kind;

namespace {
/// Index of the handle which moves a whole region, after those of the corners
constexpr size_t Center = 4;

Quad GetCorners(Object const& object) {
	auto const& points = object.settings.points;
	if (points.size() == 4) return {points[0], points[1], points[2], points[3]};
	return Corners(GetBounds(points));
}

Point GetCenter(Object const& object) {
	auto bounds = GetBounds(object.settings.points);
	return {(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
}

double Cross(Point a, Point b) { return a.x * b.y - a.y * b.x; }

/// Green where it is reliable, yellow where it is less so and red where it is
/// guessed
wxColour GetColor(Track::Position const& position) {
	if (position.source == Track::Source::Guessed) return {255, 40, 40};
	if (position.IsWeak()) return {255, 220, 0};
	return {0, 255, 80};
}
}

VisualToolTrack::VisualToolTrack(VideoDisplay *parent, agi::Context *context)
: VisualTool<TrackHandle>(parent, context)
, gl_text(std::make_unique<OpenGLText>())
{
	timer.Bind(wxEVT_TIMER, [=, this](wxTimerEvent&) {
		Update();
		parent->Render();
	});
	connections.push_back(c->trackController->AddChangeListener([this](int) {
		if (!timer.IsRunning()) timer.StartOnce(update_delay);
	}));
	Update();
}

VisualToolTrack::~VisualToolTrack() = default;

Object *VisualToolTrack::GetObject() {
	auto object = c->trackController->Shown();
	return object && object->id == id && !positions.empty() ? object : nullptr;
}

void VisualToolTrack::Update() {
	using namespace std::chrono;
	auto begin = steady_clock::now();
	auto object = c->trackController->Shown();
	if (!object || object->id != id) {
		StopDragging();
		sel_features.clear();
		active_feature = nullptr;
		features.clear();
	}
	id = object ? object->id : 0;
	positions.clear();
	if (object) positions = object->Positions();

	// Most of the time is for the rest, however long this takes
	auto elapsed = duration_cast<milliseconds>(steady_clock::now() - begin).count();
	update_delay = std::max(50, static_cast<int>(elapsed) * 5);
}

Vector2D VisualToolTrack::ToCanvas(Object const& object, Point p) const {
	return Vector2D(p.x, p.y) * video_size / Vector2D(object.video_width, object.video_height) + video_pos;
}

Point VisualToolTrack::ToVideo(Object const& object, Vector2D p) const {
	auto video = (p - video_pos) * Vector2D(object.video_width, object.video_height) / video_size;
	return {video.X(), video.Y()};
}

void VisualToolTrack::PlaceHandles(Object const& object, std::vector<Transform> const& transforms) {
	bool region = object.settings.kind == Kind::Region;
	size_t count = region ? Center + 1 : object.settings.points.size();
	while (features.size() < count) {
		auto handle = std::make_unique<TrackHandle>();
		handle->index = features.size();
		handle->type = region && handle->index == Center ? DRAG_BIG_SQUARE : DRAG_SMALL_CIRCLE;
		// The center is in the way when the region is small
		handle->layer = handle->index == Center ? 0 : 1;
		features.push_back(*handle.release());
	}

	for (auto& handle : features) {
		if (transforms.empty())
			handle.pos = Vector2D();
		else if (region)
			handle.pos = ToCanvas(object, transforms[0](handle.index == Center ? GetCenter(object) : GetCorners(object)[handle.index]));
		else
			handle.pos = ToCanvas(object, transforms[handle.index](object.settings.points[handle.index]));
	}
}

void VisualToolTrack::StopDragging() {
	moved.clear();
	if (!dragging) return;
	dragging = false;
	if (parent->HasCapture()) parent->ReleaseMouse();
}

bool VisualToolTrack::InitializeDrag(TrackHandle *feature) {
	auto object = GetObject();
	if (!object) return false;

	// All of the region moves, whichever handle is used
	if (object->settings.kind == Kind::Region) sel_features = {feature};
	start.clear();
	for (auto const& each : positions) start.push_back(each.at(GetNearestFrame()).transform);
	return true;
}

Transform VisualToolTrack::Drag(Object const& object, size_t handle, Point to) const {
	auto const& from = start[0];
	auto corners = GetCorners(object);
	auto middle = from(GetCenter(object)), before = handle == Center ? middle : from(corners[handle]);
	auto model = object.settings.model;
	if (handle == Center || model == Model::Position)
		return Transform::Translation(to - before) * from;

	if (model == Model::Affine || model == Model::Perspective) {
		auto quad = from(corners);
		quad[handle] = to;
		if (model == Model::Affine) {
			// The opposite corner stays where it is
			quad[(handle + 1) % 4] = quad[(handle + 1) % 4] + (to - before) * .5;
			quad[(handle + 3) % 4] = quad[(handle + 3) % 4] + (to - before) * .5;
		}
		if (!IsConvex(quad, from(corners))) return moved[0];
		auto transform = model == Model::Perspective
			? Transform::FromQuads(corners, quad)
			: Fit({corners.begin(), corners.end()}, {quad.begin(), quad.end()}, model);
		return transform.value_or(moved[0]);
	}

	// Turn around the center
	auto a = before - middle, b = to - middle;
	double scale = model == Model::PositionRotation ? 1 : std::hypot(b.x, b.y) / std::hypot(a.x, a.y);
	double angle = model == Model::PositionScale ? 0 : std::atan2(Cross(a, b), a.x * b.x + a.y * b.y);
	if (!(scale > .02)) return moved[0];
	return Transform::Similarity(scale, angle, middle) * Transform::Translation(middle * -1) * from;
}

void VisualToolTrack::UpdateDrag(TrackHandle *feature) {
	auto object = GetObject();
	if (!object) return StopDragging();
	if (moved.empty()) {
		if (!feature->HasMoved()) return;
		moved = start;
	}

	auto to = ToVideo(*object, feature->pos);
	if (object->settings.kind == Kind::Region)
		moved[0] = Drag(*object, feature->index, to);
	else
		moved[feature->index] = Transform::Translation(to - object->settings.points[feature->index]);
}

void VisualToolTrack::OnMouseEvent(wxMouseEvent &event) {
	// It may have been interrupted, by a change of the script for instance
	if (!dragging) {
		moved.clear();
		if (parent->HasCapture()) parent->ReleaseMouse();
	}

	// Lines have nothing to do with this, so clicking next to the handles
	// shouldn't change which ones are selected
	Vector2D where = event.GetPosition();
	if (event.LeftDown() && std::ranges::none_of(features, [&](auto const& handle) { return handle.IsMouseOver(where); })) {
		sel_features.clear();
		return parent->Render();
	}

	bool was_dragging = dragging;
	VisualTool<TrackHandle>::OnMouseEvent(event);
	if (!was_dragging || dragging || moved.empty()) return;

	if (auto object = GetObject()) {
		c->trackController->Correct(object->id, frame_number, moved);
		Update();
	}
	moved.clear();
	parent->Render();
}

void VisualToolTrack::DrawPath(Object const& object) {
	// How many frames to show before and after
	int reach = object.settings.kind == Kind::Region ? 120 : 24;
	int first = frame_number - reach, last = frame_number + reach;

	std::vector<float> lines, colors;
	std::vector<Vector2D> given;
	auto add = [&](Vector2D p, wxColour color, int frame) {
		lines.insert(lines.end(), {p.X(), p.Y()});
		float alpha = .9f * (1.f - static_cast<float>(std::abs(frame - frame_number)) / (reach + 1));
		colors.insert(colors.end(), {color.Red() / 255.f, color.Green() / 255.f, color.Blue() / 255.f, alpha});
	};
	for (size_t i = 0; i < positions.size(); ++i) {
		auto center = object.settings.kind == Kind::Region ? GetCenter(object) : object.settings.points[i];
		auto const& anchors = object.tracks[i].anchors;
		std::optional<Vector2D> previous;
		for (auto it = positions[i].lower_bound(first); it != positions[i].end() && it->first <= last; ++it) {
			auto const& [frame, position] = *it;
			auto p = ToCanvas(object, position.transform(center));
			if (previous) {
				add(*previous, GetColor(position), frame);
				add(p, GetColor(position), frame);
			}
			previous = p;
			if (anchors.contains(frame) && frame != frame_number) given.push_back(p);
		}
	}
	if (lines.empty()) return;

	gl.SetLineColour(*wxBLACK, .4f, 4);
	gl.DrawLines(2, lines);
	gl.SetLineColour(*wxWHITE, 1.f, 2);
	gl.DrawLines(2, lines, 4, colors);

	gl.SetLineColour(*wxBLACK, 1.f, 1);
	gl.SetFillColour(*wxWHITE, .99f);
	for (auto p : given) gl.DrawCircle(p, 3);
}

void VisualToolTrack::DrawPolygon(Object const& object, std::vector<Point> const& points, Transform const& transform, wxColour color, int width) {
	std::vector<float> lines;
	for (size_t i = 0; i < points.size(); ++i) {
		for (auto p : {points[i], points[(i + 1) % points.size()]}) {
			auto canvas = ToCanvas(object, transform(p));
			lines.insert(lines.end(), {canvas.X(), canvas.Y()});
		}
	}
	gl.SetLineColour(*wxBLACK, .6f, width + 2);
	gl.DrawLines(2, lines);
	gl.SetLineColour(color, 1.f, width);
	gl.DrawLines(2, lines);
}

void VisualToolTrack::DrawStatus(Object const& object, bool known) {
	auto const& set = object.settings;
	auto name = set.name.empty() ? fmt_tl("Track %d", object.id) : to_wx(set.name);
	if (object.Running())
		name += fmt_tl(": %d of %d frames", object.done, object.total);

	wxString status;
	if (frame_number < set.first_frame || frame_number > set.last_frame)
		status = fmt_tl("Followed from frame %d to %d", set.first_frame, set.last_frame);
	else if (!moved.empty())
		status = set.by_hand ? _("Release to put it here") : _("Release to follow it from here");
	else if (!known)
		status = object.Running() ? _("Not there yet") : _("Lost. Move it to where it is.");
	else {
		double confidence = 1;
		bool guessed = false;
		for (auto const& each : positions) {
			auto const& position = each.at(frame_number);
			confidence = std::min(confidence, position.confidence);
			guessed = guessed || position.source == Track::Source::Guessed;
		}
		if (guessed)
			status = _("Hidden, guessed");
		else if (object.tracks[0].anchors.contains(frame_number))
			status = _("Given in this frame");
		else if (set.by_hand)
			status = _("Between two given positions");
		else
			status = fmt_tl("Confidence: %d%%", static_cast<int>(std::lround(confidence * 100)));
	}

	gl_text->SetFont("Verdana", 12, true, false);
	gl_text->SetColour(agi::Color(255, 255, 255, 255));
	int x = std::max(0.f, video_pos.X()) + 8, y = std::max(0.f, video_pos.Y()) + 6;
	for (auto const& line : {name, status}) {
		auto text = from_wx(line);
		int width, height;
		gl_text->GetExtent(text, width, height);
		gl_text->Print(text, x, y);
		y += height + 2;
	}
}

int VisualToolTrack::GetNearestFrame() const {
	auto const& known = positions[0];
	auto it = known.lower_bound(frame_number);
	if (it == known.end() || (it != known.begin() && it->first != frame_number && frame_number - std::prev(it)->first < it->first - frame_number))
		--it;
	return it->first;
}

void VisualToolTrack::Draw() {
	auto object = GetObject();
	if (!object) return;

	auto const& set = object->settings;
	int nearest = GetNearestFrame();
	bool known = nearest == frame_number;
	DrawPath(*object);

	std::vector<Transform> transforms = moved;
	// Where it is lost, it can be moved from where it was found last
	bool shown = known || (frame_number >= set.first_frame && frame_number <= set.last_frame && !object->Running());
	if (transforms.empty() && shown) {
		for (auto const& each : positions) transforms.push_back(each.at(nearest).transform);
	}
	PlaceHandles(*object, transforms);

	auto get_color = [&](size_t i) -> wxColour {
		if (!moved.empty()) return *wxWHITE;
		if (!known) return {170, 170, 170};
		return GetColor(positions[i].at(frame_number));
	};
	if (!transforms.empty()) {
		if (set.kind == Kind::Region) {
			DrawPolygon(*object, set.points, transforms[0], get_color(0), 2);
			for (auto const& hole : set.holes) DrawPolygon(*object, hole, transforms[0], get_color(0), 1);
		}
		else if (set.by_hand && set.points.size() > 2) {
			auto points = set.points;
			for (size_t i = 0; i < points.size(); ++i) points[i] = transforms[i](points[i]);
			DrawPolygon(*object, points, Transform(), get_color(0), 2);
		}
		for (auto& handle : features) {
			auto color = get_color(set.kind == Kind::Region ? 0 : handle.index);
			bool active = &handle == active_feature || (set.kind == Kind::Points && sel_features.contains(&handle));
			gl.SetLineColour(*wxBLACK, .6f, 3);
			gl.SetFillColour(*wxBLACK, 0.f);
			handle.Draw(gl);
			gl.SetLineColour(color, 1.f, 1);
			gl.SetFillColour(active ? to_wx(highlight_color_secondary_opt->GetColor()) : color, active ? .8f : .3f);
			handle.Draw(gl);
		}
	}
	DrawStatus(*object, known);
}
