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

/// @file projection.cpp
/// @see projection.h
/// @ingroup libaegisub

#include "libaegisub/motion/projection.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace agi::motion {
namespace {
constexpr double Degree = std::numbers::pi / 180;

using Vector = std::array<double, 3>;

double Dot(Vector const& a, Vector const& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
}

Transform Projection::ToTransform(double distance, double top) const {
	double cx = std::cos(rotation_x * Degree), sx = std::sin(rotation_x * Degree);
	double cy = std::cos(rotation_y * Degree), sy = std::sin(rotation_y * Degree);
	double cz = std::cos(rotation_z * Degree), sz = std::sin(rotation_z * Degree);

	// Where the axes of the plane point to in space, once rotated around the
	// z axis, then x, then y
	Vector x{cz * cy - sz * sx * sy, -sz * cx, cz * sy + sz * sx * cy};
	Vector y{sz * cy + cz * sx * sy, cz * cx, sz * sy - cz * sx * cy};

	// The position is relative to the origin before the rotation
	auto offset = position - origin - Point{shear_x * top * scale_x, 0};
	Vector u, v, start;
	for (size_t i = 0; i < 3; ++i) {
		u[i] = scale_x * x[i] + shear_y * scale_y * y[i];
		v[i] = scale_x * shear_x * x[i] + scale_y * y[i];
		start[i] = offset.x * x[i] + offset.y * y[i];
	}

	Transform ret;
	double depth = distance + start[2];
	ret.m = {
		distance * u[0] + origin.x * u[2], distance * v[0] + origin.x * v[2], distance * start[0] + origin.x * depth,
		distance * u[1] + origin.y * u[2], distance * v[1] + origin.y * v[2], distance * start[1] + origin.y * depth,
		u[2], v[2], depth
	};
	for (auto& value : ret.m) value /= depth;
	return ret;
}

std::optional<Projection> Projection::FromTransform(Transform const& transform, double distance, double top) {
	auto const& m = transform.m;
	if (!(std::abs(m[8]) > 1e-9)) return {};

	// With the origin at the position of the line, the columns of the matrix are
	// the axes of the plane in space
	Projection ret;
	ret.origin = transform(Point{0, 0});
	Vector u{(m[0] - ret.origin.x * m[6]) / m[8], (m[3] - ret.origin.y * m[6]) / m[8], distance * m[6] / m[8]};
	Vector v{(m[1] - ret.origin.x * m[7]) / m[8], (m[4] - ret.origin.y * m[7]) / m[8], distance * m[7] / m[8]};

	ret.scale_x = std::sqrt(Dot(u, u));
	if (!(ret.scale_x > 1e-9)) return {};
	Vector x{u[0] / ret.scale_x, u[1] / ret.scale_x, u[2] / ret.scale_x};

	// What isn't at a right angle is the shear
	double along = Dot(x, v);
	Vector y{v[0] - along * x[0], v[1] - along * x[1], v[2] - along * x[2]};
	ret.scale_y = std::sqrt(Dot(y, y));
	if (!(ret.scale_y > 1e-9)) return {};
	for (auto& value : y) value /= ret.scale_y;
	ret.shear_x = along / ret.scale_x;
	ret.position = ret.origin + Point{ret.shear_x * top * ret.scale_x, 0};

	Vector z{x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
	ret.rotation_x = std::asin(std::clamp(z[1], -1., 1.)) / Degree;
	ret.rotation_y = std::atan2(-z[0], z[2]) / Degree;
	ret.rotation_z = std::atan2(-x[1], y[1]) / Degree;
	return ret;
}

}
