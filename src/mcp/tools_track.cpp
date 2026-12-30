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

/// @file tools_track.cpp
/// @brief MCP tools which follow things in the video
/// @ingroup mcp

#include "edit_lines.h"
#include "request.h"

#include "../async_video_provider.h"
#include "../command/command.h"
#include "../compat.h"
#include "../include/aegisub/context.h"
#include "../line_follower.h"
#include "../project.h"
#include "../subs_controller.h"
#include "../track_controller.h"
#include "../video_controller.h"
#include "../video_display.h"
#include "../video_frame.h"
#include "../visual_tool_track.h"

#include <libaegisub/ass/drawing.h>
#include <libaegisub/format.h>
#include <libaegisub/image.h>
#include <libaegisub/json.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>

namespace mcp {
namespace {
using namespace agi::motion;
using agi::mcp::GetArgument;
using Object = TrackController::Object;
using Kind = TrackController::Kind;
using Positions = std::map<int, Track::Position>;

/// How long to wait for the video to be analyzed. Clients give up after a while.
constexpr int WaitLimit = 40000;

/// From the script's coordinates to pixels of the video, and back
struct Scale {
	double x, y;

	explicit Scale(agi::Context *c) {
		int width, height;
		c->ass->GetResolution(width, height);
		x = static_cast<double>(Video(c).GetWidth()) / width;
		y = static_cast<double>(Video(c).GetHeight()) / height;
	}
	Point ToVideo(Point p) const { return {p.x * x, p.y * y}; }
	Point ToScript(Point p) const { return {p.x / x, p.y / y}; }
	/// The same for lengths
	double Length(double script) const { return script * std::sqrt(x * y); }
};

double Round(double value, double precision = 100) { return std::round(value * precision) / precision; }

std::vector<Point> GetPoints(std::vector<double> const& numbers, std::string const& name, Scale const& scale) {
	if (numbers.size() % 2)
		throw ToolError(agi::format("%s needs two numbers for each point.", name));
	std::vector<Point> points;
	for (size_t i = 0; i < numbers.size(); i += 2) points.push_back(scale.ToVideo({numbers[i], numbers[i + 1]}));
	return points;
}

Object& FindTrack(Request const& request, int id) {
	if (auto object = request.c->trackController->Find(id)) return *object;
	throw ToolError(agi::format("There is no track %d. Use list_tracks to see those there are.", id));
}

Object& FindTrack(Request const& request) { return FindTrack(request, *request.Get<int>("id")); }

/// Check that the video is still the one which was tracked
void CheckVideo(agi::Context *c, Object const& object) {
	Video(c);
	if (!c->trackController->IsForCurrentVideo(object))
		throw ToolError("This was tracked in another video, which has to be opened first.");
}

const char *Name(Model model) {
	switch (model) {
		case Model::Position:         return "position";
		case Model::PositionScale:    return "position_scale";
		case Model::PositionRotation: return "position_rotation";
		case Model::Similarity:       return "similarity";
		case Model::Affine:           return "affine";
		case Model::Perspective:      return "perspective";
	}
	return "";
}

Model GetModel(std::string const& name) {
	for (auto model : {Model::Position, Model::PositionScale, Model::PositionRotation, Model::Affine, Model::Perspective}) {
		if (name == Name(model)) return model;
	}
	return Model::Similarity;
}

const char *Describe(Follower::Reason reason) {
	switch (reason) {
		case Follower::Reason::SceneChange:  return "the scene changes";
		case Follower::Reason::OutOfPicture: return "it leaves the picture";
		case Follower::Reason::NotFound:     return "it can't be recognized any longer. It may be hidden, blurry or too different";
		case Follower::Reason::None:         break;
	}
	return "";
}

/// Describe numbers in ascending order as ranges, such as 1-4, 8
/// @param limit How many ranges to describe at most
std::string Ranges(std::vector<int> const& numbers, int limit = 20) {
	std::string ranges;
	for (size_t i = 0; i < numbers.size(); ) {
		size_t end = i;
		while (end + 1 < numbers.size() && numbers[end + 1] == numbers[end] + 1) ++end;
		if (!ranges.empty()) ranges += ", ";
		if (limit-- == 0) return ranges + "...";
		ranges += i == end ? std::to_string(numbers[i]) : agi::format("%d-%d", numbers[i], numbers[end]);
		i = end + 1;
	}
	return ranges;
}

/// Tell what a track is and how it went
json::Object Summary(Object const& object, std::vector<Positions> const& all) {
	json::Object ret;
	ret["id"] = object.id;
	if (!object.settings.name.empty()) ret["name"] = object.settings.name;
	bool region = object.settings.kind == Kind::Region;
	ret["kind"] = region ? "region" : "points";
	if (region) ret["model"] = Name(object.settings.model);
	auto const& anchors = object.tracks[0].anchors;
	if (object.settings.by_hand) {
		std::vector<int> given;
		for (auto const& [frame, anchor] : anchors) given.push_back(frame);
		ret["by_hand"] = true;
		if (object.settings.hold) ret["hold"] = true;
		ret["given_in_frames"] = Ranges(given);
	}
	else
		ret["given_in_frame"] = object.settings.reference;
	if (object.Running()) {
		ret["state"] = "running";
		ret["progress"] = agi::format("%d of %d frames", object.done, object.total);
	}
	else
		ret["state"] = object.error.empty() ? "done" : "failed";
	if (!object.error.empty()) ret["error"] = object.error;
	if (object.smooth > 0) ret["smoothed_over_frames"] = object.smooth;

	if (anchors.size() > 1 && !object.settings.by_hand) {
		std::vector<int> corrected;
		for (auto const& [frame, anchor] : anchors) {
			if (frame != object.settings.reference) corrected.push_back(frame);
		}
		ret["corrected_in_frames"] = Ranges(corrected);
	}

	// The same frames are known for all points
	auto const& positions = all[0];
	ret["first_frame"] = positions.begin()->first;
	ret["last_frame"] = positions.rbegin()->first;
	if (object.settings.by_hand) return ret;
	auto end = [&](const char *name, int frame, int wanted, Follower::Reason reason) {
		if (frame == wanted || object.Running() || reason == Follower::Reason::None) return;
		ret[name] = agi::format("Frame %d is the last one it was found in, as %s.", frame, Describe(reason));
	};
	end("stopped_before_start", positions.begin()->first, object.settings.first_frame, anchors.begin()->second.backward.reason);
	end("stopped_before_end", positions.rbegin()->first, object.settings.last_frame, anchors.rbegin()->second.forward.reason);

	std::set<int> weak;
	for (auto const& each : all) {
		for (auto const& [frame, position] : each) {
			if (position.IsWeak()) weak.insert(frame);
		}
	}
	if (region) {
		// Where it is hidden, the position is guessed and there is nothing to
		// be confident in: this is among the frames to check
		double sum = 0, lowest = 1;
		int count = 0;
		for (auto const& [frame, position] : positions) {
			if (position.source == Track::Source::Guessed) continue;
			++count;
			sum += position.confidence;
			lowest = std::min(lowest, position.confidence);
		}
		ret["mean_confidence"] = Round(sum / count);
		ret["lowest_confidence"] = Round(lowest);
	}
	if (!weak.empty()) ret["frames_to_check"] = Ranges({weak.begin(), weak.end()});

	// What there is to recognize, regardless of how it went
	std::vector<int> poor;
	for (size_t i = 0; i < object.precision.size(); ++i) {
		if (!(object.precision[i] < .15)) poor.push_back(static_cast<int>(i) + 1);
	}
	if (!poor.empty()) {
		if (region)
			ret["warning"] = "The region doesn't have enough details to know its position precisely. Choose a larger one, one with corners rather than only parallel edges, or a simpler model.";
		else
			ret["warning"] = "There aren't enough details around points " + Ranges(poor) + ", counted from 1. Move them to corners or remove them.";
	}
	return ret;
}

json::Object Summary(Object const& object) { return Summary(object, object.Positions()); }

Point Center(std::vector<Point> const& points) {
	auto bounds = GetBounds(points);
	return {(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
}

/// Pick some items, evenly spread, with the first and last ones
template<typename T>
std::vector<T> Spread(std::vector<T> const& items, size_t count) {
	if (items.size() <= count) return items;
	if (count == 1) return {items[items.size() / 2]};
	std::vector<T> ret;
	for (size_t i = 0; i < count; ++i) ret.push_back(items[i * (items.size() - 1) / (count - 1)]);
	return ret;
}

/// End a call once a track is done, or tell that it goes on
void FinishWhenDone(std::shared_ptr<Request> const& request, int id, std::function<json::Object (Object const&)> const& describe) {
	auto controller = request->c->trackController.get();
	controller->WhenDone(id, WaitLimit, [=] {
		auto object = controller->Find(id);
		if (!object) return request->Fail("The track was deleted.");
		try {
			request->Finish(JsonResult(describe(*object)));
		}
		catch (agi::Exception const& e) {
			request->Fail(e.GetMessage());
		}
	});
}

/// Read what is common to all kinds of tracks
TrackController::Settings GetSettings(Request const& request, Scale const& scale) {
	auto c = request.c;
	TrackController::Settings settings;
	settings.name = request.Get<std::string>("name").value_or("");
	settings.reference = CheckFrame(c, request.Get<int>("frame").value_or(c->videoController->GetFrameN()));

	auto first = request.Get<int>("first_frame"), last = request.Get<int>("last_frame");
	if (auto id = request.Get<int>("line_id")) {
		auto line = request.FindLine(*id);
		auto const& timecodes = c->project->Timecodes();
		if (!first) first = timecodes.FrameAtTime(line->Start, agi::vfr::START);
		if (!last) last = std::min(timecodes.FrameAtTime(line->End, agi::vfr::END), Video(c).GetFrameCount() - 1);
	}
	if (!first || !last)
		throw ToolError("Give the first and last frames to look at, or a line_id.");
	settings.first_frame = CheckFrame(c, *first);
	settings.last_frame = CheckFrame(c, *last);
	if (settings.reference < settings.first_frame || settings.reference > settings.last_frame)
		throw ToolError(agi::format("Frame %d, in which the position is given, isn't within the frames to look at, %d to %d.", settings.reference, *first, *last));
	if (settings.last_frame - settings.first_frame > 20000)
		throw ToolError("That is too many frames. Track each scene on its own.");

	auto& options = settings.options;
	options.search = std::max(16., Video(c).GetHeight() / 30.);
	if (auto search = request.Get<double>("search")) options.search = scale.Length(*search);
	options.max_hidden = request.Get<int>("max_hidden").value_or(options.max_hidden);
	return settings;
}

void Start(std::shared_ptr<Request> const& request, TrackController::Settings settings) {
	int id = request->c->trackController->Track(std::move(settings));
	FinishWhenDone(request, id, [](Object const& object) { return Summary(object); });
}

void TrackRegion(std::shared_ptr<Request> const& request) {
	Scale scale(request->c);
	auto settings = GetSettings(*request, scale);
	settings.model = GetModel(request->Get<std::string>("model").value_or(""));

	auto numbers = request->Get<std::vector<double>>("points");
	auto region = agi::json_util::find(request->Arguments(), "region");
	if (!!numbers == !!region) throw ToolError("Give either a region or points.");
	if (numbers)
		settings.points = GetPoints(*numbers, "points", scale);
	else {
		auto get = [&](const char *name) { return *GetArgument<double>(*region, name); };
		double x = get("x"), y = get("y");
		auto from = scale.ToVideo({x, y}), to = scale.ToVideo({x + get("width"), y + get("height")});
		auto corners = Corners({from.x, from.y, to.x, to.y});
		settings.points.assign(corners.begin(), corners.end());
	}

	auto bounds = GetBounds(settings.points);
	auto& video = Video(request->c);
	if (bounds.right <= 0 || bounds.bottom <= 0 || bounds.left >= video.GetWidth() || bounds.top >= video.GetHeight())
		throw ToolError("The region is outside of the video.");
	if (std::min(bounds.right - bounds.left, bounds.bottom - bounds.top) < 6 || std::abs(Area(settings.points)) < 64)
		throw ToolError("The region is too small to be recognized. It needs at least 6 pixels of the video in each direction.");

	if (auto holes = agi::json_util::find(request->Arguments(), "exclude")) {
		for (auto const& hole : static_cast<json::Array const&>(*holes)) {
			std::vector<double> hole_numbers;
			for (auto const& number : static_cast<json::Array const&>(hole)) {
				if (agi::json_util::type_of(number) == agi::json_util::Type::Integer)
					hole_numbers.push_back(static_cast<double>(static_cast<json::Integer const&>(number)));
				else
					hole_numbers.push_back(static_cast<json::Double const&>(number));
			}
			settings.holes.push_back(GetPoints(hole_numbers, "exclude", scale));
		}
	}
	Start(request, std::move(settings));
}

void TrackPoints(std::shared_ptr<Request> const& request) {
	Scale scale(request->c);
	auto settings = GetSettings(*request, scale);
	settings.kind = Kind::Points;
	settings.points = GetPoints(*request->Get<std::vector<double>>("points"), "points", scale);
	auto size = request->Get<double>("size");
	settings.point_size = size ? scale.Length(*size) : std::max(21., Video(request->c).GetHeight() / 36.);

	auto& video = Video(request->c);
	double margin = settings.point_size / 4;
	for (auto p : settings.points) {
		if (p.x < margin || p.y < margin || p.x > video.GetWidth() - margin || p.y > video.GetHeight() - margin) {
			auto script = scale.ToScript(p);
			throw ToolError(agi::format("The point %g,%g isn't well within the video.", script.x, script.y));
		}
	}
	Start(request, std::move(settings));
}

json::Object PlaceTrack(Request& request) {
	auto c = request.c;
	Scale scale(c);
	std::map<int, std::vector<Point>> where;
	TrackController::Settings settings;
	settings.name = request.Get<std::string>("name").value_or("");
	settings.hold = request.Get<bool>("hold").value_or(false);
	size_t count = 0;
	for (json::Object const& position : static_cast<json::Array const&>(*agi::json_util::find(request.Arguments(), "positions"))) {
		int frame = CheckFrame(c, *GetArgument<int>(position, "frame"));
		auto points = GetPoints(*GetArgument<std::vector<double>>(position, "points"), "points", scale);
		if (where.empty()) {
			settings.reference = frame;
			count = points.size();
		}
		if (points.size() != count && (!settings.hold || std::min(points.size(), count) < 3))
			throw ToolError(agi::format("There are %d points in frame %d, but %d in frame %d. It needs the same ones in each frame.",
				points.size(), frame, count, settings.reference));
		count = std::max(count, points.size());
		if (!where.emplace(frame, std::move(points)).second)
			throw ToolError(agi::format("Frame %d is there twice.", frame));
	}
	if (where.rbegin()->first - where.begin()->first > 20000)
		throw ToolError("That is too many frames.");
	if (auto last = request.Get<int>("last_frame")) {
		CheckFrame(c, *last);
		if (!settings.hold) throw ToolError("Without hold, it stops at the last position. Give the one it has in last_frame.");
		if (*last < where.rbegin()->first) throw ToolError(agi::format("There is a position after last_frame, in frame %d.", where.rbegin()->first));
		where.try_emplace(*last, where.rbegin()->second);
	}
	if (where.size() < 2) throw ToolError("Give at least two positions, or use hold and last_frame for something which doesn't move.");
	// Each drawing can have its own number of points: the last one is there
	// several times in the others
	for (auto& [frame, points] : where) points.resize(count, points.back());
	settings.points = where.at(settings.reference);

	// The four corners of something flat tell its perspective. Anything else
	// can change its shape.
	std::map<int, std::vector<Transform>> transforms;
	auto quad = [](std::vector<Point> const& points) { return agi::motion::Quad{points[0], points[1], points[2], points[3]}; };
	bool flat = settings.points.size() == 4 && std::ranges::all_of(where, [&](auto const& each) {
		return agi::motion::IsConvex(quad(each.second), quad(settings.points));
	});
	for (auto const& [frame, points] : where) {
		auto& each = transforms[frame];
		if (flat) {
			auto transform = Transform::FromQuads(quad(settings.points), quad(points));
			if (!transform) throw ToolError(agi::format("The points of frame %d can't be the corners of something flat.", frame));
			each.push_back(*transform);
		}
		else {
			for (size_t i = 0; i < points.size(); ++i) each.push_back(Transform::Translation(points[i] - settings.points[i]));
		}
	}
	settings.kind = flat ? Kind::Region : Kind::Points;
	settings.model = Model::Perspective;
	settings.point_size = std::max(21., Video(c).GetHeight() / 36.);
	int id = c->trackController->Place(std::move(settings), transforms);
	return JsonResult(Summary(*c->trackController->Find(id)));
}

json::Object ListTracks(Request& request) {
	json::Array tracks;
	for (auto const& [id, object] : request.c->trackController->Objects()) tracks.push_back(Summary(object));
	json::Object result;
	result["tracks"] = std::move(tracks);
	return JsonResult(result);
}

json::Array DescribePoints(std::vector<Point> const& points, Scale const& scale) {
	json::Array ret;
	for (auto p : points) {
		auto script = scale.ToScript(p);
		ret.push_back(Round(script.x));
		ret.push_back(Round(script.y));
	}
	return ret;
}

/// Get where the points something was given with are in a frame
std::vector<Point> PointsAt(Object const& object, std::vector<Positions> const& all, int frame) {
	std::vector<Point> points = object.settings.points;
	for (size_t i = 0; i < points.size(); ++i) {
		auto const& positions = all[object.settings.kind == Kind::Region ? 0 : i];
		points[i] = positions.at(frame).transform(points[i]);
	}
	return points;
}

void GetTrack(std::shared_ptr<Request> const& request) {
	auto& object = FindTrack(*request);
	CheckVideo(request->c, object);
	FinishWhenDone(request, object.id, [request](Object const& object) {
		Scale scale(request->c);
		auto all = object.Positions();
		auto result = Summary(object, all);

		std::vector<int> frames;
		int from = request->Get<int>("from_frame").value_or(0), to = request->Get<int>("to_frame").value_or(1 << 30);
		for (auto const& [frame, position] : all[0]) {
			if (frame >= from && frame <= to) frames.push_back(frame);
		}
		int count = request->Get<int>("count").value_or(25);
		if (count == 0) return result;

		bool region = object.settings.kind == Kind::Region;
		bool corners = request->Get<bool>("corners").value_or(false) || object.settings.model >= Model::Affine;
		auto center = Center(object.settings.points);
		json::Array entries;
		for (int frame : Spread(frames, count)) {
			json::Object entry;
			entry["frame"] = frame;
			if (region) {
				auto const& position = all[0].at(frame);
				auto where = scale.ToScript(position.transform(center));
				entry["x"] = Round(where.x);
				entry["y"] = Round(where.y);
				if (object.settings.model != Model::Position) {
					auto d = position.transform.Derivative(center);
					entry["scale"] = Round(position.transform.Scale(center), 10000);
					// Counterclockwise, as in \frz
					entry["rotation"] = Round(-std::atan2(d[2] - d[1], d[0] + d[3]) * 180 / std::numbers::pi);
				}
				if (corners) entry["outline"] = DescribePoints(PointsAt(object, all, frame), scale);
				if (position.source == Track::Source::Guessed)
					entry["guessed"] = true;
				else if (position.source == Track::Source::Measured) {
					entry["confidence"] = Round(position.confidence);
					if (position.visible < .8) entry["visible"] = Round(position.visible);
				}
			}
			else {
				entry["points"] = DescribePoints(PointsAt(object, all, frame), scale);
				std::vector<int> guessed;
				for (size_t i = 0; i < all.size(); ++i) {
					if (all[i].at(frame).source == Track::Source::Guessed) guessed.push_back(static_cast<int>(i) + 1);
				}
				if (!guessed.empty()) entry["guessed_points"] = Ranges(guessed);
			}
			entries.push_back(std::move(entry));
		}
		result["frames"] = std::move(entries);
		return result;
	});
}

/// Draw what was tracked on a picture
/// @param unit Pixels of the image per pixel of the video
void DrawOutline(agi::Image& image, Object const& object, std::vector<Positions> const& all, int frame, Point origin, double unit) {
	auto line = [&](Point a, Point b, agi::Rgb color) {
		a = (a - origin) * unit;
		b = (b - origin) * unit;
		// Two pixels wide, with a dark edge on both sides
		bool flat = std::abs(b.x - a.x) > std::abs(b.y - a.y);
		for (int offset : {-2, 1, -1, 0}) {
			double x = flat ? -.5 : offset, y = flat ? offset : -.5;
			image.Line(a.x + x, a.y + y, b.x + x, b.y + y, offset == -2 || offset == 1 ? agi::Rgb{0, 0, 0} : color);
		}
	};
	auto color = [](Track::Position const& position) -> agi::Rgb {
		if (position.source == Track::Source::Guessed) return {255, 40, 40};
		if (position.IsWeak()) return {255, 220, 0};
		return {0, 255, 80};
	};

	auto points = PointsAt(object, all, frame);
	if (object.settings.kind == Kind::Region) {
		auto shade = color(all[0].at(frame));
		for (size_t i = 0; i < points.size(); ++i) line(points[i], points[(i + 1) % points.size()], shade);
		auto center = all[0].at(frame).transform(Center(object.settings.points));
		double size = 4 / unit;
		line(center - Point{size, 0}, center + Point{size, 0}, shade);
		line(center - Point{0, size}, center + Point{0, size}, shade);
		return;
	}
	for (size_t i = 0; i < points.size(); ++i) {
		auto shade = color(all[i].at(frame));
		if (object.settings.by_hand && points.size() > 2) line(points[i], points[(i + 1) % points.size()], shade);
		double size = 5 / unit;
		line(points[i] - Point{size, 0}, points[i] + Point{size, 0}, shade);
		line(points[i] - Point{0, size}, points[i] + Point{0, size}, shade);
	}
}

void ViewTrack(std::shared_ptr<Request> const& request) {
	auto c = request->c;
	auto& object = FindTrack(*request);
	CheckVideo(c, object);
	if (object.Running()) throw ToolError("This is still being tracked. Use get_track to wait for it.");

	// The object may change or be deleted while the frames are rendered
	auto shared = std::make_shared<const std::pair<Object, std::vector<Positions>>>(object, object.Positions());
	auto const& all = shared->second;
	std::vector<int> known;
	for (auto const& [frame, position] : all[0]) known.push_back(frame);
	std::vector<int> frames;
	if (auto asked = request->Get<std::vector<int>>("frames")) {
		for (int frame : *asked) {
			if (!all[0].contains(frame))
				throw ToolError(agi::format("It isn't known where it is in frame %d, only from %d to %d.", frame, known.front(), known.back()));
			frames.push_back(frame);
		}
	}
	else {
		// Those which look the worst are the ones to look at
		int count = request->Get<int>("count").value_or(9);
		std::vector<std::pair<double, int>> weak;
		for (auto const& each : all) {
			for (auto const& [frame, position] : each) {
				if (position.IsWeak()) weak.emplace_back(position.confidence, frame);
			}
		}
		std::ranges::sort(weak);
		std::set<int> chosen;
		for (auto const& [confidence, frame] : weak) {
			if (static_cast<int>(chosen.size()) >= count / 3) break;
			// Not all from the same moment
			if (std::ranges::none_of(chosen, [&](int other) { return std::abs(other - frame) < 3; })) chosen.insert(frame);
		}
		for (int frame : Spread(known, count - chosen.size())) chosen.insert(frame);
		frames.assign(chosen.begin(), chosen.end());
	}

	// All frames are shown at the same scale
	int video_width = object.video_width, video_height = object.video_height;
	bool zoom = request->Get<bool>("zoom").value_or(true);
	double width = video_width, height = video_height;
	auto bounds_at = [&](int frame) {
		auto bounds = GetBounds(PointsAt(object, all, frame));
		double margin = object.settings.kind == Kind::Points ? object.settings.point_size : 0;
		return agi::ass::Bounds{bounds.left - margin, bounds.top - margin, bounds.right + margin, bounds.bottom + margin};
	};
	if (zoom) {
		width = height = 32;
		for (int frame : frames) {
			auto bounds = bounds_at(frame);
			width = std::max(width, 1.5 * (bounds.right - bounds.left));
			height = std::max(height, 1.5 * (bounds.bottom - bounds.top));
		}
		width = std::min<double>(std::max(width, height * .75), video_width);
		height = std::min<double>(std::max(height, width * .5), video_height);
	}

	struct Sheet {
		agi::Image image;
		size_t done = 0;
		bool failed = false;
	};
	int count = static_cast<int>(frames.size());
	int columns = std::max(1, static_cast<int>(std::ceil(std::sqrt(count * height / width))));
	int rows = (count + columns - 1) / columns;
	int max_size = request->Get<int>("max_size").value_or(1568);
	double unit = std::min({static_cast<double>(max_size) / (columns * width), static_cast<double>(max_size) / (rows * height), 8.});
	int cell_width = std::max(1, static_cast<int>(width * unit)), cell_height = std::max(1, static_cast<int>(height * unit));
	auto sheet = std::make_shared<Sheet>();
	sheet->image = agi::Image(cell_width * columns, cell_height * rows);

	bool outline = request->Get<bool>("outline").value_or(true);
	bool subtitles = request->Get<std::string>("show").value_or("video") == "all";
	for (int i = 0; i < count; ++i) {
		int frame = frames[i];
		agi::PixelRect rect{0, 0, video_width, video_height};
		if (zoom) {
			auto bounds = bounds_at(frame);
			int rect_width = static_cast<int>(std::lround(width)), rect_height = static_cast<int>(std::lround(height));
			rect = {
				std::clamp(static_cast<int>(std::lround((bounds.left + bounds.right - rect_width) / 2)), 0, video_width - rect_width),
				std::clamp(static_cast<int>(std::lround((bounds.top + bounds.bottom - rect_height) / 2)), 0, video_height - rect_height),
				rect_width, rect_height
			};
		}
		AsyncVideoProvider::RenderRequest render{
			.frame = frame,
			.time = static_cast<double>(c->project->Timecodes().TimeAtFrame(frame)),
			.video = true,
			.subtitles = subtitles,
			.replacement = nullptr
		};
		Video(c).RenderAsync(render, [=](std::shared_ptr<const VideoFrame> rendered, std::string const& error) {
			if (sheet->failed) return;
			if (!rendered || request->IsCancelled()) {
				sheet->failed = true;
				return Request::FinishAsync(request, agi::mcp::TextResult("Could not render the frame: " + error, true));
			}
			auto cell = agi::Image::FromBgra(rendered->data.data(), rendered->height, rendered->pitch, rendered->flipped, rect).Resize(cell_width, cell_height);
			if (outline)
				DrawOutline(cell, shared->first, shared->second, frame, {static_cast<double>(rect.x), static_cast<double>(rect.y)}, static_cast<double>(cell_width) / rect.width);
			cell.Label(std::to_string(frame), 0, 0);
			sheet->image.Paste(cell, i % columns * cell_width, i / columns * cell_height);
			if (++sheet->done < static_cast<size_t>(count)) return;

			json::Object info;
			info["id"] = shared->first.id;
			info["frames"] = Ranges(frames, count);
			auto result = JsonResult(info);
			AddImage(result, sheet->image);
			Request::FinishAsync(request, std::move(result));
		});
	}
}

void CorrectTrack(std::shared_ptr<Request> const& request) {
	auto c = request->c;
	auto& object = FindTrack(*request);
	CheckVideo(c, object);
	int frame = CheckFrame(c, *request->Get<int>("frame"));
	if (!object.settings.by_hand && (frame < object.settings.first_frame || frame > object.settings.last_frame))
		throw ToolError(agi::format("Frame %d isn't within those to look at, %d to %d.", frame, object.settings.first_frame, object.settings.last_frame));

	Scale scale(c);
	bool region = object.settings.kind == Kind::Region;
	auto const& given = object.settings.points;
	std::vector<Transform> transforms;
	if (auto numbers = request->Get<std::vector<double>>("points")) {
		auto points = GetPoints(*numbers, "points", scale);
		if (object.settings.hold && !region && points.size() > 2 && points.size() < given.size()) points.resize(given.size(), points.back());
		if (points.size() != given.size())
			throw ToolError(agi::format("This was given with %d points, so that there has to be as many.", given.size()));
		if (region) {
			auto model = object.settings.model;
			if (model < Model::Similarity) model = Model::Similarity;
			auto fit = points.size() == 4 && model == Model::Perspective
				? Transform::FromQuads({given[0], given[1], given[2], given[3]}, {points[0], points[1], points[2], points[3]})
				: Fit(given, points, model);
			if (!fit) throw ToolError("These points can't be those of the outline.");
			transforms.push_back(*fit);
		}
		else {
			for (size_t i = 0; i < points.size(); ++i) transforms.push_back(Transform::Translation(points[i] - given[i]));
		}
	}
	else {
		auto x = request->Get<double>("move_x"), y = request->Get<double>("move_y");
		if (!x && !y) throw ToolError("Give points, or how much to move it.");
		// The nearest frame in which it is known will do if it was lost
		for (auto const& positions : object.Positions()) {
			auto it = positions.lower_bound(frame);
			if (it == positions.end() || (it != positions.begin() && frame - std::prev(it)->first < it->first - frame)) --it;
			transforms.push_back(Transform::Translation(scale.ToVideo({x.value_or(0), y.value_or(0)})) * it->second.transform);
		}
	}

	auto controller = c->trackController.get();
	controller->Correct(object.id, frame, std::move(transforms));
	FinishWhenDone(request, object.id, [](Object const& object) { return Summary(object); });
}

json::Object ShowTrack(Request& request) {
	auto c = request.c;
	auto controller = c->trackController.get();
	bool active = c->videoDisplay->ToolIsType(typeid(VisualToolTrack));
	if (!request.Get<bool>("show").value_or(true)) {
		if (active) cmd::call("video/tool/cross", c);
		return agi::mcp::TextResult("No track is shown.");
	}

	auto& object = FindTrack(request);
	CheckVideo(c, object);
	controller->Show(object.id);
	if (!active) cmd::call("video/tool/track", c);

	auto result = Summary(object);
	int frame = c->videoController->GetFrameN();
	result["window_frame"] = frame;
	if (frame < object.settings.first_frame || frame > object.settings.last_frame)
		result["note"] = "The window is at a frame where this isn't. Go to one of its frames with seek_video for the user to see it.";
	return JsonResult(result);
}

json::Object SmoothTrack(Request& request) {
	auto& object = FindTrack(request);
	request.c->trackController->SetSmoothing(object.id, *request.Get<double>("frames"));
	return JsonResult(Summary(object));
}

json::Object DeleteTrack(Request& request) {
	auto& object = FindTrack(request);
	request.c->trackController->Delete(object.id);
	return agi::mcp::TextResult("Deleted.");
}

/// Get how things move compared to a frame
line_follower::Motion GetMotion(Object const& object, int placed, std::optional<Model> model, bool bend) {
	auto all = object.Positions();
	if (!all[0].contains(placed)) {
		throw ToolError(agi::format("It isn't known where it is in frame %d, only from %d to %d. Give a placed_frame within these.",
			placed, all[0].begin()->first, all[0].rbegin()->first));
	}

	line_follower::Motion motion;
	auto from = PointsAt(object, all, placed);
	if (object.settings.kind == Kind::Region) {
		auto start = all[0].at(placed).transform.Inverse();
		bool all_of_it = !model || *model >= object.settings.model;
		// Points to fit something simpler to
		auto corners = Corners(GetBounds(object.settings.points));
		std::vector<Point> before;
		for (auto p : corners) before.push_back(all[0].at(placed).transform(p));
		for (auto const& [frame, position] : all[0]) {
			auto change = position.transform * start;
			if (!all_of_it) {
				std::vector<Point> after;
				for (auto p : before) after.push_back(change(p));
				change = Fit(before, after, *model).value_or(change);
			}
			motion.transforms[frame] = change;
		}
		return motion;
	}

	auto kind = model.value_or(from.size() > 1 ? Model::Similarity : Model::Position);
	size_t needed = kind == Model::Perspective ? 4 : kind == Model::Affine ? 3 : kind == Model::Similarity ? 2 : 1;
	if (from.size() < needed)
		throw ToolError(agi::format("%s needs at least %d points.", Name(kind), needed));
	for (auto const& [frame, position] : all[0]) {
		auto to = PointsAt(object, all, frame);
		auto fit = Fit(from, to, kind);
		if (!fit) throw ToolError("The points are too close to a line for this model.");
		motion.transforms[frame] = *fit;
		if (bend && from.size() > 1) motion.deformations.emplace(frame, Deformation(from, to));
	}
	return motion;
}

/// Get a track which is done, to use where it goes
Object const& GetFinished(Request const& request, int id) {
	auto& object = FindTrack(request, id);
	CheckVideo(request.c, object);
	if (object.Running()) throw ToolError(agi::format("Track %d isn't done yet. Use get_track to wait for it.", id));
	return object;
}

/// Get the shapes which hide lines, or outside of which they are hidden
std::optional<line_follower::Mask> GetMask(Request const& request) {
	auto behind = request.Get<std::vector<int>>("behind"), inside = request.Get<std::vector<int>>("inside");
	if (!behind && !inside) return {};
	if (behind && inside) throw ToolError("Give either behind or inside, as a line can only have one clip.");

	auto& video = Video(request.c);
	line_follower::Mask mask{.inside = !!inside, .polygons = {}};
	for (int id : inside ? *inside : *behind) {
		auto const& object = GetFinished(request, id);
		if (object.settings.points.size() < 3) throw ToolError(agi::format("Track %d has no outline, as it needs at least 3 points for that.", id));
		auto all = object.Positions();
		for (auto const& [frame, position] : all[0]) {
			auto points = PointsAt(object, all, frame);
			auto bounds = GetBounds(points);
			if (bounds.right > 0 && bounds.bottom > 0 && bounds.left < video.GetWidth() && bounds.top < video.GetHeight())
				mask.polygons[frame].push_back(std::move(points));
		}
	}
	return mask;
}

json::Object ApplyTrack(Request& request) {
	auto c = request.c;
	auto id = request.Get<int>("id");
	auto object = id ? &GetFinished(request, *id) : nullptr;

	auto lines = InScriptOrder(request.FindLines(*request.Get<std::vector<int>>("ids")));
	auto& all_copies = c->trackController->Copies();
	for (auto line : lines) {
		for (auto const& [original, copies] : all_copies) {
			if (std::ranges::find(copies, line->Id) != copies.end())
				throw ToolError(agi::format("Line %d was made from line %d by this tool. Give line %d instead.", line->Id, original, original));
		}
	}

	std::optional<Model> model;
	if (auto name = request.Get<std::string>("model")) model = GetModel(*name);
	line_follower::Options options;
	options.scale_borders = request.Get<bool>("scale_borders").value_or(true);
	options.move_clip = request.Get<bool>("move_clip").value_or(true);
	options.use_move = request.Get<bool>("use_move").value_or(true);
	options.light = request.Get<bool>("light").value_or(false);
	options.tolerance = request.Get<double>("tolerance").value_or(options.tolerance);
	options.mask = GetMask(request);
	if (!object && !options.mask) throw ToolError("Give the id of what to follow, or behind or inside for lines which stay where they are.");
	bool drawings = object && object->settings.kind == Kind::Points && object->settings.points.size() > 1;
	auto bend = request.Get<bool>("bend");

	auto const& timecodes = c->project->Timecodes();
	auto frames_of = [&](AssDialogue const *line) {
		return std::pair(timecodes.FrameAtTime(line->Start, agi::vfr::START), timecodes.FrameAtTime(line->End, agi::vfr::END));
	};
	line_follower::Motion motion;
	if (object)
		motion = GetMotion(*object, request.Get<int>("placed_frame").value_or(object->settings.reference), model, bend.value_or(drawings));
	else {
		int last_frame = Video(c).GetFrameCount() - 1;
		for (auto line : lines) {
			auto [first, last] = frames_of(line);
			for (int frame = std::max(first, 0); frame <= std::min(last, last_frame); ++frame) motion.transforms.try_emplace(frame);
		}
	}
	// There is nothing to see in the frames without the shape
	if (options.mask && options.mask->inside)
		std::erase_if(motion.transforms, [&](auto const& each) { return !options.mask->polygons.contains(each.first); });
	if (motion.transforms.empty()) throw ToolError("There is no frame in which these lines could be seen. Nothing was changed.");

	// Make everything first, so that an error changes nothing
	std::vector<line_follower::Result> results;
	std::set<std::string> notes;
	size_t count = 0, resized = 0;
	for (auto line : lines) {
		// By default, only what can bend does
		options.bend = bend.value_or(drawings && line->Text.get().find("\\p") != std::string::npos && line->GetStrippedText().empty());
		auto made = line_follower::Follow(c, *line, motion, options);
		if (made.lines.empty())
			throw ToolError(agi::format("Line %d isn't shown in the frames which were tracked, %d to %d, or it is outside of the video there. Nothing was changed.",
				line->Id, motion.transforms.begin()->first, motion.transforms.rbegin()->first));

		auto [first, last] = frames_of(line);
		if (first < motion.transforms.begin()->first || last > motion.transforms.rbegin()->first)
			notes.insert(agi::format("Line %d is shown in frames %d to %d, but its copies only are in those which were tracked.", line->Id, first, last));
		notes.insert(made.notes.begin(), made.notes.end());
		count += made.lines.size();
		if (!options.light && std::ranges::any_of(made.lines, [](auto const& copy) {
			auto const& text = copy->Text.get();
			return text.find("\\fscx") != std::string::npos && !copy->GetStrippedText().empty();
		})) ++resized;
		results.push_back(std::move(made));
	}
	if (resized >= 10)
		notes.insert(agi::format("%d texts change their size here. If they are on the screen together, use this again with light, as xy-VSFilter is slow for these.", resized));
	if (count > 20000) throw ToolError(agi::format("This would add %d lines, which is too many.", count));

	std::vector<AssDialogue *> removed;
	bool keep = request.Get<bool>("keep_original").value_or(true);
	json::Array applied;
	for (size_t i = 0; i < lines.size(); ++i) {
		auto line = lines[i];
		auto& copies = all_copies[line->Id];
		std::set<int> old(copies.begin(), copies.end());
		for (auto& other : c->ass->Events) {
			if (old.contains(other.Id)) removed.push_back(&other);
		}

		copies.clear();
		auto position = std::next(c->ass->iterator_to(*line));
		for (auto& made : results[i].lines) {
			copies.push_back(made->Id);
			c->ass->Events.insert(position, *made.release());
		}
		json::Object entry;
		entry["id"] = line->Id;
		entry["copies"] = static_cast<int>(copies.size());
		entry["first_copy_id"] = copies.front();
		entry["last_copy_id"] = copies.back();
		applied.push_back(std::move(entry));

		if (keep)
			line->Comment = true;
		else {
			all_copies.erase(line->Id);
			removed.push_back(line);
		}
	}
	if (removed.empty())
		Commit(c, _("follow the video"), AssFile::COMMIT_DIAG_ADDREM | AssFile::COMMIT_DIAG_META);
	else
		RemoveLines(c, removed, _("follow the video"), AssFile::COMMIT_DIAG_META);

	json::Object result;
	result["revision"] = c->subsController->GetRevision();
	result["lines"] = std::move(applied);
	if (!notes.empty()) {
		json::Array all;
		for (auto const& note : notes) all.push_back(note);
		result["notes"] = std::move(all);
	}
	return JsonResult(result);
}
}

void AddTrackTools(ToolMap& tools) {
	tools["track_region"] = TrackRegion;
	tools["track_points"] = TrackPoints;
	tools["place_track"] = Immediate(PlaceTrack);
	tools["list_tracks"] = Immediate(ListTracks);
	tools["get_track"] = GetTrack;
	tools["view_track"] = ViewTrack;
	tools["show_track"] = Immediate(ShowTrack);
	tools["correct_track"] = CorrectTrack;
	tools["smooth_track"] = Immediate(SmoothTrack);
	tools["apply_track"] = Immediate(ApplyTrack);
	tools["delete_track"] = Immediate(DeleteTrack);
}

}
