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

/// @file track_controller.h
/// @see track_controller.cpp
/// @ingroup video

#pragma once

#include <libaegisub/fs.h>
#include <libaegisub/motion/track.h>
#include <libaegisub/signal.h>

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace agi { struct Context; }
namespace agi::dispatch { class Queue; }

/// Follows things in the video, in the background, and keeps what was found.
/// All functions must be called from the main thread. Positions are in pixels
/// of the video.
class TrackController {
public:
	enum class Kind {
		/// Something which moves as a whole
		Region,
		/// Points which can move differently
		Points
	};

	struct Settings {
		std::string name;
		Kind kind = Kind::Region;
		agi::motion::Model model = agi::motion::Model::Similarity;
		/// Polygon around the region, or the points
		std::vector<agi::motion::Point> points;
		/// Parts of the region to ignore
		std::vector<std::vector<agi::motion::Point>> holes;
		/// Size of the square around each point
		double point_size = 0;
		/// Frame in which the points above are
		int reference = 0;
		int first_frame = 0, last_frame = 0;
		/// Only go from one given position to the next, without looking at the video
		bool by_hand = false;
		/// With by_hand, stay at each position until the next one
		bool hold = false;
		agi::motion::Follower::Options options;
	};

	struct Object {
		int id = 0;
		Settings settings;
		agi::fs::path video;
		int video_width = 0, video_height = 0;

		/// One for a region, one per point otherwise
		std::vector<agi::motion::Track> tracks;
		/// How well the position of each one can be known, see RegionTracker.
		/// Empty until it is.
		std::vector<double> precision;
		/// About how many frames to average
		double smooth = 0;

		/// Frames which were looked at, out of those to look at
		int done = 0, total = 0;
		/// Why it couldn't be done
		std::string error;

		bool Running() const { return done < total; }
		std::vector<std::map<int, agi::motion::Track::Position>> Positions() const;
	};

private:
	struct Run;

	agi::Context *c;
	std::shared_ptr<agi::dispatch::Queue> worker;
	std::map<int, Object> objects;
	int last_id = 0;

	std::map<int, std::vector<int>> copies;

	/// Which one to show in the video display, 0 for the last one
	int shown = 0;

	std::shared_ptr<Run> current;
	std::deque<std::shared_ptr<Run>> waiting;
	agi::signal::Connection video_connection;

	struct Wait;
	std::vector<std::shared_ptr<Wait>> waits;

	/// Something about an object has changed, or it was deleted
	agi::signal::Signal<int> AnnounceChanged;

	Object& Create(Settings settings);
	void Add(int id, int anchor, int direction, int count);
	void StartNext();
	void RequestFrames();
	void End(std::string error = "");
	void OnVideoChanged();
	void Changed(int id);
	void Stop(int id);
	void StopBefore(int id, int frame);

public:
	TrackController(agi::Context *c);
	~TrackController();

	/// Start to follow something
	/// @return ID of the new object
	int Track(Settings settings);

	/// Tell where something is, instead of following it
	/// @param where Transformations from the reference frame, for each track, in
	/// some of the frames
	/// @return ID of the new object
	int Place(Settings settings, std::map<int, std::vector<agi::motion::Transform>> const& where);

	/// Tell where something really is in a frame, and follow it again from there
	/// unless it is placed by hand
	/// @param transforms From the reference frame, for each track
	void Correct(int id, int frame, std::vector<agi::motion::Transform> transforms);

	/// Get an object, or nullptr if there isn't one with this ID
	Object *Find(int id);
	std::map<int, Object> const& Objects() const { return objects; }

	/// Call a function once there is nothing left to do for an object
	/// @param limit How long to wait at most, in milliseconds
	void WhenDone(int id, int limit, std::function<void ()> function);

	void SetSmoothing(int id, double frames);

	/// Lines which were made from others to follow something, by ID
	std::map<int, std::vector<int>>& Copies() { return copies; }
	void Delete(int id);

	/// Was this followed in the video which is open?
	bool IsForCurrentVideo(Object const& object) const;

	/// Choose which object the video display shows
	void Show(int id);
	/// Get the object to show, or nullptr if there isn't one for this video
	Object *Shown();

	DEFINE_SIGNAL_ADDERS(AnnounceChanged, AddChangeListener)
};
