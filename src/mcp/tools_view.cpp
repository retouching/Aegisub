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

/// @file tools_view.cpp
/// @brief MCP tools which show the video
/// @ingroup mcp

#include "edit_lines.h"
#include "request.h"

#include "../ass_attachment.h"
#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../ass_info.h"
#include "../ass_style.h"
#include "../async_video_provider.h"
#include "../include/aegisub/context.h"
#include "../options.h"
#include "../project.h"
#include "../video_controller.h"
#include "../video_frame.h"

#include <libaegisub/color.h>
#include <libaegisub/format.h>
#include <libaegisub/image.h>
#include <libaegisub/json.h>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace mcp {
namespace {
/// Behind the subtitles when the video isn't shown
constexpr agi::Rgb gray{128, 128, 128};

/// Get the frame a call is about, given by number or by time
std::optional<int> GetFrame(Request const& request, const char *frame_name, const char *time_name) {
	auto frame = request.Get<int>(frame_name);
	auto time = request.Get<int>(time_name);
	if (frame && time)
		throw ToolError(agi::format("Give either %s or %s, not both.", frame_name, time_name));
	if (time) frame = request.c->project->Timecodes().FrameAtTime(*time);
	if (frame) CheckFrame(request.c, *frame);
	return frame;
}

/// A part of the video, and how to turn it into an image
struct Shot {
	/// In pixels of the video
	agi::PixelRect rect;
	/// Size of the image
	int width, height;
	/// The script's coordinates in the image
	agi::ImageView view;
	/// The background is transparent
	bool subtitles_only = false;

	agi::Image Take(VideoFrame const& frame) const {
		return agi::Image::FromBgra(frame.data.data(), frame.height, frame.pitch, frame.flipped, rect,
			subtitles_only ? std::optional(gray) : std::nullopt).Resize(width, height);
	}
};

Shot GetShot(Request const& request, int max_size) {
	auto const& video = Video(request.c);
	double video_width = video.GetWidth(), video_height = video.GetHeight();
	int script_width = 0, script_height = 0;
	request.c->ass->GetResolution(script_width, script_height);
	double unit_x = script_width / video_width, unit_y = script_height / video_height;

	Shot shot;
	shot.rect = {0, 0, video.GetWidth(), video.GetHeight()};
	double scale = 1;
	if (auto region = agi::json_util::find(request.Arguments(), "region")) {
		auto get = [&](const char *name) { return *agi::mcp::GetArgument<double>(*region, name); };
		int left = static_cast<int>(std::floor(std::clamp(get("x") / unit_x, -1e6, 1e6)));
		int top = static_cast<int>(std::floor(std::clamp(get("y") / unit_y, -1e6, 1e6)));
		int right = static_cast<int>(std::ceil(std::clamp((get("x") + get("width")) / unit_x, -1e6, 1e6)));
		int bottom = static_cast<int>(std::ceil(std::clamp((get("y") + get("height")) / unit_y, -1e6, 1e6)));
		shot.rect = agi::PixelRect{left, top, right - left, bottom - top}.Clamp(shot.rect.width, shot.rect.height);
		if (shot.rect.width <= 0 || shot.rect.height <= 0)
			throw ToolError(agi::format("The region is outside of the video, which is %dx%d in the script's coordinates.", script_width, script_height));
		// Details are easier to see when enlarged
		scale = std::clamp(800. / std::max(shot.rect.width, shot.rect.height), 1., 8.);
	}
	scale = std::min(scale, static_cast<double>(max_size) / std::max(shot.rect.width, shot.rect.height));

	shot.width = std::max(1, static_cast<int>(std::lround(shot.rect.width * scale)));
	shot.height = std::max(1, static_cast<int>(std::lround(shot.rect.height * scale)));
	shot.view = {
		shot.rect.x * unit_x, shot.rect.y * unit_y,
		shot.rect.width * unit_x / shot.width, shot.rect.height * unit_y / shot.height
	};
	return shot;
}

/// Make the request for a frame, and set which background it has
AsyncVideoProvider::RenderRequest GetRender(Request const& request, int frame, Shot& shot, const char *default_show = "all") {
	auto show = request.Get<std::string>("show").value_or(default_show);
	shot.subtitles_only = show == "subtitles";
	return {
		.frame = frame,
		.time = static_cast<double>(request.c->project->Timecodes().TimeAtFrame(frame)),
		.video = show != "subtitles",
		.subtitles = show != "video",
		.replacement = nullptr
	};
}

double Round(double value) { return std::round(value * 1000) / 1000; }

json::Object DescribeView(agi::ImageView const& view, int width, int height) {
	json::Object ret;
	ret["left"] = Round(view.x);
	ret["top"] = Round(view.y);
	ret["width"] = Round(view.unit_x * width);
	ret["height"] = Round(view.unit_y * height);
	return ret;
}

void ViewFrame(std::shared_ptr<Request> const& request) {
	int frame = GetFrame(*request, "frame", "time_ms").value_or(request->c->videoController->GetFrameN());
	auto shot = GetShot(*request, request->Get<int>("max_size").value_or(1280));
	auto render = GetRender(*request, frame, shot);
	bool grid = request->Get<bool>("grid").value_or(false);

	Video(request->c).RenderAsync(render, [=](std::shared_ptr<const VideoFrame> rendered, std::string const& error) {
		if (!rendered)
			return Request::FinishAsync(request, agi::mcp::TextResult("Could not render the frame: " + error, true));

		auto image = shot.Take(*rendered);
		if (grid) DrawGrid(image, shot.view);

		json::Object info;
		info["frame"] = frame;
		info["time_ms"] = static_cast<int>(render.time);
		json::Object size;
		size["width"] = shot.width;
		size["height"] = shot.height;
		info["image"] = std::move(size);
		info["shows"] = DescribeView(shot.view, shot.width, shot.height);
		info["units_per_pixel_x"] = Round(shot.view.unit_x);
		info["units_per_pixel_y"] = Round(shot.view.unit_y);
		auto result = JsonResult(info);
		AddImage(result, image);
		Request::FinishAsync(request, std::move(result));
	});
}

void ViewContactSheet(std::shared_ptr<Request> const& request) {
	auto c = request->c;
	auto first = GetFrame(*request, "from_frame", "from_ms");
	auto last = GetFrame(*request, "to_frame", "to_ms");
	if (!first || !last) throw ToolError("Give the first and last frames, by number or by time.");
	if (*last < *first) throw ToolError("The last frame is before the first one.");

	int count = std::min(request->Get<int>("count").value_or(9), *last - *first + 1);
	int columns = static_cast<int>(std::ceil(std::sqrt(count)));
	int max_size = request->Get<int>("max_size").value_or(1568);
	auto shot = GetShot(*request, max_size / columns);

	struct Sheet {
		std::vector<int> frames;
		agi::Image image;
		size_t done = 0;
		bool failed = false;
	};
	auto sheet = std::make_shared<Sheet>();
	sheet->image = agi::Image(columns * shot.width, (count + columns - 1) / columns * shot.height);
	for (int i = 0; i < count; ++i)
		sheet->frames.push_back(count == 1 ? *first : *first + static_cast<int>(std::lround(static_cast<double>(*last - *first) * i / (count - 1))));

	json::Array frames;
	for (int frame : sheet->frames) {
		json::Object entry;
		entry["frame"] = frame;
		entry["time_ms"] = c->project->Timecodes().TimeAtFrame(frame);
		frames.push_back(std::move(entry));
	}
	json::Object info;
	info["columns"] = columns;
	json::Object size;
	size["width"] = shot.width;
	size["height"] = shot.height;
	info["cell"] = std::move(size);
	info["each_shows"] = DescribeView(shot.view, shot.width, shot.height);
	info["frames"] = std::move(frames);
	auto text = std::make_shared<json::Object>(std::move(info));

	for (int i = 0; i < count; ++i) {
		auto render = GetRender(*request, sheet->frames[i], shot);
		// These are called one after the other, in the same thread
		Video(c).RenderAsync(render, [=](std::shared_ptr<const VideoFrame> rendered, std::string const& error) {
			if (sheet->failed) return;
			if (!rendered || request->IsCancelled()) {
				sheet->failed = true;
				return Request::FinishAsync(request, agi::mcp::TextResult("Could not render the frame: " + error, true));
			}

			int x = i % columns * shot.width, y = i / columns * shot.height;
			sheet->image.Paste(shot.Take(*rendered), x, y);
			sheet->image.Label(std::to_string(sheet->frames[i]), x, y);
			if (++sheet->done < sheet->frames.size()) return;

			auto result = JsonResult(*text);
			AddImage(result, sheet->image);
			Request::FinishAsync(request, std::move(result));
		});
	}
}

/// Copy the script without its lines
std::shared_ptr<AssFile> CopyWithoutLines(agi::Context *c) {
	auto subs = std::make_shared<AssFile>();
	subs->Info = c->ass->Info;
	for (auto const& style : c->ass->Styles) subs->Styles.push_back(*new AssStyle(style));
	subs->Attachments = c->ass->Attachments;
	return subs;
}

void GetRenderedBounds(std::shared_ptr<Request> const& request) {
	auto c = request->c;
	auto lines = request->FindLines(*request->Get<std::vector<int>>("ids"));
	auto const& timecodes = c->project->Timecodes();
	auto frame = GetFrame(*request, "frame", "time_ms");

	auto shot = GetShot(*request, 1 << 20);
	auto view = shot.view;

	struct Bounds {
		json::Array lines;
		size_t remaining;
	};
	auto bounds = std::make_shared<Bounds>();
	bounds->remaining = lines.size();

	for (auto line : lines) {
		// Each line is rendered on its own to tell it from the others
		auto subs = CopyWithoutLines(c);
		subs->Events.push_back(*new AssDialogue(*line));
		subs->Events.back().Comment = false;

		int id = line->Id;
		int line_frame = frame.value_or(timecodes.FrameAtTime((line->Start + line->End) / 2));
		double time = timecodes.TimeAtFrame(line_frame);
		Video(c).RenderAsync({.frame = line_frame, .time = time, .video = false, .replacement = subs}, [=](std::shared_ptr<const VideoFrame> rendered, std::string const& error) {
			json::Object entry;
			entry["id"] = id;
			entry["frame"] = line_frame;
			if (!rendered)
				entry["error"] = error;
			else if (auto rect = agi::VisibleBounds(rendered->data.data(), rendered->width, rendered->height, rendered->pitch, rendered->flipped)) {
				entry["left"] = Round(rect->x * view.unit_x);
				entry["top"] = Round(rect->y * view.unit_y);
				entry["right"] = Round((rect->x + rect->width) * view.unit_x);
				entry["bottom"] = Round((rect->y + rect->height) * view.unit_y);
			}
			else
				entry["visible"] = false;
			bounds->lines.push_back(std::move(entry));

			if (--bounds->remaining) return;
			json::Object result;
			result["lines"] = std::move(bounds->lines);
			Request::FinishAsync(request, JsonResult(result));
		});
	}
}

void MeasureRendering(std::shared_ptr<Request> const& request) {
	auto c = request->c;
	int first = CheckFrame(c, *request->Get<int>("first_frame")), last = CheckFrame(c, *request->Get<int>("last_frame"));
	if (last < first) throw ToolError("last_frame is before first_frame.");
	if (last - first >= 2000) throw ToolError("That is too long. Measure one shot at a time, up to 2000 frames.");
	auto const& timecodes = c->project->Timecodes();
	int begin = timecodes.TimeAtFrame(first), end = timecodes.TimeAtFrame(last);

	// Lines which aren't shown there would only be read
	auto subs = CopyWithoutLines(c);
	std::vector<std::pair<int, int>> shown;
	auto add = [&](AssDialogue const& line) {
		if (line.Comment || line.Start > end || line.End <= begin) return;
		subs->Events.push_back(*new AssDialogue(line));
		shown.emplace_back(line.Start, line.End);
	};
	if (auto ids = request->Get<std::vector<int>>("ids")) {
		for (auto line : InScriptOrder(request->FindLines(*ids))) add(*line);
	}
	else {
		for (auto const& line : c->ass->Events) add(line);
	}
	if (shown.empty()) throw ToolError("No line is shown in these frames.");

	std::vector<double> times;
	size_t most = 0, total = 0;
	for (int frame = first; frame <= last; ++frame) {
		int time = timecodes.TimeAtFrame(frame);
		size_t count = std::ranges::count_if(shown, [=](auto const& line) { return line.first <= time && time < line.second; });
		most = std::max(most, count);
		total += count;
		times.push_back(time);
	}
	double available = last > first ? static_cast<double>(end - begin) / (last - first) : 1000 / timecodes.FPS();

	auto info = std::make_shared<json::Object>();
	auto& result = *info;
	result["renderer"] = OPT_GET("Subtitle/Provider")->GetString();
	result["lines"] = static_cast<int>(shown.size());
	result["lines_per_frame"] = Round(static_cast<double>(total) / times.size());
	result["most_lines_in_a_frame"] = static_cast<int>(most);
	result["frame_lasts_ms"] = Round(available);
	Video(c).TimeAsync(times, subs, 15000, [=](std::vector<double> durations, std::string const& error) {
		if (durations.empty())
			return Request::FinishAsync(request, agi::mcp::TextResult("Could not draw the subtitles: " + error, true));
		auto& result = *info;
		auto slowest = std::ranges::max_element(durations);
		result["measured_frames"] = static_cast<int>(durations.size());
		result["average_ms"] = Round(std::accumulate(durations.begin(), durations.end(), 0.) / durations.size());
		result["slowest_ms"] = Round(*slowest);
		result["slowest_frame"] = first + static_cast<int>(slowest - durations.begin());
		result["too_slow_frames"] = static_cast<int>(std::ranges::count_if(durations, [=](double time) { return time > available; }));
		Request::FinishAsync(request, JsonResult(result));
	});
}

void PickColors(std::shared_ptr<Request> const& request) {
	int frame = GetFrame(*request, "frame", "time_ms").value_or(request->c->videoController->GetFrameN());
	auto shot = GetShot(*request, 1 << 20);
	// The subtitles which were just added would hide the sign to match
	auto render = GetRender(*request, frame, shot, "video");
	int radius = request->Get<int>("radius").value_or(0);

	std::vector<std::pair<double, double>> points;
	for (auto const& point : static_cast<json::Array const&>(*agi::json_util::find(request->Arguments(), "points")))
		points.emplace_back(*agi::mcp::GetArgument<double>(point, "x"), *agi::mcp::GetArgument<double>(point, "y"));

	Video(request->c).RenderAsync(render, [=](std::shared_ptr<const VideoFrame> rendered, std::string const& error) {
		if (!rendered)
			return Request::FinishAsync(request, agi::mcp::TextResult("Could not render the frame: " + error, true));
		auto image = shot.Take(*rendered);

		json::Array colors;
		for (auto [x, y] : points) {
			json::Object entry;
			entry["x"] = x;
			entry["y"] = y;
			int column = static_cast<int>(std::floor(std::clamp(x / shot.view.unit_x, -1e6, 1e6)));
			int row = static_cast<int>(std::floor(std::clamp(y / shot.view.unit_y, -1e6, 1e6)));
			auto rect = agi::PixelRect{column - radius, row - radius, 2 * radius + 1, 2 * radius + 1}.Clamp(shot.width, shot.height);
			if (rect.width <= 0 || rect.height <= 0)
				entry["error"] = "Outside of the video";
			else {
				int64_t r = 0, g = 0, b = 0, count = rect.width * rect.height;
				for (int py = rect.y; py < rect.y + rect.height; ++py) {
					for (int px = rect.x; px < rect.x + rect.width; ++px) {
						auto pixel = image.At(px, py);
						r += pixel.r;
						g += pixel.g;
						b += pixel.b;
					}
				}
				agi::Color color((r + count / 2) / count, (g + count / 2) / count, (b + count / 2) / count);
				entry["color"] = color.GetAssOverrideFormatted();
				entry["hex"] = color.GetHexFormatted();
			}
			colors.push_back(std::move(entry));
		}

		json::Object result;
		result["frame"] = frame;
		result["colors"] = std::move(colors);
		Request::FinishAsync(request, JsonResult(result));
	});
}

json::Object SeekVideo(Request& request) {
	auto frame = GetFrame(request, "frame", "time_ms");
	if (!frame) throw ToolError("Give the frame, by number or by time.");
	request.c->videoController->Stop();
	request.c->videoController->JumpToFrame(*frame);
	return agi::mcp::TextResult("Showing frame " + std::to_string(*frame) + ".");
}
}

void AddViewTools(ToolMap& tools) {
	tools["view_frame"] = ViewFrame;
	tools["view_contact_sheet"] = ViewContactSheet;
	tools["get_rendered_bounds"] = GetRenderedBounds;
	tools["get_sign_guide"] = Immediate([](Request&) { return agi::mcp::TextResult(std::string(agi::mcp::SignGuide())); });
	tools["measure_rendering"] = MeasureRendering;
	tools["pick_colors"] = PickColors;
	tools["seek_video"] = Immediate(SeekVideo);
}

}
