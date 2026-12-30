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

/// @file line_follower.h
/// @see line_follower.cpp
/// @ingroup visual_ts

#pragma once

#include <libaegisub/motion/track.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class AssDialogue;
namespace agi { struct Context; }

/// Makes lines move with something in the video
namespace line_follower {

struct Motion {
	/// How the picture has changed in each frame since the one in which the line
	/// is at the right place, in pixels of the video. The line is only shown in
	/// these frames.
	std::map<int, agi::motion::Transform> transforms;
	/// The same for things which bend. Only drawings and clips can.
	std::map<int, agi::motion::Deformation> deformations;
};

/// Shapes which hide a part of the line, or outside of which it is hidden
struct Mask {
	bool inside = false;
	/// Polygons in each frame, in pixels of the video. All of the line can be
	/// seen in the others.
	std::map<int, std::vector<std::vector<agi::motion::Point>>> polygons;
};

struct Options {
	/// Change the size of borders and shadows, and the strength of the blur
	bool scale_borders = true;
	bool move_clip = true;
	/// Move each point of drawings, rather than setting rotations and such
	bool bend = false;
	/// Use \move, and \t for the size and the rotation, where these go straight on
	bool use_move = true;
	/// Make text which is quicker to draw for renderers which start again each
	/// time its size changes: keep the size for some frames, and join words
	bool light = false;
	/// How far off it can then be, in the script's coordinates
	double tolerance = .1;
	/// Takes the place of the clip of the line
	std::optional<Mask> mask = std::nullopt;
};

struct Result {
	std::vector<std::unique_ptr<AssDialogue>> lines;
	/// What can't be done well, for the user
	std::vector<std::string> notes;
};

/// Make copies of a line which follow a motion. There are as few of them as
/// possible, and none for the frames in which it is outside of the video.
Result Follow(agi::Context *c, AssDialogue const& line, Motion const& motion, Options const& options);

/// Get the text which a line needs to look as if the picture had changed. What
/// moves or changes its shape stays as it is when the line starts.
/// @param transform How the picture changes, in pixels of the video
std::string Place(agi::Context *c, AssDialogue const& line, agi::motion::Transform const& transform);

}
