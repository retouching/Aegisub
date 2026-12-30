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

/// @file track.cpp
/// @see track.h
/// @ingroup libaegisub

#include "libaegisub/motion/track.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace agi::motion {
namespace {
std::vector<Point> Apply(Transform const& transform, std::vector<Point> points) {
	for (auto& p : points) p = transform(p);
	return points;
}

Point Center(std::vector<Point> const& points) {
	auto bounds = GetBounds(points);
	return {(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
}

/// Get the part of a polygon which is inside of a picture, from 0 to 1
double Inside(std::vector<Point> polygon, Picture const& picture) {
	double total = std::abs(Area(polygon));
	if (!(total > 0)) return 0;

	// Cut what is beyond each side
	const std::array<double, 3> sides[] = {{1, 0, 0}, {-1, 0, static_cast<double>(picture.width)}, {0, 1, 0}, {0, -1, static_cast<double>(picture.height)}};
	for (auto side : sides) {
		auto distance = [&](Point p) { return side[0] * p.x + side[1] * p.y + side[2]; };
		std::vector<Point> cut;
		for (size_t i = 0; i < polygon.size(); ++i) {
			auto a = polygon[i], b = polygon[(i + 1) % polygon.size()];
			double da = distance(a), db = distance(b);
			if (da >= 0) cut.push_back(a);
			if ((da >= 0) != (db >= 0)) cut.push_back(a + (b - a) * (da / (da - db)));
		}
		polygon = std::move(cut);
		if (polygon.empty()) return 0;
	}
	return std::abs(Area(polygon)) / total;
}
}

Follower::Follower(Picture const& reference, std::vector<Point> const& outline, std::vector<std::vector<Point>> holes, Model model, Options const& options)
: model(model)
, holes(std::move(holes))
, options(options)
, center(Center(outline))
, first{RegionTracker(reference, outline, this->holes, model), Transform()}
, thumbnail(MakeThumbnail(reference))
{
}

Follower::Thumbnail Follower::MakeThumbnail(Picture const& picture) {
	Thumbnail ret{};
	size_t i = 0;
	for (int row = 0; row < 9; ++row) {
		for (int column = 0; column < 16; ++column, i += 3) {
			// Some pixels are enough
			for (int y = 0; y < 8; ++y) {
				for (int x = 0; x < 8; ++x) {
					auto pixel = picture.data + ((row * 8 + y) * picture.height / 72) * picture.pitch + ((column * 8 + x) * picture.width / 128) * 4;
					for (int channel = 0; channel < 3; ++channel) ret[i + channel] += pixel[channel] / 64.f;
				}
			}
		}
	}
	return ret;
}

RegionTracker::Match Follower::Find(Picture const& picture, Transform const& guess, double search) {
	auto match = first.tracker.Track(picture, guess, search);
	first.confidence = match.confidence;
	if (!recent || match.confidence > .9) return match;

	auto other = recent->tracker.Track(picture, guess * recent->transform.Inverse(), search);
	recent->confidence = other.confidence;
	if (other.confidence <= match.confidence) return match;
	other.transform = other.transform * recent->transform;
	return other;
}

void Follower::Correct(Transform const& transform, bool wrong) {
	last = transform;
	if (wrong) recent = previous;
}

Follower::Step Follower::Next(Picture const& picture, std::optional<Transform> const& expected) {
	auto current = MakeThumbnail(picture);
	double difference = 0;
	for (size_t i = 0; i < current.size(); ++i) difference += std::abs(current[i] - thumbnail[i]) / current.size();
	thumbnail = current;
	if (difference > 20) scene_changed = true;

	// Assume that it goes on at the same speed, but not for long
	auto offset = speed * (1 + std::min(hidden, 5));
	auto guess = Transform::Translation(offset) * last;
	double search = options.search * (1 + std::min(hidden, 6) * .5);
	Step step;
	auto look = [&](Transform const& guess, double search, double advantage) {
		if (step.match.confidence >= .85) return;
		auto match = Find(picture, guess, search);
		if (match.confidence > step.match.confidence + advantage) step.match = match;
	};
	// Other places can look alike, so that the nearest one is better
	double near = std::min(search, 4 + .3 * std::hypot(speed.x, speed.y));
	if (expected) {
		look(*expected, near, 0);
		search = std::min(search, 12.);
	}
	look(guess, near, 0);
	if (near < search) look(guess, search, .05);

	// Something else which looks a bit like it isn't enough after a cut
	double needed = scene_changed ? std::max(.8, options.min_confidence) : options.min_confidence;
	bool found = step.match.confidence >= needed;

	// Most of what is left has to be in the picture for it to be recognized
	double inside = Inside(Apply(found ? step.match.transform : guess, first.tracker.Outline()), picture);
	if (inside < .25) {
		step.status = Status::Lost;
		step.reason = Reason::OutOfPicture;
		return step;
	}

	if (!found) {
		if (hidden++ == 0) hidden_reason = scene_changed ? Reason::SceneChange : inside < .6 ? Reason::OutOfPicture : Reason::NotFound;
		step.reason = hidden_reason;
		step.status = hidden > options.max_hidden ? Status::Lost : Status::Hidden;
		return step;
	}

	auto moved = step.match.transform(center) - last(center);
	speed = moved * (1. / (1 + hidden));
	last = step.match.transform;
	hidden = 0;
	scene_changed = false;
	step.status = Status::Found;

	previous = recent;

	// Take a new reference while it can still be recognized
	double best = std::max(first.confidence, recent ? recent->confidence : 0);
	if (best < .9 && step.match.visible > .85 && step.match.confidence > .7 && inside == 1) {
		std::vector<std::vector<Point>> moved_holes;
		for (auto const& hole : holes) moved_holes.push_back(Apply(last, hole));
		recent = Reference{RegionTracker(picture, Apply(last, first.tracker.Outline()), moved_holes, model), last};
	}
	return step;
}

PointsFollower::PointsFollower(Picture const& reference, std::vector<Point> points, double size, Follower::Options const& options)
: points(std::move(points))
, size(size)
, options(options)
, offsets(this->points.size())
{
	auto each = options;
	// Points are given up all together
	each.max_hidden = std::numeric_limits<int>::max();
	double half = size / 2;
	for (auto p : this->points) {
		auto square = Corners({p.x - half, p.y - half, p.x + half, p.y + half});
		followers.emplace_back(reference, std::vector<Point>(square.begin(), square.end()), std::vector<std::vector<Point>>{}, Model::Affine, each);
		precision.push_back(RegionTracker(reference, {square.begin(), square.end()}, {}, Model::Position).Precision());
	}

	TakeWhole(reference, this->points);
}

void PointsFollower::TakeWhole(Picture const& picture, std::vector<Point> const& where) {
	if (where.size() < 3) return;
	auto bounds = GetBounds(where);
	auto around = Corners({bounds.left - size / 2, bounds.top - size / 2, bounds.right + size / 2, bounds.bottom + size / 2});
	whole.emplace(picture, std::vector<Point>(around.begin(), around.end()), std::vector<std::vector<Point>>{}, Model::Similarity);
}

PointsFollower::Step PointsFollower::Next(Picture const& picture) {
	Step step;
	size_t count = points.size();
	step.points.resize(count);
	std::vector<Follower::Reason> reasons(count);

	std::optional<Transform> change;
	if (whole) {
		auto match = whole->Track(picture, last_change, options.search);
		if (match.confidence > .6) change = match.transform;
	}
	last_change = change.value_or(Transform());
	for (size_t i = 0; i < count; ++i) {
		std::optional<Transform> expected;
		if (change) expected = *change * followers[i].Last();
		auto match = followers[i].Next(picture, expected);
		reasons[i] = match.reason;
		step.points[i] = {match.status == Follower::Status::Found, match.match.transform(points[i]), match.match.confidence, match.match.visible, match.match.error};
	}

	// Get where the others which were found would put a point
	auto guess = [&](size_t point) {
		std::vector<Point> from, to;
		for (size_t i = 0; i < count; ++i) {
			if (i == point || !step.points[i].found) continue;
			from.push_back(points[i]);
			to.push_back(step.points[i].position);
		}
		size_t others = from.size();
		return std::make_pair(others, Deformation(std::move(from), std::move(to)));
	};

	// Ignore those which suddenly don't move like the ones around, starting with
	// the worst one as it makes the others look wrong too
	std::vector<bool> wrong(count);
	while (count >= 4) {
		std::vector<double> jumps(count), sorted;
		// Those which look exactly as expected are unlikely to be wrong
		auto importance = [&](size_t i) { return step.points[i].confidence > .95 && step.points[i].visible > .9 ? .2 : 1; };
		for (size_t i = 0; i < count; ++i) {
			if (!step.points[i].found) continue;
			auto [others, deformation] = guess(i);
			if (others < 3) continue;
			auto jump = step.points[i].position - deformation(points[i]) - offsets[i];
			jumps[i] = std::hypot(jump.x, jump.y);
			sorted.push_back(jumps[i]);
		}
		if (sorted.empty()) break;
		auto middle = sorted.begin() + sorted.size() / 2;
		std::ranges::nth_element(sorted, middle);
		double limit = std::max(1., 5 * *middle);
		for (size_t i = 0; i < count; ++i) jumps[i] *= importance(i);
		auto worst = std::ranges::max_element(jumps);
		if (*worst <= limit) break;
		step.points[worst - jumps.begin()].found = false;
		wrong[worst - jumps.begin()] = true;
	}

	size_t found = std::ranges::count_if(step.points, &Step::Match::found);
	if (found * 2 < count || found == 0) {
		++hidden;
		// The most frequent reason
		size_t most = 0;
		for (auto reason : reasons) {
			auto same = static_cast<size_t>(std::ranges::count(reasons, reason));
			if (reason != Follower::Reason::None && same > most) {
				most = same;
				step.reason = reason;
			}
		}
		if (step.reason == Follower::Reason::None) step.reason = Follower::Reason::NotFound;
		step.status = hidden > options.max_hidden || step.reason == Follower::Reason::OutOfPicture ? Follower::Status::Lost : Follower::Status::Hidden;
		return step;
	}
	hidden = 0;
	step.status = Follower::Status::Found;

	for (size_t i = 0; i < count; ++i) {
		auto [others, deformation] = guess(i);
		auto& match = step.points[i];
		if (others == 0) continue;
		if (match.found)
			offsets[i] = match.position - deformation(points[i]);
		else
			match.position = deformation(points[i]) + offsets[i];

		// What is around it turns and changes size like the points do
		auto dx = deformation(points[i] + Point{1, 0}) - deformation(points[i] - Point{1, 0});
		auto dy = deformation(points[i] + Point{0, 1}) - deformation(points[i] - Point{0, 1});
		Transform around{{dx.x / 2, dy.x / 2, 0, dx.y / 2, dy.y / 2, 0, 0, 0, 1}};
		followers[i].Correct(Transform::Translation(match.position - around(points[i])) * around, wrong[i]);
	}

	std::vector<Point> where;
	for (auto const& match : step.points) where.push_back(match.position);
	TakeWhole(picture, where);
	return step;
}

Transform Interpolate(Transform const& a, Transform const& b, double t, Quad const& corners) {
	auto from = a(corners), to = b(corners);
	for (size_t i = 0; i < 4; ++i) to[i] = from[i] + (to[i] - from[i]) * t;
	return Transform::FromQuads(corners, to).value_or(t < .5 ? a : b);
}

std::map<int, Track::Position> Track::Positions(double smooth) const {
	auto corners = Corners(GetBounds(outline));
	std::map<int, Position> positions;

	// Get what was found from an anchor
	auto get = [](Run const& run, int distance) -> std::optional<Position> {
		if (distance <= 0 || static_cast<size_t>(distance) > run.positions.size()) return {};
		return run.positions[distance - 1];
	};

	for (auto it = anchors.begin(); it != anchors.end(); ++it) {
		auto const& [frame, anchor] = *it;
		positions[frame] = {anchor.transform, Source::Given};
		if (it == anchors.begin()) {
			for (int i = 1; i <= static_cast<int>(anchor.backward.positions.size()); ++i) {
				if (auto position = get(anchor.backward, i)) positions[frame - i] = *position;
			}
		}
		auto next = std::next(it);
		if (next == anchors.end()) {
			for (int i = 1; i <= static_cast<int>(anchor.forward.positions.size()); ++i) {
				if (auto position = get(anchor.forward, i)) positions[frame + i] = *position;
			}
			continue;
		}

		// Go gradually from what was found from an anchor to what was from the other
		for (int i = frame + 1; i < next->first; ++i) {
			auto before = get(anchor.forward, i - frame), after = get(next->second.backward, next->first - i);
			if (before && after) {
				double t = static_cast<double>(i - frame) / (next->first - frame);
				auto position = t < .5 ? *before : *after;
				position.transform = Interpolate(before->transform, after->transform, t, corners);
				positions[i] = position;
			}
			else if (before)
				positions[i] = *before;
			else if (after)
				positions[i] = *after;
		}
	}

	// Fill the frames where it is hidden with a curve which starts and ends at
	// the speed the region has before and after
	auto known = positions;
	for (auto it = known.begin(); it != known.end(); ++it) {
		auto next = std::next(it);
		if (next == known.end()) break;
		int first = it->first, length = next->first - first;
		if (length < 2) continue;

		auto a = it->second.transform(corners), b = next->second.transform(corners);
		auto before = known.find(first - 1), after = known.find(next->first + 1);
		// Positions given by hand aren't precise enough to tell its speed
		if (by_hand) before = after = known.end();
		for (int i = 1; i < length; ++i) {
			double t = static_cast<double>(i) / length;
			Quad quad;
			for (size_t corner = 0; corner < 4; ++corner) {
				auto straight = b[corner] - a[corner];
				auto start = before != known.end() ? (a[corner] - before->second.transform(corners[corner])) * length : straight;
				auto end = after != known.end() ? (after->second.transform(corners[corner]) - b[corner]) * length : straight;
				quad[corner] = a[corner] + straight * (t * t * (3 - 2 * t)) + start * (t * (1 - t) * (1 - t)) + end * (t * t * (t - 1));
			}
			auto transform = Transform::FromQuads(corners, quad).value_or(it->second.transform);
			if (hold) transform = it->second.transform;
			positions[first + i] = by_hand ? Position{transform, Source::Given} : Position{transform, Source::Guessed, 0, 0};
		}
	}
	if (smooth <= 0) return positions;

	// Fit a parabola to the path of each corner around each frame, which keeps
	// changes of speed, unlike a mean
	std::map<int, Quad> quads;
	for (auto const& [frame, position] : positions) quads[frame] = position.transform(corners);
	double sigma = smooth / 2;
	int reach = static_cast<int>(std::ceil(3 * sigma));
	auto smoothed = positions;
	for (auto& [frame, position] : smoothed) {
		std::array<double, 9> matrix{};
		std::array<std::array<double, 3>, 8> vectors{};
		int count = 0;
		for (auto it = positions.lower_bound(frame - reach); it != positions.end() && it->first <= frame + reach; ++it) {
			double t = (it->first - frame) / std::max(sigma, 1.);
			double weight = std::exp(-.5 * std::pow((it->first - frame) / sigma, 2));
			if (it->second.source == Source::Guessed) weight *= .1;
			++count;
			const double powers[] = {1, t, t * t};
			auto const& quad = quads[it->first];
			for (size_t row = 0; row < 3; ++row) {
				for (size_t column = 0; column < 3; ++column) matrix[row * 3 + column] += weight * powers[row] * powers[column];
				for (size_t i = 0; i < 4; ++i) {
					vectors[i * 2][row] += weight * powers[row] * quad[i].x;
					vectors[i * 2 + 1][row] += weight * powers[row] * quad[i].y;
				}
			}
		}
		if (count < 4) continue;

		std::array<double, 8> values;
		bool solved = true;
		for (size_t i = 0; i < 8; ++i) {
			auto copy = matrix;
			solved = solved && Solve(copy, vectors[i]);
			values[i] = vectors[i][0];
		}
		if (!solved) continue;
		if (auto transform = Transform::FromQuads(corners, {{{values[0], values[1]}, {values[2], values[3]}, {values[4], values[5]}, {values[6], values[7]}}}))
			position.transform = *transform;
	}
	return smoothed;
}

// Each point gets the affine transformation which moves the known points the
// closest to where they should go, with more importance to those nearby
Point Deformation::operator()(Point p) const {
	if (from.empty()) return p;
	std::vector<double> weights;
	double sum = 0;
	Point center, target;
	for (size_t i = 0; i < from.size(); ++i) {
		auto d = from[i] - p;
		double distance = d.x * d.x + d.y * d.y;
		if (distance < 1e-9) return to[i];
		double weight = 1 / distance;
		weights.push_back(weight);
		sum += weight;
		center = center + from[i] * weight;
		target = target + to[i] * weight;
	}
	center = center * (1 / sum);
	target = target * (1 / sum);

	double xx = 0, xy = 0, yy = 0, ux = 0, uy = 0, vx = 0, vy = 0;
	for (size_t i = 0; i < from.size(); ++i) {
		auto a = from[i] - center, b = to[i] - target;
		double w = weights[i] / sum;
		xx += w * a.x * a.x;
		xy += w * a.x * a.y;
		yy += w * a.y * a.y;
		ux += w * b.x * a.x;
		uy += w * b.x * a.y;
		vx += w * b.y * a.x;
		vy += w * b.y * a.y;
	}
	auto d = p - center;
	double determinant = xx * yy - xy * xy;
	if (determinant > 1e-4 * (xx + yy) * (xx + yy) && from.size() > 2) {
		double x = (yy * d.x - xy * d.y) / determinant, y = (xx * d.y - xy * d.x) / determinant;
		return target + Point{ux * x + uy * y, vx * x + vy * y};
	}

	// The points are about aligned, which only tells about scale and rotation
	double size = xx + yy;
	if (!(size > 0)) return target + d;
	double c = (ux + vy) / size, s = (vx - uy) / size;
	return target + Point{c * d.x - s * d.y, s * d.x + c * d.y};
}

std::optional<Transform> Fit(std::vector<Point> const& from, std::vector<Point> const& to, Model model) {
	size_t parameters = model == Model::Perspective ? 8 : model == Model::Affine ? 6 : model == Model::Similarity ? 4 : 2;
	if (from.size() * 2 < parameters || from.empty()) return {};

	// Work with small numbers
	auto bounds = GetBounds(from);
	double radius = std::max({(bounds.right - bounds.left) / 2, (bounds.bottom - bounds.top) / 2, 1.});
	auto center = Center(from);
	Transform normalize{{1 / radius, 0, -center.x / radius, 0, 1 / radius, -center.y / radius, 0, 0, 1}};

	std::vector<double> weights(from.size(), 1);
	std::optional<Transform> ret;
	for (int pass = 0; pass < 20; ++pass) {
		std::vector<double> matrix(parameters * parameters), vector(parameters);
		for (size_t i = 0; i < from.size(); ++i) {
			auto [x, y] = normalize(from[i]);
			auto target = normalize(to[i]);
			double w = ret ? ret->m[6] * x + ret->m[7] * y + 1 : 1;
			for (bool vertical : {false, true}) {
				double value = vertical ? target.y : target.x;
				std::array<double, 8> row{};
				switch (parameters) {
					case 8:
						row = {!vertical * x, !vertical * y, !vertical * 1., vertical * x, vertical * y, vertical * 1., -value * x, -value * y};
						break;
					case 6:
						row = {!vertical * x, !vertical * y, !vertical * 1., vertical * x, vertical * y, vertical * 1.};
						break;
					case 4:
						// u = a x - b y + c, v = b x + a y + d
						row = vertical ? std::array<double, 8>{y, x, 0, 1} : std::array<double, 8>{x, -y, 1, 0};
						break;
					default:
						row = {!vertical * 1., vertical * 1.};
						value -= vertical ? y : x;
				}
				double weight = weights[i] / (w * w);
				for (size_t a = 0; a < parameters; ++a) {
					for (size_t b = 0; b < parameters; ++b) matrix[a * parameters + b] += weight * row[a] * row[b];
					vector[a] += weight * row[a] * value;
				}
			}
		}
		if (!Solve(matrix, vector)) return {};

		Transform next;
		if (parameters >= 6)
			std::ranges::copy(vector, next.m.begin());
		else if (parameters == 4)
			next.m = {vector[0], -vector[1], vector[2], vector[1], vector[0], vector[3], 0, 0, 1};
		else
			next = Transform::Translation({vector[0], vector[1]});
		ret = next;

		std::vector<double> distances;
		for (size_t i = 0; i < from.size(); ++i) {
			auto d = next(normalize(from[i])) - normalize(to[i]);
			distances.push_back(std::hypot(d.x, d.y));
		}
		auto sorted = distances;
		std::ranges::nth_element(sorted, sorted.begin() + sorted.size() / 2);
		double limit = std::max(sorted[sorted.size() / 2], .2 / radius);
		for (size_t i = 0; i < from.size(); ++i) weights[i] = 1 / (1 + std::pow(distances[i] / limit / 2, 4));
	}
	return normalize.Inverse() * *ret * normalize;
}

}
