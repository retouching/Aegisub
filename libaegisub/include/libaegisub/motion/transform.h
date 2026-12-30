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

/// @file transform.h
/// @brief Transformations of the plane
/// @ingroup libaegisub

#pragma once

#include <libaegisub/ass/drawing.h>

#include <array>
#include <optional>
#include <span>

namespace agi::motion {
using ass::Point;
using Quad = std::array<Point, 4>;

/// How the view of a flat surface changes between two pictures: a move, a
/// rotation, a change of scale, or in general a perspective transformation
struct Transform {
	/// 3x3 matrix, row by row, defined up to a factor
	std::array<double, 9> m{1, 0, 0, 0, 1, 0, 0, 0, 1};

	static Transform Translation(Point offset) { return {{1, 0, offset.x, 0, 1, offset.y, 0, 0, 1}}; }
	/// Scale and rotate around the origin, then move
	/// @param angle In radians, clockwise as y goes down
	static Transform Similarity(double scale, double angle, Point offset);
	/// Get the perspective transformation which maps four points to others
	/// @return Nothing if three points are aligned
	static std::optional<Transform> FromQuads(Quad const& from, Quad const& to);

	Point operator()(Point p) const {
		double w = m[6] * p.x + m[7] * p.y + m[8];
		return {(m[0] * p.x + m[1] * p.y + m[2]) / w, (m[3] * p.x + m[4] * p.y + m[5]) / w};
	}
	Quad operator()(Quad const& quad) const { return {(*this)(quad[0]), (*this)(quad[1]), (*this)(quad[2]), (*this)(quad[3])}; }

	/// Apply another transformation, then this one
	Transform operator*(Transform const& first) const;
	Transform Inverse() const;

	/// Get the linear part of the transformation around a point: how a small
	/// step along x and y from there moves
	/// @return dx/dx, dx/dy, dy/dx, dy/dy
	std::array<double, 4> Derivative(Point p) const;
	/// Get how many times larger things around a point become
	double Scale(Point p) const;
};

/// Solve a system of linear equations in place
/// @param a Square matrix, row by row
/// @param b Right-hand side, replaced with the solution
/// @return false if there is no single solution
bool Solve(std::span<double> a, std::span<double> b);

/// Get the area of a polygon, which is negative if it goes counterclockwise on
/// the screen
double Area(std::span<const Point> polygon);

/// Is a point inside of a polygon?
bool Contains(std::span<const Point> polygon, Point p);

/// Get the smallest upright rectangle which contains points
ass::Bounds GetBounds(std::span<const Point> points);

/// Get the corners of a rectangle, clockwise from the top left one
Quad Corners(ass::Bounds const& bounds);

/// Is this what a rectangle can look like, seen from the same side as another?
bool IsConvex(Quad const& quad, Quad const& other);

}
