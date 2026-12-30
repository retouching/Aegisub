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

/// @file drawing.h
/// @brief Vector drawings, as in \p and \clip
/// @ingroup libaegisub

#pragma once

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace agi::ass {

struct Point {
	double x = 0, y = 0;

	bool operator==(Point const&) const = default;
	Point operator+(Point other) const { return {x + other.x, y + other.y}; }
	Point operator-(Point other) const { return {x - other.x, y - other.y}; }
	Point operator*(double factor) const { return {x * factor, y * factor}; }
};

struct Bounds {
	double left = 0, top = 0, right = 0, bottom = 0;

	bool operator==(Bounds const&) const = default;
};

class Drawing {
	struct Command {
		/// Letter of the command in ASS, such as m, l or b
		char type;
		std::vector<Point> points;
	};
	std::vector<Command> commands;

	void Add(char type, std::initializer_list<Point> points);
public:
	Drawing() = default;
	/// Read a drawing, as leniently as renderers do
	explicit Drawing(std::string_view text);

	bool Empty() const { return commands.empty(); }

	/// Is this a single rectangle whose sides are horizontal and vertical?
	bool IsRectangle() const;

	void Append(Drawing other) { commands.insert(commands.end(), other.commands.begin(), other.commands.end()); }

	void MoveTo(Point p) { Add('m', {p}); }
	void LineTo(Point p) { Add('l', {p}); }
	/// Add a cubic Bezier curve
	void CurveTo(Point control1, Point control2, Point end) { Add('b', {control1, control2, end}); }

	/// @param radius Radius of the corners
	void AddRectangle(double x, double y, double width, double height, double radius = 0);
	/// Add the ellipse which fits in a rectangle
	void AddEllipse(double x, double y, double width, double height);
	void AddPolygon(std::span<const Point> points);
	/// Add a smooth curve which goes through all the points
	/// @param closed Come back to the first point smoothly rather than in a straight line
	void AddCurve(std::span<const Point> points, bool closed = true);

	/// Move each point. The result is exact for affine transformations only,
	/// as others turn Bezier curves into something else.
	void Transform(std::function<Point (Point)> const& function);

	/// Split lines and curves into pieces, and add the lines which close shapes,
	/// so that the drawing can bend
	/// @param length Longest piece to leave
	void Subdivide(double length);

	/// Get the rectangle all points are in, control points included
	Bounds GetBounds() const;

	/// Get the drawing in the format of ASS
	std::string ToString() const;
};

/// Format a number for an override tag, without needless digits
std::string FormatNumber(double value, int decimals = 2);

}
