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

/// @file drawing.cpp
/// @see drawing.h
/// @ingroup libaegisub

#include "libaegisub/ass/drawing.h"

#include "libaegisub/util.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>

namespace agi::ass {

void Drawing::Add(char type, std::initializer_list<Point> points) {
	if (!commands.empty() && commands.back().type == type && type != 'm' && type != 'n')
		commands.back().points.insert(commands.back().points.end(), points);
	else
		commands.push_back({type, points});
}

Drawing::Drawing(std::string_view text) {
	constexpr std::string_view letters = "mnlbspc";
	std::optional<double> x;
	for (size_t i = 0; i < text.size(); ) {
		char c = text[i];
		if (letters.find(c) != std::string_view::npos) {
			commands.push_back({c, {}});
			x.reset();
			++i;
			continue;
		}

		auto end = std::min(text.find_first_not_of("+-.0123456789eE", i), text.size());
		double value;
		if (end == i || !util::try_parse(text.substr(i, end - i), &value)) {
			i = std::max(end, i + 1);
			continue;
		}
		i = end;

		if (commands.empty()) continue;
		if (x) {
			commands.back().points.push_back({*x, value});
			x.reset();
		}
		else
			x = value;
	}
	std::erase_if(commands, [](Command const& command) { return command.points.empty() && command.type != 'c'; });
}

bool Drawing::IsRectangle() const {
	if (commands.size() != 2 || commands[0].type != 'm' || commands[0].points.size() != 1 || commands[1].type != 'l')
		return false;
	auto const& p = commands[1].points;
	auto first = commands[0].points[0];
	// It may come back to the first point explicitly
	if (p.size() != 3 && !(p.size() == 4 && p[3] == first)) return false;
	return (first.y == p[0].y && p[0].x == p[1].x && p[1].y == p[2].y && p[2].x == first.x)
		|| (first.x == p[0].x && p[0].y == p[1].y && p[1].x == p[2].x && p[2].y == first.y);
}

void Drawing::AddRectangle(double x, double y, double width, double height, double radius) {
	radius = std::min({radius, width / 2, height / 2});
	double right = x + width, bottom = y + height;
	if (radius <= 0) {
		const Point corners[] = {{x, y}, {right, y}, {right, bottom}, {x, bottom}};
		return AddPolygon(corners);
	}

	// Distance between a corner and the control points
	double c = radius * (1 - 4. / 3. * (std::numbers::sqrt2 - 1));
	MoveTo({x + radius, y});
	LineTo({right - radius, y});
	CurveTo({right - c, y}, {right, y + c}, {right, y + radius});
	LineTo({right, bottom - radius});
	CurveTo({right, bottom - c}, {right - c, bottom}, {right - radius, bottom});
	LineTo({x + radius, bottom});
	CurveTo({x + c, bottom}, {x, bottom - c}, {x, bottom - radius});
	LineTo({x, y + radius});
	CurveTo({x, y + c}, {x + c, y}, {x + radius, y});
}

void Drawing::AddEllipse(double x, double y, double width, double height) {
	double rx = width / 2, ry = height / 2;
	Point center{x + rx, y + ry};
	double k = 4. / 3. * (std::numbers::sqrt2 - 1);
	auto at = [&](double dx, double dy) { return center + Point{dx * rx, dy * ry}; };
	MoveTo(at(0, -1));
	CurveTo(at(k, -1), at(1, -k), at(1, 0));
	CurveTo(at(1, k), at(k, 1), at(0, 1));
	CurveTo(at(-k, 1), at(-1, k), at(-1, 0));
	CurveTo(at(-1, -k), at(-k, -1), at(0, -1));
}

void Drawing::AddPolygon(std::span<const Point> points) {
	if (points.empty()) return;
	MoveTo(points[0]);
	for (auto p : points.subspan(1)) LineTo(p);
}

void Drawing::AddCurve(std::span<const Point> points, bool closed) {
	if (points.size() < 3) return AddPolygon(points);

	// Catmull-Rom spline: the tangent at each point is parallel to the line
	// between its neighbors
	int count = static_cast<int>(points.size());
	auto at = [&](int i) { return points[closed ? (i + count) % count : std::clamp(i, 0, count - 1)]; };
	MoveTo(points[0]);
	for (int i = 0; i < (closed ? count : count - 1); ++i) {
		CurveTo(
			at(i) + (at(i + 1) - at(i - 1)) * (1. / 6),
			at(i + 1) - (at(i + 2) - at(i)) * (1. / 6),
			at(i + 1));
	}
}

void Drawing::Transform(std::function<Point (Point)> const& function) {
	for (auto& command : commands)
		std::ranges::transform(command.points, command.points.begin(), function);
}

void Drawing::Subdivide(double length) {
	auto old = std::move(commands);
	commands.clear();
	Point start, current;
	auto pieces = [&](double distance) { return std::clamp(static_cast<int>(std::ceil(distance / length)), 1, 100); };
	auto distance = [](Point a, Point b) { return std::hypot(b.x - a.x, b.y - a.y); };
	auto line = [&](Point to) {
		int count = pieces(distance(current, to));
		auto from = current;
		for (int i = 1; i < count; ++i) LineTo(from + (to - from) * (static_cast<double>(i) / count));
		LineTo(to);
		current = to;
	};
	auto close = [&] {
		if (!commands.empty() && current != start) line(start);
	};

	for (auto const& command : old) {
		auto const& points = command.points;
		if (command.type == 'm' || command.type == 'n') {
			if (command.type == 'm') close();
			commands.push_back(command);
			start = current = points.back();
		}
		else if (command.type == 'l') {
			for (auto p : points) line(p);
		}
		else if (command.type == 'b' && points.size() % 3 == 0) {
			for (size_t i = 0; i < points.size(); i += 3) {
				std::array<Point, 4> curve{current, points[i], points[i + 1], points[i + 2]};
				int count = pieces(distance(curve[0], curve[1]) + distance(curve[1], curve[2]) + distance(curve[2], curve[3]));
				for (int left = count; left > 1; --left) {
					// De Casteljau's algorithm gives both parts of the curve
					auto between = [&](Point a, Point b) { return a + (b - a) * (1. / left); };
					auto a = between(curve[0], curve[1]), b = between(curve[1], curve[2]), c = between(curve[2], curve[3]);
					auto d = between(a, b), e = between(b, c), middle = between(d, e);
					CurveTo(a, d, middle);
					curve = {middle, e, c, curve[3]};
				}
				CurveTo(curve[1], curve[2], curve[3]);
				current = curve[3];
			}
		}
		else {
			commands.push_back(command);
			if (!points.empty()) current = points.back();
		}
	}
	// Clips and drawings are closed without it, but then with a straight line
	if (!commands.empty() && commands.back().type != 's' && commands.back().type != 'p' && commands.back().type != 'c') close();
}

Bounds Drawing::GetBounds() const {
	std::optional<Bounds> bounds;
	for (auto const& command : commands) {
		for (auto p : command.points) {
			if (!bounds) bounds = {p.x, p.y, p.x, p.y};
			bounds->left = std::min(bounds->left, p.x);
			bounds->top = std::min(bounds->top, p.y);
			bounds->right = std::max(bounds->right, p.x);
			bounds->bottom = std::max(bounds->bottom, p.y);
		}
	}
	return bounds.value_or(Bounds());
}

std::string Drawing::ToString() const {
	std::string str;
	for (auto const& command : commands) {
		if (!str.empty()) str += ' ';
		str += command.type;
		for (auto p : command.points) {
			str += ' ';
			str += FormatNumber(p.x);
			str += ' ';
			str += FormatNumber(p.y);
		}
	}
	return str;
}

std::string FormatNumber(double value, int decimals) {
	auto scale = std::pow(10, decimals);
	auto scaled = std::llround(std::abs(value) * scale);
	auto digits = std::to_string(scaled);
	if (static_cast<int>(digits.size()) <= decimals)
		digits.insert(0, decimals + 1 - digits.size(), '0');

	auto fraction = digits.substr(digits.size() - decimals);
	fraction.erase(fraction.find_last_not_of('0') + 1);
	auto str = digits.substr(0, digits.size() - decimals);
	if (!fraction.empty()) str += "." + fraction;
	return value < 0 && scaled ? "-" + str : str;
}

}
