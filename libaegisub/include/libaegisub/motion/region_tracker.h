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

/// @file region_tracker.h
/// @brief Find a region of a picture in other pictures
/// @ingroup libaegisub

#pragma once

#include <libaegisub/motion/transform.h>

#include <cstddef>
#include <memory>
#include <vector>

namespace agi::motion {

/// A BGRA picture, owned by someone else
struct Picture {
	/// First pixel of the top row
	const unsigned char *data;
	/// Bytes from a row to the one below, negative if they are stored from
	/// bottom to top
	std::ptrdiff_t pitch;
	int width, height;
};

/// How a region can change between pictures
enum class Model {
	Position,
	PositionScale,
	PositionRotation,
	/// Position, scale and rotation
	Similarity,
	/// Also stretch and shear
	Affine,
	/// A flat surface seen in perspective
	Perspective,
};

/// Positions are in pixels of the pictures, whose left and top borders are at 0.
/// The center of the first pixel is at (0.5, 0.5).
class RegionTracker {
	struct Impl;
	std::shared_ptr<const Impl> impl;

public:
	struct Match {
		/// From the reference to the other picture
		Transform transform;
		/// How much both look the same, from 0 to 1
		double confidence = 0;
		/// Part of the region which looks as expected, from 0 to 1. Less than
		/// that when something is in front of it.
		double visible = 0;
		/// Standard deviation of the position of the outline, in pixels
		double error = 0;
	};

	/// @param reference Picture to take the region from
	/// @param outline Polygon around the region
	/// @param holes Parts of the region to ignore
	RegionTracker(Picture const& reference, std::vector<Point> outline, std::vector<std::vector<Point>> const& holes, Model model);

	std::vector<Point> const& Outline() const;

	/// Get how well the position of the region can be known, as in
	/// Match::error. It is infinite for a uniform region, and large when it has
	/// nothing but edges in the same direction.
	double Precision() const;

	/// Find the region in a picture
	/// @param guess Where it should be
	/// @param search How far from there it can be, in pixels
	Match Track(Picture const& picture, Transform const& guess, double search) const;
};

}
