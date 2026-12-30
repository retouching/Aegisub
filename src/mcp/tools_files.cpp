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
#include "request.h"

#include "../ass_exporter.h"
#include "../ass_file.h"
#include "../audio_provider_factory.h"
#include "../include/aegisub/context.h"
#include "../project.h"
#include "../subs_controller.h"
#include "../subtitle_format.h"
#include "../video_provider_manager.h"

#include <libaegisub/format.h>
#include <libaegisub/fs.h>
#include <libaegisub/json.h>
#include <libaegisub/string.h>

#include <algorithm>
#include <boost/algorithm/string/case_conv.hpp>
#include <filesystem>

namespace mcp {
namespace {
agi::fs::path GetPath(Request const& request) {
	agi::fs::path path(*request.Get<std::string>("path"));
	// Aegisub's working directory has nothing to do with that of the client
	if (!path.is_absolute()) throw ToolError("The path must be absolute.");
	return path;
}

/// Get the path of a file to write
agi::fs::path GetOutputPath(Request const& request) {
	auto path = GetPath(request);
	if (agi::fs::DirectoryExists(path))
		throw ToolError("There is a directory with this name.");
	if (agi::fs::Exists(path) && !request.Get<bool>("overwrite").value_or(false))
		throw ToolError("The file already exists. Nothing was written. Set overwrite to replace it, if this is what the user wants.");
	return path;
}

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

json::Object OpenFile(Request& request) {
	auto project = request.c->project.get();
	auto path = GetPath(request);
	if (!agi::fs::FileExists(path)) throw ToolError("There is no such file.");
	// They can do anything, such as reading and writing files
	if (agi::fs::HasExtension(path, "avs"))
		throw ToolError("AviSynth scripts can run code, so only the user can open them, from the menus of Aegisub.");

	auto type = request.Get<std::string>("type");
	if (!type) type = GuessType(path);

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

	if (!opened) throw ToolError("Could not open the file." + LastError(request));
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
	exporter.Export(path, request.Get<std::string>("encoding").value_or("utf-8").c_str());
	auto after = std::filesystem::last_write_time(path, error);
	if (error || (after == before && !request.dialogs.empty()))
		throw ToolError("Nothing was written. This format may need settings which only the user can choose, with File > Export Subtitles.");

	json::Object result;
	result["path"] = path.string();
	result["bytes"] = static_cast<int64_t>(agi::fs::Size(path));
	return JsonResult(result);
}
}

void AddFileTools(ToolMap& tools) {
	tools["open_file"] = Immediate(OpenFile);
	tools["close_file"] = Immediate(CloseFile);
	tools["save_subtitles"] = Immediate(SaveSubtitles);
	tools["export_subtitles"] = Immediate(ExportSubtitles);
}

}
