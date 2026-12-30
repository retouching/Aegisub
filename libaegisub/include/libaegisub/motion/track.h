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

/// @file track.h
/// @brief Follow a region through the pictures of a video
/// @ingroup libaegisub

#pragma once

#include <libaegisub/motion/region_tracker.h>

#include <array>
#include <map>
#include <optional>
#include <vector>

namespace agi::motion {

/// Follow a region from a picture to the next one, or to the previous one
class Follower {
public:
	enum class Status {
		Found,
		/// Something may be in front of it. It can still come back.
		Hidden,
		/// It is no use to give more pictures
		Lost,
	};

	enum class Reason {
		None,
		SceneChange,
		OutOfPicture,
		NotFound,
	};

	struct Options {
		/// How far the region can go from where it is expected in the next
		/// picture, in pixels
		double search = 24;
		/// What Match::confidence must be at least
		double min_confidence = .6;
		/// For how many pictures it can be hidden
		int max_hidden = 12;
	};

private:
	/// Mean colors of parts of a picture
	using Thumbnail = std::array<float, 16 * 9 * 3>;

	struct Reference {
		RegionTracker tracker;
		/// From the first picture to the one the tracker was made from
		Transform transform;
		/// In the last picture where the region was found
		double confidence = 1;
	};

	Model model;
	std::vector<std::vector<Point>> holes;
	Options options;
	Point center;

	Reference first;
	/// Made from a later picture, when the region doesn't look like in the first
	/// one anymore
	std::optional<Reference> recent;
	/// What the above was before the last picture
	std::optional<Reference> previous;

	Transform last;
	Point speed;
	int hidden = 0;
	/// Why it wasn't found when it began to be hidden
	Reason hidden_reason = Reason::None;
	bool scene_changed = false;
	Thumbnail thumbnail;

	static Thumbnail MakeThumbnail(Picture const& picture);
	RegionTracker::Match Find(Picture const& picture, Transform const& guess, double search);

public:
	struct Step {
		Status status = Status::Lost;
		/// Why it isn't found
		Reason reason = Reason::None;
		RegionTracker::Match match;
	};

	Follower(Picture const& reference, std::vector<Point> const& outline, std::vector<std::vector<Point>> holes, Model model, Options const& options);

	double Precision() const { return first.tracker.Precision(); }

	/// Where the region was in the last picture where it was found
	Transform const& Last() const { return last; }

	/// @param guess Where the region probably is, other than what is expected
	/// from how it moved until now
	Step Next(Picture const& picture, std::optional<Transform> const& guess = {});

	/// Tell where the region really was in the last picture
	/// @param wrong Was it found at a wrong place?
	void Correct(Transform const& transform, bool wrong);
};

/// Follow points which don't always move together, such as those of a face or
/// a piece of cloth
class PointsFollower {
	std::vector<Point> points;
	double size;
	Follower::Options options;
	std::vector<Follower> followers;
	/// What is around all points in the last picture, which tells how most of
	/// them move
	std::optional<RegionTracker> whole;
	Transform last_change;

	void TakeWhole(Picture const& picture, std::vector<Point> const& where);
	/// How far each one is from where the others would put it
	std::vector<Point> offsets;
	std::vector<double> precision;
	int hidden = 0;

public:
	struct Step {
		Follower::Status status = Follower::Status::Lost;
		Follower::Reason reason = Follower::Reason::None;
		struct Match {
			/// Is it where it was found, rather than guessed from the others?
			bool found = false;
			Point position;
			double confidence = 0, visible = 0, error = 0;
		};
		std::vector<Match> points;
	};

	/// @param size Size of the square around each point which is looked for
	PointsFollower(Picture const& reference, std::vector<Point> points, double size, Follower::Options const& options);

	/// Get how well the position of each point can be known, see RegionTracker
	std::vector<double> const& Precision() const { return precision; }

	Step Next(Picture const& picture);
};

/// Where a region is in each frame, relative to where it is in one of them
struct Track {
	enum class Source {
		/// Given by the user
		Given,
		Measured,
		/// The region is hidden, and this is guessed from what is around or from
		/// the frames where it isn't
		Guessed,
	};

	struct Position {
		Transform transform;
		Source source = Source::Measured;
		/// See RegionTracker::Match
		double confidence = 1, visible = 1, error = 0;

		/// Is it worth a look, as it may be wrong? The edge of what hides most
		/// of it can be mistaken for one of its own.
		bool IsWeak() const { return source == Source::Guessed || (source == Source::Measured && (confidence < .75 || visible < .55)); }
	};

	/// What was found from a frame on, in one direction
	struct Run {
		/// Each frame up to the last one where the region was found, starting
		/// with the one next to the anchor. Nothing for those where it is hidden.
		std::vector<std::optional<Position>> positions;
		/// Why it ends there, if it isn't because of the range
		Follower::Reason reason = Follower::Reason::None;
	};

	/// A frame in which the position is known, and what was found from there
	struct Anchor {
		Transform transform;
		Run forward, backward;
	};

	std::vector<Point> outline;
	std::map<int, Anchor> anchors;
	/// The anchors tell everything: it goes straight from one to the next
	bool by_hand = false;
	/// With by_hand, stay at each anchor until the next one instead
	bool hold = false;

	/// Get the position in each frame, starting with the one returned
	/// @param smooth About how many frames to average, 0 not to
	std::map<int, Position> Positions(double smooth = 0) const;
};

/// Get the transformation between two others
/// @param corners Points which should move in a straight line
/// @param t From 0 to 1
Transform Interpolate(Transform const& a, Transform const& b, double t, Quad const& corners);

/// Deform the plane such that some points go to where they should, and what is
/// around follows
class Deformation {
	std::vector<Point> from, to;
public:
	Deformation(std::vector<Point> from, std::vector<Point> to) : from(std::move(from)), to(std::move(to)) { }
	Point operator()(Point p) const;
};

/// Get the transformation which moves points the closest to others. Points
/// which don't move like most others have less importance.
/// @return Nothing if there are not enough points for it
std::optional<Transform> Fit(std::vector<Point> const& from, std::vector<Point> const& to, Model model);

}
