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

/// @file projection.h
/// @brief What override tags do to the plane a line is in
/// @ingroup libaegisub

#pragma once

#include <libaegisub/motion/transform.h>

#include <optional>

namespace agi::motion {

/// Values of the tags which place a line on the screen. All lengths are in the
/// same unit, both horizontally and vertically.
///
/// The plane of the line has its origin at the position of the line. A point
/// of it is scaled, sheared, rotated in space around the origin of the line,
/// and seen from a camera.
struct Projection {
	/// \pos and \org
	Point position, origin;
	/// \frx, \fry and \frz, in degrees
	double rotation_x = 0, rotation_y = 0, rotation_z = 0;
	/// \fscx and \fscy, for which 1 is the original size
	double scale_x = 1, scale_y = 1;
	/// \fax and \fay
	double shear_x = 0, shear_y = 0;

	/// Distance of the camera for a script whose layout resolution is as high
	/// as its resolution. It is multiplied with the ratio otherwise.
	static constexpr double CameraDistance = 312.5;

	/// Get where the points of the line's plane are on the screen
	/// @param distance Distance of the camera
	/// @param top Vertical position of the top of the line in its plane, which
	/// is what \fax doesn't move. It depends on the alignment.
	Transform ToTransform(double distance, double top) const;

	/// Get tags which have the same effect as a transformation. There are
	/// always some, unless the position of the line is behind the camera.
	static std::optional<Projection> FromTransform(Transform const& transform, double distance, double top);
};

}
