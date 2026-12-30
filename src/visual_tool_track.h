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

/// @file visual_tool_track.h
/// @see visual_tool_track.cpp
/// @ingroup visual_ts

#pragma once

#include "visual_feature.h"
#include "visual_tool.h"

#include "track_controller.h"

#include <wx/timer.h>

class OpenGLText;

/// Something to drag to tell where an object really is
struct TrackHandle final : public VisualDraggableFeature {
	/// Which point it is. For a region, these are its corners then its center.
	size_t index = 0;
};

/// Shows what TrackController follows, and lets the user correct it
class VisualToolTrack final : public VisualTool<TrackHandle> {
	using Point = agi::motion::Point;
	using Transform = agi::motion::Transform;
	using Position = agi::motion::Track::Position;

	std::unique_ptr<OpenGLText> gl_text;

	/// Object for which everything below is
	int id = 0;
	/// Where it is in each frame. These are the same for all points.
	std::vector<std::map<int, Position>> positions;

	/// Where it was at the beginning of a drag, and is now
	std::vector<Transform> start, moved;

	/// Used not to update everything for each new frame
	wxTimer timer;
	int update_delay = 0;

	TrackController::Object *GetObject();
	void Update();
	/// Get the frame where the position is known which is the closest to the
	/// current one
	int GetNearestFrame() const;
	void PlaceHandles(TrackController::Object const& object, std::vector<Transform> const& transforms);
	void StopDragging();
	/// Get where a region goes when one of its handles is dragged
	Transform Drag(TrackController::Object const& object, size_t handle, Point to) const;

	Vector2D ToCanvas(TrackController::Object const& object, Point p) const;
	Point ToVideo(TrackController::Object const& object, Vector2D p) const;

	void DrawPath(TrackController::Object const& object);
	void DrawPolygon(TrackController::Object const& object, std::vector<Point> const& points, Transform const& transform, wxColour color, int width);
	void DrawStatus(TrackController::Object const& object, bool known);

	void OnFrameChanged() override { StopDragging(); }
	bool InitializeDrag(TrackHandle *feature) override;
	void UpdateDrag(TrackHandle *feature) override;
	/// This doesn't change the subtitles
	void Commit(wxString) override { }

	void Draw() override;
	void OnMouseEvent(wxMouseEvent &event) override;
public:
	VisualToolTrack(VideoDisplay *parent, agi::Context *context);
	~VisualToolTrack();
};
