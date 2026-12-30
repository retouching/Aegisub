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

/// @file track_controller.cpp
/// @brief Follow things in the video
/// @ingroup video

#include "track_controller.h"

#include "async_video_provider.h"
#include "include/aegisub/context.h"
#include "project.h"
#include "video_frame.h"

#include <libaegisub/dispatch.h>

#include <algorithm>
#include <atomic>

#include <wx/timer.h>

using namespace agi::motion;

/// What is left to do from an anchor in one direction
struct TrackController::Run {
	// These don't change once it has started
	int id;
	int anchor;
	int direction;
	Settings settings;
	std::vector<Transform> start;

	/// Set when it is no use to go on
	std::atomic<bool> stopped = false;

	// These are only for the main thread
	/// Null once the controller is gone or has given up
	TrackController *controller = nullptr;
	/// Number of frames after the one of the anchor
	int count;
	/// Frames which were asked, and which were looked at
	int requested = 0, processed = 0;
	/// How many frames to get in advance. Going backwards, they are in
	/// chunks, as videos can only be decoded forwards.
	int ahead = 4;

	// These are only for the worker
	std::map<int, std::shared_ptr<const VideoFrame>> frames;
	int next = 0;
	std::optional<Follower> follower;
	std::optional<PointsFollower> points;
	/// Frames in a row where it is hidden
	int hidden = 0;

	/// What was found in a frame
	struct Result {
		/// For each track, the frames which are now known
		std::vector<std::vector<std::optional<Track::Position>>> positions;
		std::vector<double> precision;
		Follower::Reason reason = Follower::Reason::None;
		bool lost = false;
	};

	void Begin(Picture const& picture, Result& result);
	void Follow(Picture const& picture, Result& result);
	/// @return Whether there was a frame to look at
	bool Process(std::shared_ptr<Run> const& self);
	void Give(std::shared_ptr<Run> const& self, int frame, std::shared_ptr<const VideoFrame> picture);
};

namespace {
Picture View(VideoFrame const& frame) {
	auto pitch = static_cast<std::ptrdiff_t>(frame.pitch);
	auto data = frame.data.data();
	if (frame.flipped)
		return {data + (frame.height - 1) * pitch, -pitch, static_cast<int>(frame.width), static_cast<int>(frame.height)};
	return {data, pitch, static_cast<int>(frame.width), static_cast<int>(frame.height)};
}

std::vector<Point> Apply(Transform const& transform, std::vector<Point> points) {
	for (auto& p : points) p = transform(p);
	return points;
}
}

void TrackController::Run::Begin(Picture const& picture, Result& result) {
	if (settings.kind == Kind::Region) {
		std::vector<std::vector<Point>> holes;
		for (auto const& hole : settings.holes) holes.push_back(Apply(start[0], hole));
		follower.emplace(picture, Apply(start[0], settings.points), std::move(holes), settings.model, settings.options);
		result.precision = {follower->Precision()};
	}
	else {
		std::vector<Point> where;
		for (size_t i = 0; i < start.size(); ++i) where.push_back(start[i](settings.points[i]));
		points.emplace(picture, std::move(where), settings.point_size, settings.options);
		result.precision = points->Precision();
	}
}

void TrackController::Run::Follow(Picture const& picture, Result& result) {
	std::vector<std::optional<Track::Position>> found;
	Follower::Status status;
	if (follower) {
		auto step = follower->Next(picture);
		status = step.status;
		result.reason = step.reason;
		found.push_back(Track::Position{step.match.transform * start[0], Track::Source::Measured, step.match.confidence, step.match.visible, step.match.error});
	}
	else {
		auto step = points->Next(picture);
		status = step.status;
		result.reason = step.reason;
		for (size_t i = 0; i < start.size(); ++i) {
			auto const& point = step.points[i];
			found.push_back(Track::Position{
				Transform::Translation(point.position - settings.points[i]),
				point.found ? Track::Source::Measured : Track::Source::Guessed,
				point.confidence, point.visible, point.error
			});
		}
	}

	if (status == Follower::Status::Lost)
		result.lost = true;
	else if (status == Follower::Status::Hidden)
		++hidden;
	else {
		for (auto const& position : found) {
			result.positions.emplace_back(hidden);
			result.positions.back().push_back(position);
		}
		hidden = 0;
	}
}

bool TrackController::Run::Process(std::shared_ptr<Run> const& self) {
	auto it = frames.find(anchor + next * direction);
	if (it == frames.end()) return false;
	auto frame = std::move(it->second);
	frames.erase(it);

	Result result;
	if (next == 0)
		Begin(View(*frame), result);
	else
		Follow(View(*frame), result);
	++next;
	if (result.lost) stopped = true;

	agi::dispatch::Main().Async([self, result = std::move(result)] {
		auto controller = self->controller;
		if (!controller) return;
		auto object = controller->Find(self->id);
		if (!object) return;

		++self->processed;
		++object->done;
		if (self->anchor == self->settings.reference && !result.precision.empty()) object->precision = result.precision;
		for (size_t i = 0; i < object->tracks.size(); ++i) {
			auto& anchor = object->tracks[i].anchors[self->anchor];
			auto& run = self->direction > 0 ? anchor.forward : anchor.backward;
			if (!result.positions.empty())
				run.positions.insert(run.positions.end(), result.positions[i].begin(), result.positions[i].end());
			run.reason = result.reason;
		}

		if (result.lost || self->processed > self->count)
			controller->End();
		else {
			controller->RequestFrames();
			controller->Changed(self->id);
		}
	});
	return true;
}

void TrackController::Run::Give(std::shared_ptr<Run> const& self, int frame, std::shared_ptr<const VideoFrame> picture) {
	if (stopped) return;
	frames[frame] = std::move(picture);
	while (!stopped && Process(self));
}

struct TrackController::Wait {
	int id;
	std::function<void ()> function;
	wxTimer timer;
};

TrackController::TrackController(agi::Context *c)
: c(c)
, worker(agi::dispatch::Create())
, video_connection(c->project->AddVideoProviderListener(&TrackController::OnVideoChanged, this))
{
}

TrackController::~TrackController() {
	if (current) {
		current->stopped = true;
		current->controller = nullptr;
	}
}

std::vector<std::map<int, Track::Position>> TrackController::Object::Positions() const {
	std::vector<std::map<int, Track::Position>> ret;
	for (auto const& track : tracks) ret.push_back(track.Positions(smooth));
	return ret;
}

TrackController::Object& TrackController::Create(Settings settings) {
	auto provider = c->project->VideoProvider();
	Object object;
	object.id = ++last_id;
	object.settings = std::move(settings);
	object.video = c->project->VideoName();
	object.video_width = provider->GetWidth();
	object.video_height = provider->GetHeight();
	auto const& set = object.settings;

	if (set.kind == Kind::Region)
		object.tracks.push_back({set.points, {}});
	else {
		double half = set.point_size / 2;
		for (auto p : set.points) {
			auto square = Corners({p.x - half, p.y - half, p.x + half, p.y + half});
			object.tracks.push_back({{square.begin(), square.end()}, {}});
		}
	}
	for (auto& track : object.tracks) {
		track.anchors[set.reference] = {};
		track.by_hand = set.by_hand;
		track.hold = set.hold;
	}
	return objects[object.id] = std::move(object);
}

int TrackController::Track(Settings settings) {
	int reference = settings.reference, first = settings.first_frame, last = settings.last_frame;
	int id = Create(std::move(settings)).id;
	Add(id, reference, 1, last - reference);
	if (first < reference) Add(id, reference, -1, reference - first);
	StartNext();
	return id;
}

int TrackController::Place(Settings settings, std::map<int, std::vector<Transform>> const& where) {
	settings.by_hand = true;
	settings.first_frame = where.begin()->first;
	settings.last_frame = where.rbegin()->first;
	auto& object = Create(std::move(settings));
	for (auto const& [frame, transforms] : where) {
		for (size_t i = 0; i < object.tracks.size(); ++i) object.tracks[i].anchors[frame] = {transforms[i], {}, {}};
	}
	Changed(object.id);
	return object.id;
}

void TrackController::Correct(int id, int frame, std::vector<Transform> transforms) {
	auto& object = objects.at(id);
	if (object.settings.by_hand) {
		for (size_t i = 0; i < object.tracks.size(); ++i) object.tracks[i].anchors[frame] = {transforms[i], {}, {}};
		object.settings.first_frame = std::min(object.settings.first_frame, frame);
		object.settings.last_frame = std::max(object.settings.last_frame, frame);
		return Changed(id);
	}
	object.error.clear();
	StopBefore(id, frame);
	int first = object.settings.first_frame, last = object.settings.last_frame;
	for (size_t i = 0; i < object.tracks.size(); ++i) {
		auto& anchors = object.tracks[i].anchors;
		anchors[frame] = {transforms[i], {}, {}};
		auto it = anchors.find(frame);
		if (it != anchors.begin()) first = std::prev(it)->first + 1;
		if (std::next(it) != anchors.end()) last = std::next(it)->first - 1;
	}
	if (last > frame) Add(id, frame, 1, last - frame);
	if (first < frame) Add(id, frame, -1, frame - first);
	StartNext();
	Changed(id);
}

void TrackController::Add(int id, int anchor, int direction, int count) {
	auto& object = objects.at(id);
	auto run = std::make_shared<Run>();
	run->id = id;
	run->anchor = anchor;
	run->direction = direction;
	run->count = count;
	run->settings = object.settings;
	run->controller = this;
	for (auto const& track : object.tracks) run->start.push_back(track.anchors.at(anchor).transform);
	if (direction < 0) {
		constexpr int memory = 192 << 20;
		run->ahead = std::clamp(memory / std::max(1, object.video_width * object.video_height * 4), 4, 24);
	}
	if (!object.Running()) object.done = object.total = 0;
	object.total += count + 1;
	waiting.push_back(std::move(run));
}

void TrackController::StartNext() {
	if (current || waiting.empty()) return;
	current = std::move(waiting.front());
	waiting.pop_front();
	RequestFrames();
}

void TrackController::RequestFrames() {
	auto run = current;
	auto provider = c->project->VideoProvider();
	if (!provider) return End("The video was closed before the end.");

	auto request = [&](int frame) {
		provider->RenderAsync({
			.frame = frame,
			.time = static_cast<double>(c->project->Timecodes().TimeAtFrame(frame)),
			.video = true,
			.subtitles = false,
			.replacement = nullptr
		}, [run, frame, worker = worker](std::shared_ptr<const VideoFrame> picture, std::string const& error) {
			if (run->stopped) return;
			if (picture)
				return worker->Async([=] { run->Give(run, frame, picture); });
			run->stopped = true;
			agi::dispatch::Main().Async([=] {
				if (run->controller) run->controller->End(error.empty() ? "Could not read the video." : error);
			});
		});
	};

	int total = run->count + 1;
	if (run->direction > 0) {
		while (run->requested < total && run->requested - run->processed < run->ahead)
			request(run->anchor + run->requested++);
	}
	else if (run->requested == run->processed) {
		int size = std::min(run->ahead, total - run->requested);
		run->requested += size;
		for (int i = 1; i <= size; ++i) request(run->anchor - run->requested + i);
	}
}

void TrackController::End(std::string error) {
	auto run = std::move(current);
	current.reset();
	run->stopped = true;
	run->controller = nullptr;
	if (auto object = Find(run->id)) {
		object->done += run->count + 1 - run->processed;
		if (!error.empty()) object->error = std::move(error);
	}
	StartNext();
	Changed(run->id);
}

void TrackController::OnVideoChanged() {
	std::string error = "The video was closed before the end.";
	for (auto const& run : waiting) {
		auto& object = objects.at(run->id);
		object.done += run->count + 1;
		object.error = error;
	}
	waiting.clear();
	if (current) End(error);
}

void TrackController::Stop(int id) {
	std::erase_if(waiting, [&](auto const& run) { return run->id == id; });
	if (current && current->id == id) End();
}

/// Don't follow an object further than a frame, as it is known where it is there
void TrackController::StopBefore(int id, int frame) {
	auto& object = objects.at(id);
	auto shorten = [&](Run& run) {
		int distance = (frame - run.anchor) * run.direction;
		if (run.id != id || distance < 0 || distance > run.count) return false;
		// What was found from this very frame is replaced
		object.total -= run.count + 1 - distance;
		object.done -= std::max(0, run.processed - distance);
		run.count = distance - 1;
		return run.processed >= distance;
	};
	std::erase_if(waiting, [&](auto const& run) { return shorten(*run); });
	if (current && shorten(*current)) {
		current->stopped = true;
		current->controller = nullptr;
		current.reset();
	}
}

TrackController::Object *TrackController::Find(int id) {
	auto it = objects.find(id);
	return it == objects.end() ? nullptr : &it->second;
}

void TrackController::Changed(int id) {
	AnnounceChanged(id);
	auto object = Find(id);
	if (object && object->Running()) return;

	std::vector<std::shared_ptr<Wait>> done;
	std::erase_if(waits, [&](auto const& wait) {
		if (wait->id == id) done.push_back(wait);
		return wait->id == id;
	});
	for (auto const& wait : done) {
		wait->timer.Stop();
		wait->function();
	}
}

void TrackController::WhenDone(int id, int limit, std::function<void ()> function) {
	auto object = Find(id);
	if (!object || !object->Running()) return function();

	auto wait = std::make_shared<Wait>();
	wait->id = id;
	wait->function = std::move(function);
	wait->timer.Bind(wxEVT_TIMER, [this, waiting = wait.get()](wxTimerEvent&) {
		auto it = std::ranges::find(waits, waiting, &std::shared_ptr<Wait>::get);
		if (it == waits.end()) return;
		auto wait = std::move(*it);
		waits.erase(it);
		wait->function();
		// The timer can't be destroyed while it calls this
		agi::dispatch::Main().Async([wait] { });
	});
	wait->timer.StartOnce(limit);
	waits.push_back(std::move(wait));
}

void TrackController::SetSmoothing(int id, double frames) {
	objects.at(id).smooth = frames;
	Changed(id);
}

void TrackController::Delete(int id) {
	Stop(id);
	objects.erase(id);
	Changed(id);
}

bool TrackController::IsForCurrentVideo(Object const& object) const {
	auto provider = c->project->VideoProvider();
	return provider && c->project->VideoName() == object.video
		&& provider->GetWidth() == object.video_width && provider->GetHeight() == object.video_height;
}

void TrackController::Show(int id) {
	shown = id;
	AnnounceChanged(id);
}

TrackController::Object *TrackController::Shown() {
	auto object = Find(shown);
	if (!object && !objects.empty()) object = &objects.rbegin()->second;
	return object && IsForCurrentVideo(*object) ? object : nullptr;
}
