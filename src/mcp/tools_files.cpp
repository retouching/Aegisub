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

/// @file tools_files.cpp
/// @brief MCP tools which open and save files
/// @ingroup mcp

#include "describe.h"
#include "modal_guard.h"
#include "request.h"

#include "../ass_exporter.h"
#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../async_video_provider.h"
#include "../audio_provider_factory.h"
#include "../auto4_base.h"
#include "../include/aegisub/context.h"
#include "../project.h"
#include "../subs_controller.h"
#include "../subtitle_format.h"
#include "../video_provider_dummy.h"
#include "../video_provider_manager.h"

#include <libaegisub/audio/provider.h>
#include <libaegisub/color.h>
#include <libaegisub/format.h>
#include <libaegisub/fs.h>
#include <libaegisub/json.h>
#include <libaegisub/keyframe.h>
#include <libaegisub/string.h>
#include <libaegisub/vfr.h>

#include <algorithm>
#include <boost/algorithm/string/case_conv.hpp>
#include <filesystem>
#include <utility>

namespace mcp {
agi::fs::path GetPath(Request const& request, std::string_view argument) {
	agi::fs::path path(*request.Get<std::string>(argument));
	// Aegisub's working directory has nothing to do with that of the client
	if (!path.is_absolute()) throw ToolError("The path must be absolute.");
	return path;
}

agi::fs::path GetOutputPath(Request const& request) {
	auto path = GetPath(request);
	if (agi::fs::DirectoryExists(path))
		throw ToolError("There is a directory with this name.");
	if (agi::fs::Exists(path) && !request.Get<bool>("overwrite").value_or(false))
		throw ToolError("The file already exists. Nothing was written. Set overwrite to replace it, if this is what the user wants.");
	return path;
}

namespace {
void CheckUnsavedChanges(Request const& request) {
	if (request.c->subsController->IsModified() && !request.Get<bool>("discard_changes").value_or(false))
		throw ToolError("The open subtitles have unsaved changes, which would be lost. Save them with save_subtitles, or set discard_changes if the user agrees to lose them.");
}

std::string GuessType(agi::fs::path const& path) {
	auto extension = boost::to_lower_copy(path.extension().string());
	auto is_one_of = [&](auto const& extensions) { return std::ranges::find(extensions, extension) != std::ranges::end(extensions); };
	if (is_one_of(std::initializer_list<const char *>{".ass", ".ssa", ".srt", ".sub", ".ttxt", ".stl"})) return "subtitles";
	if (is_one_of(VideoProviderFactory::GetFileExtensions())) return "video";
	if (is_one_of(GetAudioProviderFileExtensions())) return "audio";
	throw ToolError("The extension doesn't tell what kind of file this is: use the type argument.");
}

/// Get why a file couldn't be opened, from the error shown to the user
std::string LastError(Request const& request) {
	if (request.dialogs.empty()) return "";
	return " " + request.dialogs.back().message;
}

/// Tell which tracks there are when a file has several of the wanted kind
void CheckTrack(Request& request, std::optional<int> track) {
	if (request.dialogs.empty() || request.dialogs.back().choices.empty()) return;
	auto tracks = agi::Join("\n", request.dialogs.back().choices);
	// This says it all
	request.dialogs.pop_back();
	throw ToolError(agi::format("%s Use track with the number of the one to open:\n%s",
		track ? agi::format("There is no track %d of this kind.", *track) : std::string("This file has several tracks of this kind."), tracks));
}

json::Object OpenFile(Request& request) {
	auto project = request.c->project.get();
	auto path = GetPath(request);
	if (!agi::fs::FileExists(path)) throw ToolError("There is no such file.");
	// They can do anything, such as reading and writing files
	if (agi::fs::HasExtension(path, "avs"))
		throw ToolError("AviSynth scripts can run code, so only the user can open them, from the menus of Aegisub.");

	auto type = request.Get<std::string>("type");
	if (!type) type = GuessType(path);

	auto track = request.Get<int>("track");
	ModalGuard::Get()->Choose(track);

	bool opened = false;
	if (*type == "subtitles") {
		CheckUnsavedChanges(request);
		opened = project->LoadSubtitles(path, request.Get<std::string>("encoding").value_or(""));
		if (!opened && request.dialogs.empty())
			throw ToolError("This is a timecodes or a keyframes file, and it was opened as such.");
	}
	else if (*type == "video")
		opened = project->LoadVideo(path);
	else if (*type == "audio")
		opened = project->LoadAudio(path);
	else if (*type == "timecodes")
		opened = project->LoadTimecodes(path);
	else
		opened = project->LoadKeyframes(path);

	if (!opened) {
		CheckTrack(request, track);
		throw ToolError("Could not open the file." + LastError(request));
	}
	return JsonResult(DescribeStatus(request.c));
}

json::Object CloseFile(Request& request) {
	auto project = request.c->project.get();
	auto type = *request.Get<std::string>("type");
	if (type == "subtitles") {
		CheckUnsavedChanges(request);
		project->CloseSubtitles();
	}
	else if (type == "video")
		project->CloseVideo();
	else if (type == "audio")
		project->CloseAudio();
	else if (type == "timecodes")
		project->CloseTimecodes();
	else
		project->CloseKeyframes();
	return JsonResult(DescribeStatus(request.c));
}

json::Object SaveSubtitles(Request& request) {
	auto controller = request.c->subsController.get();
	auto path = controller->Filename();
	bool has_file = path.is_absolute();

	if (request.Get<std::string>("path")) {
		auto other = GetPath(request);
		if (!has_file || other != path) path = GetOutputPath(request);
		if (!agi::fs::HasExtension(path, "ass"))
			throw ToolError("The script can only be saved as .ass: use export_subtitles for the other formats.");
	}
	else if (!has_file)
		throw ToolError("This script has never been saved: tell where to with path.");
	else if (!controller->CanSave())
		throw ToolError("The format of the open file can't hold everything the script has now: save it as .ass with path, or use export_subtitles.");

	controller->Save(path);

	json::Object result;
	result["path"] = path.string();
	result["revision"] = controller->GetRevision();
	return JsonResult(result);
}

/// Runs the export filters of automation scripts without any dialog
struct ExportFilterRun final : Automation4::Unattended {
	std::string log, error;
	Unattended *previous = std::exchange(current, this);
	~ExportFilterRun() { current = previous; }

	bool Answer(Automation4::ScriptDialog&) override {
		error = "It opens a dialog.";
		return false;
	}
	std::optional<std::vector<std::string>> Answer(Automation4::FileDialog const&) override {
		error = "It opens a dialog.";
		return {};
	}
	void Log(std::string const& text) override { if (log.size() < 20000) log += text; }
	void Fail(std::string const& text) override { if (error.empty()) error = text; }
};

json::Object ExportSubtitles(Request& request) {
	auto path = GetOutputPath(request);

	AssExporter exporter(request.c);
	auto names = exporter.GetAllFilterNames();
	for (auto const& filter : request.Get<std::vector<std::string>>("filters").value_or(std::vector<std::string>())) {
		if (std::ranges::find(names, filter) == names.end())
			throw ToolError(agi::format("There is no export filter named \"%s\". The filters are: %s.", filter, agi::Join(", ", names)));
		exporter.AddFilter(filter);
	}

	// Some formats have questions for the user, and nothing is written when
	// they aren't answered
	std::error_code error;
	auto before = std::filesystem::last_write_time(path, error);
	ExportFilterRun run;
	try {
		exporter.Export(path, request.Get<std::string>("encoding").value_or("utf-8").c_str());
	}
	catch (agi::UserCancelException const&) {
		throw ToolError("Nothing was written, as an export filter failed. " + run.error + "\n" + run.log);
	}
	auto after = std::filesystem::last_write_time(path, error);
	if (error || (after == before && !request.dialogs.empty()))
		throw ToolError("Nothing was written. This format may need settings which only the user can choose, with File > Export Subtitles.");

	json::Object result;
	result["path"] = path.string();
	result["bytes"] = static_cast<int64_t>(agi::fs::Size(path));
	if (!run.log.empty()) result["log"] = run.log;
	return JsonResult(result);
}

json::Object SaveFile(Request& request) {
	auto c = request.c;
	auto type = *request.Get<std::string>("type");
	auto path = GetOutputPath(request);

	json::Object result;
	if (type == "audio_clip") {
		if (!agi::fs::HasExtension(path, "wav")) throw ToolError("The path must end in .wav.");
		auto audio = c->project->AudioProvider();
		if (!audio) throw ToolError("No audio is open.");

		auto start = request.Get<int>("from_ms");
		auto end = request.Get<int>("to_ms");
		if (auto ids = request.Get<std::vector<int>>("ids")) {
			if (start || end) throw ToolError("Give either ids or from_ms and to_ms.");
			for (auto line : request.FindLines(*ids)) {
				start = std::min<int>(start.value_or(line->Start), line->Start);
				end = std::max<int>(end.value_or(line->End), line->End);
			}
		}
		if (!start || !end) throw ToolError("Tell which part to save, with ids, or from_ms and to_ms.");
		auto duration = audio->GetNumSampleFrames() * 1000 / audio->GetSampleRate();
		if (*start >= *end || *start < 0 || *start >= duration) throw ToolError("There is no audio at these times.");

		agi::SaveAudioClip(*audio, path, *start, *end);
		result["from_ms"] = *start;
		result["to_ms"] = *end;
	}
	else {
		if (!agi::fs::HasExtension(path, "txt")) throw ToolError("The path must end in .txt.");
		if (type == "timecodes") {
			if (!c->project->Timecodes().IsLoaded()) throw ToolError("No video or timecodes file is open.");
			auto provider = c->project->VideoProvider();
			c->project->Timecodes().Save(path, provider ? provider->GetFrameCount() : -1);
		}
		else {
			auto const& keyframes = c->project->Keyframes();
			if (keyframes.empty()) throw ToolError("There are no keyframes.");
			agi::keyframe::Save(path, keyframes);
			result["keyframes"] = static_cast<int>(keyframes.size());
		}
	}
	result["path"] = path.string();
	result["bytes"] = static_cast<int64_t>(agi::fs::Size(path));
	return JsonResult(result);
}

json::Object OpenDummyVideo(Request& request) {
	auto fps = request.Get<std::string>("fps").value_or("24000/1001");
	auto timecodes = DummyVideoProvider::TryParseFramerate(fps);
	if (!timecodes) throw ToolError("fps must be a number such as 25, or a fraction such as 24000/1001.");

	auto frames = request.Get<int>("frames");
	if (auto duration = request.Get<int>("duration_ms")) {
		if (frames) throw ToolError("Give either frames or duration_ms, not both.");
		frames = timecodes->FrameAtTime(*duration, agi::vfr::END) + 1;
	}
	if (frames && (*frames < 2 || *frames > 36000000)) throw ToolError("The video must have between 2 and 36000000 frames.");

	agi::Color color(47, 163, 254);
	if (auto value = request.Get<std::string>("color")) {
		auto parsed = agi::Color::Parse(*value);
		if (!parsed) throw ToolError(agi::format("This isn't a color: \"%s\".", *value));
		color = *parsed;
	}

	// The resolution of the script is the most useful one
	int width = 0, height = 0;
	request.c->ass->GetResolution(width, height);
	auto name = DummyVideoProvider::MakeFilename(fps, frames.value_or(40000),
		request.Get<int>("width").value_or(width), request.Get<int>("height").value_or(height),
		color, request.Get<bool>("pattern").value_or(false));
	if (!request.c->project->LoadVideo(name)) throw ToolError("Could not open the video." + LastError(request));
	return JsonResult(DescribeStatus(request.c));
}
}

void AddFileTools(ToolMap& tools) {
	tools["open_file"] = Immediate(OpenFile);
	tools["close_file"] = Immediate(CloseFile);
	tools["save_subtitles"] = Immediate(SaveSubtitles);
	tools["export_subtitles"] = Immediate(ExportSubtitles);
	tools["save_file"] = Immediate(SaveFile);
	tools["open_dummy_video"] = Immediate(OpenDummyVideo);
}

}
