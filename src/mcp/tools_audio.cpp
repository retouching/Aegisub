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

/// @file tools_audio.cpp
/// @brief MCP tools which show the audio and play files
/// @ingroup mcp

#include "request.h"

#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../async_video_provider.h"
#include "../audio_controller.h"
#include "../include/aegisub/context.h"
#include "../project.h"
#include "../time_range.h"
#include "../video_controller.h"

#include <libaegisub/audio/analysis.h>
#include <libaegisub/audio/provider.h>
#include <libaegisub/dispatch.h>
#include <libaegisub/format.h>
#include <libaegisub/json.h>

#include <algorithm>
#include <cmath>

namespace mcp {
namespace {
/// Mono samples of a part of the audio
struct Clip {
	int from, to;
	int sample_rate;
	std::vector<float> samples;
};

/// Get the part of the audio a call is about
Clip GetClip(Request const& request, int max_duration) {
	auto provider = request.c->project->AudioProvider();
	if (!provider) throw ToolError("No audio is open.");

	int64_t duration = provider->GetNumSampleFrames() * 1000 / provider->GetSampleRate();
	Clip clip;
	clip.from = std::max(0, *request.Get<int>("from_ms"));
	clip.to = static_cast<int>(std::min<int64_t>(duration, *request.Get<int>("to_ms")));
	clip.sample_rate = provider->GetSampleRate();
	if (clip.from >= clip.to)
		throw ToolError(agi::format("There is no audio in this range. The audio is %d ms long.", duration));
	if (clip.to - clip.from > max_duration)
		throw ToolError(agi::format("The range is too long: at most %d ms at once.", max_duration));

	int64_t start = static_cast<int64_t>(clip.from) * clip.sample_rate / 1000;
	int64_t end = static_cast<int64_t>(clip.to) * clip.sample_rate / 1000;
	if (end > provider->GetDecodedSampleFrames())
		throw ToolError("Aegisub is still loading this part of the audio. Try again in a moment.");

	// This is what all files are converted to when they are opened
	int channels = provider->GetChannels();
	if (provider->GetBytesPerSample() != 2 || provider->AreSamplesFloat())
		throw agi::InternalError("Unexpected audio format");
	std::vector<int16_t> data((end - start) * channels);
	provider->GetAudio(data.data(), start, end - start);

	clip.samples.resize(end - start);
	for (size_t i = 0; i < clip.samples.size(); ++i) {
		int sum = 0;
		for (int channel = 0; channel < channels; ++channel) sum += data[i * channels + channel];
		clip.samples[i] = static_cast<float>(sum / (32768. * channels));
	}
	return clip;
}

/// Run a function in the background and end the request with what it returns
template<typename Function>
void FinishInBackground(std::shared_ptr<Request> const& request, Function&& function) {
	agi::dispatch::Background().Async([request, function = std::forward<Function>(function)] {
		json::Object result;
		try {
			result = function();
		}
		catch (std::exception const& e) {
			result = agi::mcp::TextResult(e.what(), true);
		}
		Request::FinishAsync(request, std::move(result));
	});
}

void ViewAudio(std::shared_ptr<Request> const& request) {
	auto clip = std::make_shared<Clip>(GetClip(*request, 120000));
	int width = request->Get<int>("width").value_or(1280);

	struct Mark {
		int start, end, number;
	};
	std::vector<Mark> marks;
	if (request->Get<bool>("lines").value_or(true)) {
		for (auto const& line : request->c->ass->Events) {
			if (!line.Comment && line.End > clip->from && line.Start < clip->to)
				marks.push_back({line.Start, line.End, line.Row + 1});
		}
	}

	FinishInBackground(request, [=] {
		constexpr int waveform_height = 140, spectrum_height = 300;
		double max_frequency = std::min(8000., clip->sample_rate / 2.);
		double unit = static_cast<double>(clip->to - clip->from) / width;

		agi::Image image(width, waveform_height + spectrum_height);
		image.Paste(agi::DrawWaveform(clip->samples, width, waveform_height), 0, 0);
		image.Paste(agi::DrawSpectrum(clip->samples, clip->sample_rate, width, spectrum_height, max_frequency), 0, waveform_height);
		agi::DrawGrid(image, {static_cast<double>(clip->from), 0, unit, 1}, false);

		for (int frequency : {250, 500, 1000, 2000, 4000}) {
			if (frequency >= max_frequency) break;
			int y = waveform_height + static_cast<int>(agi::SpectrumRow(frequency, spectrum_height, max_frequency));
			image.Fill({0, y, 12, 1}, {255, 255, 255});
			image.Label(std::to_string(frequency), 14, y - agi::Image::LabelSize("0", 1).height / 2, 1);
		}

		int row = 0;
		auto label_height = agi::Image::LabelSize("0", 1).height;
		for (auto const& mark : marks) {
			int start = static_cast<int>(std::lround((mark.start - clip->from) / unit));
			int end = static_cast<int>(std::lround((mark.end - clip->from) / unit));
			image.Fill({start, 0, 2, image.Height()}, {60, 220, 255});
			image.Fill({end - 2, 0, 2, image.Height()}, {255, 90, 200});
			// On different rows, as lines may start at the same time
			int y = waveform_height - label_height * (1 + row++ % 5);
			image.Fill({start, y + label_height - 1, end - start, 1}, {60, 220, 255});
			image.Label(std::to_string(mark.number), std::max(0, start + 2), y, 1);
		}

		json::Object info;
		info["from_ms"] = clip->from;
		info["to_ms"] = clip->to;
		info["ms_per_pixel"] = std::round(unit * 1000) / 1000;
		auto result = JsonResult(info);
		AddImage(result, image);
		return result;
	});
}

void GetAudioLevels(std::shared_ptr<Request> const& request) {
	int step = request->Get<int>("step_ms").value_or(50);
	auto clip = std::make_shared<Clip>(GetClip(*request, std::min(step * 2000, 600000)));
	FinishInBackground(request, [=] {
		int count = (clip->to - clip->from + step - 1) / step;
		// The last part would otherwise make all of them shorter
		clip->samples.resize(static_cast<size_t>(count) * step * clip->sample_rate / 1000, 0.f);

		json::Array levels;
		for (float level : agi::AudioLevels(clip->samples, count))
			levels.push_back(static_cast<int64_t>(std::lround(level)));
		json::Object result;
		result["from_ms"] = clip->from;
		result["step_ms"] = step;
		result["levels_db"] = std::move(levels);
		return JsonResult(result);
	});
}

json::Object Play(Request& request) {
	auto c = request.c;
	auto from = request.Get<int>("from_ms"), to = request.Get<int>("to_ms");
	if (auto id = request.Get<int>("id")) {
		if (from || to) throw ToolError("Give either a line or times, not both.");
		auto line = request.FindLines({*id}).front();
		from = line->Start;
		to = line->End;
	}
	if (!from || !to) throw ToolError("Give a line, or the times to start and stop at.");
	if (*from < 0 || *to <= *from) throw ToolError("The end must be after the start.");

	TimeRange range(*from, *to);
	if (c->project->VideoProvider()) {
		if (c->project->Timecodes().FrameAtTime(*from, agi::vfr::START) >= c->project->VideoProvider()->GetFrameCount())
			throw ToolError("This is after the end of the video.");
		c->videoController->PlayRange(range);
	}
	else if (c->project->AudioProvider())
		c->audioController->PlayRange(range);
	else
		throw ToolError("No video nor audio is open.");
	return agi::mcp::TextResult("Playing.");
}

json::Object Stop(Request& request) {
	request.c->videoController->Stop();
	request.c->audioController->Stop();
	return agi::mcp::TextResult("Stopped.");
}
}

void AddAudioTools(ToolMap& tools) {
	tools["view_audio"] = ViewAudio;
	tools["get_audio_levels"] = GetAudioLevels;
	tools["play"] = Immediate(Play);
	tools["stop"] = Immediate(Stop);
}

}
