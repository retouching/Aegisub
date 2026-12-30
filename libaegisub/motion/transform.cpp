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

/// @file transform.cpp
/// @see transform.h
/// @ingroup libaegisub

#include "libaegisub/motion/transform.h"

#include <algorithm>
#include <cmath>

namespace agi::motion {

Transform Transform::Similarity(double scale, double angle, Point offset) {
	double c = scale * std::cos(angle), s = scale * std::sin(angle);
	return {{c, -s, offset.x, s, c, offset.y, 0, 0, 1}};
}

std::optional<Transform> Transform::FromQuads(Quad const& from, Quad const& to) {
	std::array<double, 64> a{};
	std::array<double, 8> b{};
	for (size_t i = 0; i < 4; ++i) {
		auto [x, y] = from[i];
		auto [u, v] = to[i];
		const std::array<double, 8> rows[] = {
			{x, y, 1, 0, 0, 0, -u * x, -u * y},
			{0, 0, 0, x, y, 1, -v * x, -v * y},
		};
		std::ranges::copy(rows[0], a.begin() + i * 16);
		std::ranges::copy(rows[1], a.begin() + i * 16 + 8);
		b[i * 2] = u;
		b[i * 2 + 1] = v;
	}
	if (!Solve(a, b)) return {};
	Transform transform;
	std::ranges::copy(b, transform.m.begin());
	return transform;
}

Transform Transform::operator*(Transform const& first) const {
	Transform ret;
	for (int row = 0; row < 3; ++row) {
		for (int col = 0; col < 3; ++col)
			ret.m[row * 3 + col] = m[row * 3] * first.m[col] + m[row * 3 + 1] * first.m[3 + col] + m[row * 3 + 2] * first.m[6 + col];
	}
	for (auto& value : ret.m) value /= ret.m[8];
	return ret;
}

Transform Transform::Inverse() const {
	auto minor = [&](int a, int b, int c, int d) { return m[a] * m[d] - m[b] * m[c]; };
	Transform ret{{
		minor(4, 5, 7, 8), -minor(1, 2, 7, 8), minor(1, 2, 4, 5),
		-minor(3, 5, 6, 8), minor(0, 2, 6, 8), -minor(0, 2, 3, 5),
		minor(3, 4, 6, 7), -minor(0, 1, 6, 7), minor(0, 1, 3, 4),
	}};
	for (auto& value : ret.m) value /= ret.m[8];
	return ret;
}

std::array<double, 4> Transform::Derivative(Point p) const {
	double w = m[6] * p.x + m[7] * p.y + m[8];
	auto [x, y] = (*this)(p);
	return {(m[0] - x * m[6]) / w, (m[1] - x * m[7]) / w, (m[3] - y * m[6]) / w, (m[4] - y * m[7]) / w};
}

double Transform::Scale(Point p) const {
	auto d = Derivative(p);
	return std::sqrt(std::abs(d[0] * d[3] - d[1] * d[2]));
}

bool Solve(std::span<double> a, std::span<double> b) {
	size_t n = b.size();
	for (size_t col = 0; col < n; ++col) {
		size_t pivot = col;
		for (size_t row = col + 1; row < n; ++row) {
			if (std::abs(a[row * n + col]) > std::abs(a[pivot * n + col])) pivot = row;
		}
		if (!(std::abs(a[pivot * n + col]) > 1e-12)) return false;
		if (pivot != col) {
			std::swap_ranges(&a[pivot * n], &a[pivot * n] + n, &a[col * n]);
			std::swap(b[pivot], b[col]);
		}
		for (size_t row = 0; row < n; ++row) {
			double factor = a[row * n + col] / a[col * n + col];
			if (row == col || factor == 0) continue;
			for (size_t i = col; i < n; ++i) a[row * n + i] -= factor * a[col * n + i];
			b[row] -= factor * b[col];
		}
	}
	for (size_t i = 0; i < n; ++i) b[i] /= a[i * n + i];
	return true;
}

double Area(std::span<const Point> polygon) {
	double area = 0;
	for (size_t i = 0; i < polygon.size(); ++i) {
		auto p = polygon[i], q = polygon[(i + 1) % polygon.size()];
		area += p.x * q.y - q.x * p.y;
	}
	return area / 2;
}

bool Contains(std::span<const Point> polygon, Point p) {
	bool inside = false;
	for (size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
		auto a = polygon[i], b = polygon[j];
		if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
			inside = !inside;
	}
	return inside;
}

ass::Bounds GetBounds(std::span<const Point> points) {
	ass::Bounds bounds{points[0].x, points[0].y, points[0].x, points[0].y};
	for (auto p : points) {
		bounds.left = std::min(bounds.left, p.x);
		bounds.top = std::min(bounds.top, p.y);
		bounds.right = std::max(bounds.right, p.x);
		bounds.bottom = std::max(bounds.bottom, p.y);
	}
	return bounds;
}

Quad Corners(ass::Bounds const& bounds) {
	return {{{bounds.left, bounds.top}, {bounds.right, bounds.top}, {bounds.right, bounds.bottom}, {bounds.left, bounds.bottom}}};
}

bool IsConvex(Quad const& quad, Quad const& other) {
	double side = Area(other);
	for (size_t i = 0; i < 4; ++i) {
		auto a = quad[(i + 1) % 4] - quad[i], b = quad[(i + 2) % 4] - quad[(i + 1) % 4];
		if ((a.x * b.y - a.y * b.x) * side <= 0) return false;
	}
	return true;
}

}
