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

/// @file region_tracker.cpp
/// @see region_tracker.h
/// @ingroup libaegisub

#include "libaegisub/motion/region_tracker.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

// The region is found by aligning it with the picture: starting from a guess,
// the differences between both tell how to move it to reduce them, as the
// gradients of the reference tell what a small move would change (this is the
// inverse compositional variant of the Lucas-Kanade algorithm). It is done on
// smaller versions of the pictures first, to cope with larger moves.

namespace agi::motion {
namespace {
/// Noise to expect in the pixels, from 0 to 255
constexpr double Noise = 1.5;
/// Size a region must have at least in the smallest version of the picture
constexpr double SmallestSize = 12;
constexpr int MaxLevels = 6;
constexpr size_t MaxSamples = 12000;
/// The region is divided in this many rows and columns, to find which ones
/// are hidden by something else
constexpr int Cells = 10;
/// How much a region usually turns and changes compared to what is expected.
/// This only matters when the picture doesn't tell anything about it.
constexpr double UsualChange = .1;

/// What to multiply the blue, green and red channels with
using Weights = std::array<float, 3>;

/// A grayscale picture and smaller versions of it, each half as large
class Pyramid {
	struct Level {
		int x, y, width, height;
		std::vector<float> pixels;
	};
	std::vector<Level> levels;

	static Level Halve(Level const& from) {
		Level to{from.x / 2, from.y / 2, from.width / 2, from.height / 2, {}};
		to.pixels.resize(static_cast<size_t>(to.width) * to.height);

		// Smooth before dropping pixels, such that the center of the ones
		// which are kept is between two of the original ones
		constexpr float kernel[] = {.125f, .375f, .375f, .125f};
		std::vector<float> rows(static_cast<size_t>(to.width) * from.height);
		for (int y = 0; y < from.height; ++y) {
			auto in = &from.pixels[static_cast<size_t>(y) * from.width];
			for (int x = 0; x < to.width; ++x) {
				float sum = 0;
				for (int i = 0; i < 4; ++i)
					sum += kernel[i] * in[std::clamp(2 * x - 1 + i, 0, from.width - 1)];
				rows[static_cast<size_t>(y) * to.width + x] = sum;
			}
		}
		for (int y = 0; y < to.height; ++y) {
			auto out = &to.pixels[static_cast<size_t>(y) * to.width];
			std::fill_n(out, to.width, 0.f);
			for (int i = 0; i < 4; ++i) {
				auto in = &rows[static_cast<size_t>(std::clamp(2 * y - 1 + i, 0, from.height - 1)) * to.width];
				for (int x = 0; x < to.width; ++x) out[x] += kernel[i] * in[x];
			}
		}
		return to;
	}

	/// Smooth slightly, as noise and hard edges make the gradients unreliable
	static void Smooth(Level& level) {
		int width = level.width, height = level.height;
		std::vector<float> rows(level.pixels.size());
		for (int y = 0; y < height; ++y) {
			auto in = &level.pixels[static_cast<size_t>(y) * width];
			auto out = &rows[static_cast<size_t>(y) * width];
			for (int x = 0; x < width; ++x)
				out[x] = .25f * in[std::max(x - 1, 0)] + .5f * in[x] + .25f * in[std::min(x + 1, width - 1)];
		}
		for (int y = 0; y < height; ++y) {
			auto above = &rows[static_cast<size_t>(std::max(y - 1, 0)) * width];
			auto here = &rows[static_cast<size_t>(y) * width];
			auto below = &rows[static_cast<size_t>(std::min(y + 1, height - 1)) * width];
			auto out = &level.pixels[static_cast<size_t>(y) * width];
			for (int x = 0; x < width; ++x) out[x] = .25f * above[x] + .5f * here[x] + .25f * below[x];
		}
	}

public:
	/// @param area Part of the picture which is needed
	Pyramid(Picture const& picture, Weights const& weights, ass::Bounds const& area, int count) {
		// Have the pixels of all levels start at a multiple of two
		int step = 1 << (count - 1);
		auto limit = [&](double value, int size) { return static_cast<int>(std::clamp<double>(value, 0, size)); };
		int left = limit(area.left, picture.width) / step * step;
		int top = limit(area.top, picture.height) / step * step;
		int right = std::min(picture.width, (limit(area.right, picture.width) / step + 1) * step);
		int bottom = std::min(picture.height, (limit(area.bottom, picture.height) / step + 1) * step);

		Level first{left, top, std::max(right - left, 0), std::max(bottom - top, 0), {}};
		first.pixels.reserve(static_cast<size_t>(first.width) * first.height);
		for (int y = top; y < bottom; ++y) {
			auto pixel = picture.data + y * picture.pitch + left * 4;
			for (int x = left; x < right; ++x, pixel += 4)
				first.pixels.push_back(weights[0] * pixel[0] + weights[1] * pixel[1] + weights[2] * pixel[2]);
		}
		Smooth(first);

		levels.push_back(std::move(first));
		while (static_cast<int>(levels.size()) < count && std::min(levels.back().width, levels.back().height) >= 8)
			levels.push_back(Halve(levels.back()));
	}

	int Count() const { return static_cast<int>(levels.size()); }

	/// Get the value at a position between two levels
	bool Get(float level, Point p, float& value) const {
		int index = static_cast<int>(level);
		float part = level - index;
		if (part < .05f) return Get(index, p, value);
		if (part > .95f) return Get(index + 1, p, value);
		float larger;
		if (!Get(index, p, value) || !Get(index + 1, p, larger)) return false;
		value += part * (larger - value);
		return true;
	}

	/// Get the value at a position, in pixels of the original picture
	/// @return false if this is outside of the picture
	bool Get(int index, Point p, float& value) const {
		auto const& level = levels[index];
		double factor = 1. / (1 << index);
		double x = p.x * factor - .5 - level.x, y = p.y * factor - .5 - level.y;
		// This is also false for NaN
		if (!(x >= 0 && y >= 0 && x < level.width - 1 && y < level.height - 1)) return false;

		int column = static_cast<int>(x), row = static_cast<int>(y);
		auto fx = static_cast<float>(x - column), fy = static_cast<float>(y - row);
		auto above = &level.pixels[static_cast<size_t>(row) * level.width + column];
		auto below = above + level.width;
		value = (1 - fy) * ((1 - fx) * above[0] + fx * above[1]) + fy * ((1 - fx) * below[0] + fx * below[1]);
		return true;
	}
};

/// Find how to turn colors into gray such that the region has the most contrast
Weights FindWeights(Picture const& picture, ass::Bounds const& area) {
	int left = std::clamp(static_cast<int>(area.left), 0, picture.width), right = std::clamp(static_cast<int>(area.right), 0, picture.width);
	int top = std::clamp(static_cast<int>(area.top), 0, picture.height), bottom = std::clamp(static_cast<int>(area.bottom), 0, picture.height);

	// Covariance of the differences between pixels next to each other
	double covariance[3][3]{};
	int step = std::max(1, static_cast<int>(std::sqrt(static_cast<double>(right - left) * (bottom - top) / 40000)));
	for (int y = top; y + 1 < bottom; y += step) {
		for (int x = left; x + 1 < right; x += step) {
			auto pixel = picture.data + y * picture.pitch + x * 4;
			for (auto other : {pixel + 4, pixel + picture.pitch}) {
				double difference[3];
				for (int i = 0; i < 3; ++i) difference[i] = other[i] - pixel[i];
				for (int i = 0; i < 3; ++i) {
					for (int j = 0; j < 3; ++j) covariance[i][j] += difference[i] * difference[j];
				}
			}
		}
	}

	// Its main direction, found by multiplying the usual weights with it
	std::array<double, 3> v{.114, .587, .299};
	for (int i = 0; i < 30; ++i) {
		std::array<double, 3> next{};
		for (int row = 0; row < 3; ++row) {
			for (int col = 0; col < 3; ++col) next[row] += covariance[row][col] * v[col];
		}
		double length = std::abs(next[0]) + std::abs(next[1]) + std::abs(next[2]);
		if (!(length > 0)) break;
		for (int j = 0; j < 3; ++j) v[j] = next[j] / length;
	}
	return {static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2])};
}

/// A pixel of the region
struct Sample {
	Point position;
	/// Relative to the center of the region, whose size is about 2
	double u, v;
	float value;
	/// How much the value changes along u and v
	float du, dv;
	/// Length of the gradient, per pixel of this level
	float slope;
	/// Part of the region this is in
	int cell;
};

/// How much each part of the region can be trusted, from 0 to 1
using CellWeights = std::array<float, Cells * Cells>;

/// What a transformation is made of. Each parameter is a direction in which
/// small changes are searched for.
enum Parameter { MoveX, MoveY, Zoom, Turn, StretchX, ShearX, ShearY, StretchY, TiltX, TiltY };

std::vector<Parameter> Parameters(Model model) {
	switch (model) {
		case Model::Position:         return {MoveX, MoveY};
		case Model::PositionScale:    return {MoveX, MoveY, Zoom};
		case Model::PositionRotation: return {MoveX, MoveY, Turn};
		case Model::Similarity:       return {MoveX, MoveY, Zoom, Turn};
		case Model::Affine:           return {MoveX, MoveY, StretchX, ShearX, ShearY, StretchY};
		case Model::Perspective:      return {MoveX, MoveY, StretchX, ShearX, ShearY, StretchY, TiltX, TiltY};
	}
	return {};
}

/// Get how a point moves with a parameter
Point Motion(Parameter parameter, double u, double v) {
	switch (parameter) {
		case MoveX:    return {1, 0};
		case MoveY:    return {0, 1};
		case Zoom:     return {u, v};
		case Turn:     return {-v, u};
		case StretchX: return {u, 0};
		case ShearX:   return {v, 0};
		case ShearY:   return {0, u};
		case StretchY: return {0, v};
		case TiltX:    return {-u * u, -u * v};
		case TiltY:    return {-u * v, -v * v};
	}
	return {};
}

/// Get the transformation for small values of the parameters
Transform MakeTransform(std::span<const Parameter> parameters, std::span<const double> values) {
	Transform t;
	for (size_t i = 0; i < parameters.size(); ++i) {
		double value = values[i];
		switch (parameters[i]) {
			case MoveX:    t.m[2] += value; break;
			case MoveY:    t.m[5] += value; break;
			case Zoom:     t.m[0] += value; t.m[4] += value; break;
			case Turn:     t.m[1] -= value; t.m[3] += value; break;
			case StretchX: t.m[0] += value; break;
			case ShearX:   t.m[1] += value; break;
			case ShearY:   t.m[3] += value; break;
			case StretchY: t.m[4] += value; break;
			case TiltX:    t.m[6] += value; break;
			case TiltY:    t.m[7] += value; break;
		}
	}
	return t;
}

double Median(std::vector<float>& values) {
	if (values.empty()) return 0;
	auto middle = values.begin() + values.size() / 2;
	std::nth_element(values.begin(), middle, values.end());
	return *middle;
}
}

struct RegionTracker::Impl {
	std::vector<Point> outline;
	Model model;
	Weights weights;
	Point center;
	double radius;
	/// From positions to u and v, and back
	Transform normalize, denormalize;
	/// Pixels of the region, for each level of the pyramid
	std::vector<std::vector<Sample>> levels;
	double precision;

	Impl(Picture const& reference, std::vector<Point> polygon, std::vector<std::vector<Point>> const& holes, Model model)
	: outline(std::move(polygon))
	, model(model)
	{
		auto bounds = GetBounds(outline);
		center = {(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
		radius = std::max({(bounds.right - bounds.left) / 2, (bounds.bottom - bounds.top) / 2, 1.});
		normalize = {{1 / radius, 0, -center.x / radius, 0, 1 / radius, -center.y / radius, 0, 0, 1}};
		denormalize = normalize.Inverse();
		weights = FindWeights(reference, bounds);

		double smallest = std::min(bounds.right - bounds.left, bounds.bottom - bounds.top);
		int count = std::clamp(static_cast<int>(std::log2(smallest / SmallestSize)) + 1, 1, MaxLevels);
		double margin = 4 << count;
		Pyramid pyramid(reference, weights, {bounds.left - margin, bounds.top - margin, bounds.right + margin, bounds.bottom + margin}, count);

		for (int level = 0; level < std::min(count, pyramid.Count()); ++level) {
			auto samples = TakeSamples(pyramid, level, bounds, holes);
			if (level > 0 && samples.size() < 60) break;
			levels.push_back(std::move(samples));
		}

		std::vector<float> weights(levels[0].size(), 1);
		precision = GetError(0, weights, Transform(), Noise);
	}

	Point CellCenter(int cell) const {
		auto bounds = GetBounds(outline);
		return {bounds.left + (cell % Cells + .5) / Cells * (bounds.right - bounds.left),
			bounds.top + (cell / Cells + .5) / Cells * (bounds.bottom - bounds.top)};
	}

	std::vector<Sample> TakeSamples(Pyramid const& pyramid, int level, ass::Bounds const& bounds, std::vector<std::vector<Point>> const& holes) const {
		double size = 1 << level;
		double pixels = std::abs(Area(outline)) / (size * size);
		// Skip pixels of large regions, but not always the same columns
		int skip = std::max(1, static_cast<int>(std::ceil(pixels / MaxSamples)));
		int counter = 0;
		auto cell_at = [&](Point p) {
			int column = static_cast<int>((p.x - bounds.left) / (bounds.right - bounds.left) * Cells);
			int row = static_cast<int>((p.y - bounds.top) / (bounds.bottom - bounds.top) * Cells);
			return std::clamp(row, 0, Cells - 1) * Cells + std::clamp(column, 0, Cells - 1);
		};

		std::vector<Sample> samples;
		for (double y = (std::floor(bounds.top / size) + .5) * size; y < bounds.bottom; y += size) {
			for (double x = (std::floor(bounds.left / size) + .5) * size; x < bounds.right; x += size) {
				Point p{x, y};
				if (!Contains(outline, p)) continue;
				if (++counter % skip) continue;
				if (std::ranges::any_of(holes, [&](auto const& hole) { return Contains(hole, p); })) continue;

				float value, left, right, above, below;
				if (!pyramid.Get(level, p, value)
					|| !pyramid.Get(level, {x - size, y}, left) || !pyramid.Get(level, {x + size, y}, right)
					|| !pyramid.Get(level, {x, y - size}, above) || !pyramid.Get(level, {x, y + size}, below))
					continue;

				float dx = (right - left) / 2, dy = (below - above) / 2;
				auto factor = static_cast<float>(radius / size);
				samples.push_back({p, (x - center.x) / radius, (y - center.y) / radius, value, dx * factor, dy * factor, std::hypot(dx, dy), cell_at(p)});
			}
			// Coprime with most widths
			if (skip > 1) counter += 7;
		}
		return samples;
	}

	/// Get the version of the picture whose details are as large as those of a
	/// level of the reference, around a point
	static float PictureLevel(Pyramid const& pyramid, int level, Transform const& transform, Point p) {
		double scale = std::max(transform.Scale(p), 1e-3);
		return static_cast<float>(std::clamp<double>(level + std::log2(scale), 0, pyramid.Count() - 1));
	}

	/// How to make the picture as bright and contrasted as the reference
	struct Light {
		double gain = 1, offset = 0;
	};

	/// @param weights Those of the pixels outside of the picture are 0
	static Light FitLight(std::vector<Sample> const& samples, std::vector<float> const& values, std::vector<float> const& weights) {
		double sum = 0, mean_t = 0, mean_i = 0;
		for (size_t i = 0; i < samples.size(); ++i) {
			sum += weights[i];
			mean_t += weights[i] * samples[i].value;
			mean_i += weights[i] * values[i];
		}
		if (!(sum > 0)) return {};
		mean_t /= sum;
		mean_i /= sum;
		double covariance = 0, variance = 0;
		for (size_t i = 0; i < samples.size(); ++i) {
			covariance += weights[i] * (values[i] - mean_i) * (samples[i].value - mean_t);
			variance += weights[i] * (values[i] - mean_i) * (values[i] - mean_i);
		}
		double gain = variance > 0 ? std::clamp(covariance / variance, .25, 4.) : 1;
		return {gain, mean_t - gain * mean_i};
	}

	/// Compare the region with the picture
	struct Comparison {
		std::vector<float> values;
		/// Difference with the reference, for each pixel
		std::vector<float> differences;
		/// From 0 for what doesn't look as expected at all, to 1
		std::vector<float> weights;
		/// Typical difference relative to what is expected, at least 1
		double spread = 1;
	};

	/// @param tolerance How far off the transformation may be, in pixels of this
	/// level. Differences which this explains aren't unexpected.
	Comparison Compare(Pyramid const& pyramid, int level, Transform const& transform, double tolerance, CellWeights const& cells, std::vector<float> const *previous_weights) const {
		auto const& samples = levels[level];
		Comparison ret;
		ret.values.assign(samples.size(), 0);
		ret.weights.assign(samples.size(), 0);
		ret.differences.assign(samples.size(), 0);

		std::array<float, Cells * Cells> picture_level;
		for (int cell = 0; cell < Cells * Cells; ++cell)
			picture_level[cell] = PictureLevel(pyramid, level, transform, CellCenter(cell));
		for (size_t i = 0; i < samples.size(); ++i) {
			if (pyramid.Get(picture_level[samples[i].cell], transform(samples[i].position), ret.values[i]))
				ret.weights[i] = std::max(previous_weights ? (*previous_weights)[i] : cells[samples[i].cell], .01f);
		}

		std::vector<float> sorted;
		// Without previous weights, the first fit includes what is hidden
		for (int pass = previous_weights ? 1 : 0; pass < 2; ++pass) {
			auto light = FitLight(samples, ret.values, ret.weights);
			auto expected = [&](Sample const& sample) { return std::hypot(Noise, sample.slope * tolerance); };

			sorted.clear();
			for (size_t i = 0; i < samples.size(); ++i) {
				if (ret.weights[i] <= 0) continue;
				ret.differences[i] = static_cast<float>(light.gain * ret.values[i] + light.offset - samples[i].value);
				sorted.push_back(static_cast<float>(std::abs(ret.differences[i]) / expected(samples[i])));
			}
			ret.spread = std::max(1., 1.4826 * Median(sorted));

			// Tukey's biweight function, which ignores what is too far off. The
			// weights never quite reach 0, so that pixels can come back.
			for (size_t i = 0; i < samples.size(); ++i) {
				if (ret.weights[i] <= 0) continue;
				double r = ret.differences[i] / expected(samples[i]) / (4.685 * ret.spread);
				ret.weights[i] = static_cast<float>(std::max(1e-6, r * r < 1 ? cells[samples[i].cell] * (1 - r * r) * (1 - r * r) : 0));
			}
		}
		return ret;
	}

	/// Add the pixels to the normal equations of the least squares problem. The
	/// last two parameters are changes of contrast and brightness.
	void Accumulate(int level, std::span<const Parameter> parameters, std::vector<float> const& weights, std::vector<float> const *differences,
		double tolerance, std::vector<double>& matrix, std::vector<double>& vector) const
	{
		auto const& samples = levels[level];
		size_t count = parameters.size(), n = count + 2;
		std::array<double, 10 * 10> sums{};
		std::array<double, 10> vector_sums{}, row;
		for (size_t i = 0; i < samples.size(); ++i) {
			if (weights[i] <= 1e-5f) continue;
			auto const& sample = samples[i];
			double weight = weights[i] / (Noise * Noise + sample.slope * sample.slope * tolerance * tolerance);

			for (size_t k = 0; k < count; ++k) {
				auto motion = Motion(parameters[k], sample.u, sample.v);
				row[k] = sample.du * motion.x + sample.dv * motion.y;
			}
			row[n - 2] = sample.value / 128;
			row[n - 1] = 1;
			for (size_t a = 0; a < n; ++a) {
				double scaled = weight * row[a];
				for (size_t b = a; b < n; ++b) sums[a * 10 + b] += scaled * row[b];
				if (differences) vector_sums[a] += scaled * (*differences)[i];
			}
		}
		matrix.resize(n * n);
		for (size_t a = 0; a < n; ++a) {
			for (size_t b = 0; b < n; ++b) matrix[a * n + b] = sums[std::min(a, b) * 10 + std::max(a, b)];
		}
		vector.assign(vector_sums.begin(), vector_sums.begin() + n);
	}

	/// Get the largest distance a transformation moves the outline by
	double MaxMove(Transform const& a, Transform const& b) const {
		double distance = 0;
		for (auto p : Corners(GetBounds(outline))) {
			auto d = a(p) - b(p);
			distance = std::max(distance, std::hypot(d.x, d.y));
		}
		return distance;
	}

	/// Improve a transformation
	/// @return false if it went astray
	bool Align(Pyramid const& pyramid, int level, std::span<const Parameter> parameters, Transform& transform, int iterations, CellWeights const& cells) const {
		auto start = transform;
		double size = 1 << level;
		double tolerance = 1;
		std::vector<float> weights;
		std::vector<double> matrix, vector;
		size_t n = parameters.size() + 2;
		std::array<double, 8> total{};
		for (int i = 0; i < iterations; ++i) {
			auto comparison = Compare(pyramid, level, transform, tolerance, cells, weights.empty() ? nullptr : &weights);
			weights = std::move(comparison.weights);
			Accumulate(level, parameters, weights, &comparison.differences, tolerance, matrix, vector);
			for (size_t k = 0; k < n; ++k) matrix[k * n + k] *= 1.0001;
			for (size_t k = 2; k < parameters.size(); ++k) {
				constexpr double importance = 1 / (UsualChange * UsualChange);
				matrix[k * n + k] += importance;
				vector[k] -= importance * total[k];
			}
			if (!Solve(matrix, vector)) return false;
			for (size_t k = 0; k < parameters.size(); ++k) total[k] += vector[k];

			auto step = MakeTransform(parameters, std::span(vector).first(parameters.size()));
			auto next = transform * denormalize * step.Inverse() * normalize;
			double moved = MaxMove(transform, next);
			// Too far for the gradients to tell anything about it
			if (!(moved < 8 * radius)) return false;
			transform = next;

			double scale = transform.Scale(center) / start.Scale(center);
			if (!(scale > .5 && scale < 2) || !(MaxMove(start, transform) < radius + 8 * size)) return false;
			if (moved < .004 * size) {
				if (tolerance <= .12) break;
				tolerance = .12;
			}
			else
				tolerance = std::max(.12, tolerance * .7);
		}
		return true;
	}

	/// Get the standard deviation of the position of the outline
	double GetError(int level, std::vector<float> const& weights, Transform const& transform, double noise) const {
		auto parameters = Parameters(model);
		std::vector<double> matrix, unused;
		Accumulate(level, parameters, weights, nullptr, 0, matrix, unused);
		size_t n = parameters.size() + 2;

		// Variance of each corner, from the inverse of the matrix. Noise is
		// correlated between pixels as they have been smoothed.
		double error = 0, scale = transform.Scale(center);
		for (auto corner : Corners(GetBounds(outline))) {
			double u = (corner.x - center.x) / radius, v = (corner.y - center.y) / radius;
			double variance = 0;
			for (bool vertical : {false, true}) {
				std::vector<double> row(n), solution;
				for (size_t k = 0; k < parameters.size(); ++k) {
					auto motion = Motion(parameters[k], u, v);
					row[k] = vertical ? motion.y : motion.x;
				}
				solution = row;
				auto copy = matrix;
				if (!Solve(copy, solution)) return std::numeric_limits<double>::infinity();
				variance += std::max(0., std::inner_product(row.begin(), row.end(), solution.begin(), 0.));
			}
			error = std::max(error, std::sqrt(variance * 4) * radius * scale * noise / Noise);
		}
		return error;
	}

	/// Sums to get how much two pictures look the same, regardless of brightness
	/// and contrast
	struct Correlation {
		double sum = 0, t = 0, i = 0, tt = 0, ii = 0, ti = 0;

		void Add(double weight, double a, double b) {
			sum += weight;
			t += weight * a;
			i += weight * b;
			tt += weight * a * a;
			ii += weight * b * b;
			ti += weight * a * b;
		}
		double ReferenceVariance() const { return sum > 0 ? std::max(0., tt / sum - (t / sum) * (t / sum)) : 0; }
		double PictureVariance() const { return sum > 0 ? std::max(0., ii / sum - (i / sum) * (i / sum)) : 0; }
		/// From -1 to 1. It is close to 0 without any contrast other than noise.
		double Get() const {
			if (!(sum > 0)) return 0;
			double covariance = ti / sum - (t / sum) * (i / sum);
			return covariance / std::sqrt((ReferenceVariance() + Noise * Noise / 4) * (PictureVariance() + Noise * Noise / 4));
		}
	};

	/// Check whether the region is really there
	/// @param[out] cells Which parts of the region are
	/// @param with_error Also calculate Match::error
	Match Evaluate(Pyramid const& pyramid, int level, Transform const& transform, CellWeights& cells, bool with_error = false) const {
		auto const& samples = levels[level];
		CellWeights all;
		all.fill(1);
		auto comparison = Compare(pyramid, level, transform, .5, all, nullptr);

		std::array<Correlation, Cells * Cells> parts;
		for (size_t i = 0; i < samples.size(); ++i)
			parts[samples[i].cell].Add(comparison.weights[i] > 0, samples[i].value, comparison.values[i]);
		std::array<double, Cells * Cells> expected{};
		for (auto const& sample : samples) expected[sample.cell] += sample.slope * sample.slope + Noise * Noise;

		// Parts which have details tell more than flat ones
		double total = 0, seen = 0;
		for (size_t i = 0; i < parts.size(); ++i) {
			cells[i] = static_cast<float>(std::clamp((parts[i].Get() - .3) / .4, 0., 1.));
			total += expected[i];
			seen += expected[i] * cells[i];
			// Nothing can be told from it
			if (parts[i].ReferenceVariance() < 4 * Noise * Noise) cells[i] = 1;
		}

		Correlation whole;
		for (size_t i = 0; i < samples.size(); ++i) {
			comparison.weights[i] *= cells[samples[i].cell];
			whole.Add(comparison.weights[i], samples[i].value, comparison.values[i]);
		}

		Match match;
		match.transform = transform;
		match.visible = total > 0 ? seen / total : 0;
		match.confidence = std::max(0., whole.Get()) * std::min(1., match.visible / .4);
		if (with_error) match.error = GetError(level, comparison.weights, transform, Noise * comparison.spread);
		return match;
	}

	/// Look for the region around a position by comparing it with every
	/// position there
	/// @return Best positions, as offsets from the guess
	std::vector<Point> Search(Pyramid const& pyramid, int level, Transform const& guess, double distance) const {
		// A few hundred pixels are enough to recognize it
		std::vector<Sample> samples;
		auto const& all = levels[level];
		size_t step = std::max<size_t>(1, all.size() / 400);
		for (size_t i = 0; i < all.size(); i += step) samples.push_back(all[i]);

		std::vector<Point> positions;
		for (auto const& sample : samples) positions.push_back(guess(sample.position));
		int picture_level = static_cast<int>(std::lround(PictureLevel(pyramid, level, guess, center)));
		double size = 1 << picture_level;
		int reach = std::clamp(static_cast<int>(std::ceil(distance / size)), 1, 60);

		struct Candidate {
			double score;
			int x, y;
		};
		std::vector<Candidate> candidates;
		for (int y = -reach; y <= reach; ++y) {
			for (int x = -reach; x <= reach; ++x) {
				Correlation correlation;
				for (size_t i = 0; i < samples.size(); ++i) {
					float value;
					if (pyramid.Get(picture_level, positions[i] + Point{x * size, y * size}, value))
						correlation.Add(1, samples[i].value, value);
				}
				if (correlation.sum * 2 < samples.size()) continue;
				// Prefer what is near the guess when several places look alike
				double distance = std::hypot(x, y) / reach;
				candidates.push_back({correlation.Get() - .08 * distance * distance, x, y});
			}
		}

		std::vector<Point> best;
		while (best.size() < 3 && !candidates.empty()) {
			auto top = *std::ranges::max_element(candidates, {}, &Candidate::score);
			if (top.score < .2) break;
			best.push_back({top.x * size, top.y * size});
			std::erase_if(candidates, [&](auto const& other) { return std::abs(other.x - top.x) <= 2 && std::abs(other.y - top.y) <= 2; });
		}
		return best;
	}

	Match Track(Picture const& picture, Transform const& guess, double search) const {
		std::vector<Point> corners;
		for (auto p : outline) corners.push_back(guess(p));
		auto bounds = GetBounds(corners);
		double margin = search + std::max(8., .1 * radius) + (4 << levels.size());
		double scale = guess.Scale(center);
		int extra = scale > 1.4 ? static_cast<int>(std::ceil(std::log2(scale))) : 0;
		Pyramid pyramid(picture, weights, {bounds.left - margin, bounds.top - margin, bounds.right + margin, bounds.bottom + margin},
			static_cast<int>(levels.size()) + extra);

		int coarsest = static_cast<int>(levels.size()) - 1;
		// When the picture has fewer details than the reference
		int finest = std::clamp(static_cast<int>(-std::log2(scale)), 0, coarsest);
		auto parameters = Parameters(model);
		auto simple = Parameters(model < Model::Affine ? model : Model::Similarity);
		auto move = Parameters(Model::Position);

		// Find which place is the right one on the smallest picture
		auto places = Search(pyramid, coarsest, guess, search);
		places.push_back({0, 0});
		CellWeights cells;
		cells.fill(1);
		Match best;
		best.transform = guess;
		for (auto offset : places) {
			CellWeights current;
			current.fill(1);
			auto transform = Transform::Translation(offset) * guess;
			Align(pyramid, coarsest, move, transform, 8, current);
			Evaluate(pyramid, coarsest, transform, current);
			auto refined = transform;
			if (Align(pyramid, coarsest, simple, refined, 12, current)) transform = refined;
			auto match = Evaluate(pyramid, coarsest, transform, current);
			if (match.confidence > best.confidence) {
				best = match;
				cells = current;
			}
			if (best.confidence > .97) break;
		}

		int best_level = coarsest;
		auto refine = [&](int level, std::span<const Parameter> parameters, int iterations) {
			auto transform = best.transform;
			if (!Align(pyramid, level, parameters, transform, iterations, cells)) return;
			CellWeights current;
			auto match = Evaluate(pyramid, level, transform, current);
			if (level != best_level) best = Evaluate(pyramid, level, best.transform, cells);
			best_level = level;
			if (match.confidence < best.confidence) return;
			best = match;
			cells = current;
		};
		for (int level = coarsest; level >= finest; --level) {
			if (level < coarsest) refine(level, simple, 12);
			// The smallest pictures don't have enough details for all parameters
			if (parameters.size() > simple.size() && level <= finest + 1) {
				if (parameters.size() > 6) refine(level, Parameters(Model::Affine), 10);
				refine(level, parameters, 20);
			}
		}
		return Evaluate(pyramid, finest, best.transform, cells, true);
	}
};

RegionTracker::RegionTracker(Picture const& reference, std::vector<Point> outline, std::vector<std::vector<Point>> const& holes, Model model)
: impl(std::make_shared<Impl>(reference, std::move(outline), holes, model))
{
}

std::vector<Point> const& RegionTracker::Outline() const { return impl->outline; }

double RegionTracker::Precision() const { return impl->precision; }

RegionTracker::Match RegionTracker::Track(Picture const& picture, Transform const& guess, double search) const {
	return impl->Track(picture, guess, search);
}

}
