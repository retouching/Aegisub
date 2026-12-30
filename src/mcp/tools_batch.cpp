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

/// @file tools_batch.cpp
/// @brief MCP tools which find lines, or change many of them at once
/// @ingroup mcp

#include "edit_lines.h"
#include "request.h"

#include "../async_video_provider.h"
#include "../export_framerate.h"
#include "../include/aegisub/context.h"
#include "../line_timing.h"
#include "../project.h"
#include "../resolution_resampler.h"
#include "../search_replace_engine.h"
#include "../selection_controller.h"
#include "../subs_controller.h"
#include "../video_provider_dummy.h"

#include <libaegisub/format.h>
#include <libaegisub/json.h>
#include <libaegisub/vfr.h>
#include <libaegisub/ycbcr.h>

#include <algorithm>
#include <boost/algorithm/string/replace.hpp>
#include <cmath>
#include <iterator>
#include <set>
#include <tuple>
#include <variant>
#include <wx/intl.h>

namespace mcp {
std::vector<AssDialogue *> TargetLines(Request const& request) {
	if (auto ids = request.Get<std::vector<int>>("ids"))
		return InScriptOrder(request.FindLines(*ids));

	std::vector<AssDialogue *> lines;
	for (auto& line : request.c->ass->Events) lines.push_back(&line);
	return lines;
}

namespace {
/// Get what to search for
SearchReplaceSettings GetSearch(Request const& request) {
	using Field = SearchReplaceSettings::Field;
	auto field = request.Get<std::string>("field").value_or("text");
	auto match = request.Get<std::string>("match").value_or("contains");

	SearchReplaceSettings search{};
	search.find = *request.Get<std::string>("find");
	if (search.find.empty()) throw ToolError("Give some text to find.");
	search.field = field == "style" ? Field::STYLE : field == "actor" ? Field::ACTOR : field == "effect" ? Field::EFFECT : Field::TEXT;
	search.limit_to = SearchReplaceSettings::Limit::ALL;
	search.match_case = request.Get<bool>("match_case").value_or(false);
	search.use_regex = match == "regex";
	search.exact_match = match == "whole";
	search.skip_tags = search.field == Field::TEXT && request.Get<bool>("skip_tags").value_or(false);
	return search;
}

/// Get the implementation of a search
LineReplacer GetReplacer(SearchReplaceSettings const& search) {
	try {
		return LineReplacer(search);
	}
	catch (std::exception const& e) {
		throw ToolError(agi::format("The regular expression isn't valid: %s", e.what()));
	}
}

/// Is a line of the type which was asked for?
bool HasType(AssDialogue const& line, std::optional<std::string> const& type) {
	return !type || line.Comment == (*type == "comment");
}

json::Object SetSelection(Request& request) {
	auto controller = request.c->selectionController.get();
	auto ids = request.Get<std::vector<int>>("ids");
	if (ids.has_value() == request.Get<std::string>("find").has_value())
		throw ToolError("Give either ids or find.");

	Selection found;
	if (ids) {
		auto lines = request.FindLines(*ids);
		found.insert(lines.begin(), lines.end());
	}
	else {
		auto replacer = GetReplacer(GetSearch(request));
		auto type = request.Get<std::string>("type");
		bool invert = request.Get<bool>("invert").value_or(false);
		for (auto& line : request.c->ass->Events) {
			if (HasType(line, type) && replacer.Matches(line) != invert) found.insert(&line);
		}
	}

	auto const& current = controller->GetSelectedSet();
	auto action = request.Get<std::string>("action").value_or("set");
	Selection selection;
	auto to_selection = std::inserter(selection, selection.end());
	if (action == "add")
		std::ranges::set_union(current, found, to_selection);
	else if (action == "remove")
		std::ranges::set_difference(current, found, to_selection);
	else if (action == "keep")
		std::ranges::set_intersection(current, found, to_selection);
	else
		selection = std::move(found);
	if (selection.empty())
		throw ToolError("This would leave no line selected, so the selection stays as it was.");

	auto active = controller->GetActiveLine();
	if (auto id = request.Get<int>("active_id")) {
		active = request.FindLine(*id);
		if (!selection.contains(active)) throw ToolError("The active line must be one of the selected ones.");
	}
	else if (ids && action == "set")
		active = request.FindLine(ids->front());
	else if (!selection.contains(active))
		active = *std::ranges::min_element(selection, {}, &AssDialogue::Row);
	controller->SetSelectionAndActive(std::move(selection), active);

	json::Object result;
	json::Array selected;
	constexpr size_t limit = 200;
	for (auto line : controller->GetSortedSelection()) {
		if (selected.size() == limit) break;
		selected.push_back(line->Id);
	}
	result["selected"] = static_cast<int>(controller->GetSelectedSet().size());
	result["selected_ids"] = std::move(selected);
	result["active_id"] = controller->GetActiveLine()->Id;
	return JsonResult(result);
}

json::Object FindReplace(Request& request) {
	auto c = request.c;
	auto search = GetSearch(request);
	auto replace_with = request.Get<std::string>("replace_with");
	bool is_text = search.field == SearchReplaceSettings::Field::TEXT;
	if (replace_with) {
		search.replace_with = *replace_with;
		// Regular expressions take \\ for a backslash
		boost::replace_all(search.replace_with, "\r\n", "\n");
		if (is_text) boost::replace_all(search.replace_with, "\n", search.use_regex ? "\\\\N" : "\\N");
	}
	auto replacer = GetReplacer(search);
	auto type = request.Get<std::string>("type");

	size_t matches = 0;
	int found = 0;
	std::vector<std::pair<AssDialogue *, AssDialogue>> changed;
	json::Array lines;
	constexpr size_t limit = 50;
	for (auto line : TargetLines(request)) {
		if (!HasType(*line, type)) continue;
		// Only touch the script once everything is known to be fine
		AssDialogue copy(*line);
		if (!replacer.Matches(copy)) continue;
		++found;
		if (replace_with) {
			matches += replacer.ReplaceAll(copy);
			if (!is_text) {
				copy.Style = FieldValue(copy.Style);
				copy.Actor = FieldValue(copy.Actor);
				copy.Effect = FieldValue(copy.Effect);
			}
		}

		if (lines.size() < limit) {
			json::Object entry;
			entry["id"] = line->Id;
			entry["number"] = line->Row + 1;
			entry["text"] = copy.Text.get();
			if (search.field == SearchReplaceSettings::Field::STYLE) entry["style"] = copy.Style.get();
			if (search.field == SearchReplaceSettings::Field::ACTOR) entry["actor"] = copy.Actor.get();
			if (search.field == SearchReplaceSettings::Field::EFFECT) entry["effect"] = copy.Effect.get();
			lines.push_back(std::move(entry));
		}
		if (replace_with) changed.emplace_back(line, std::move(copy));
	}

	for (auto& [line, copy] : changed) {
		line->Text = copy.Text;
		line->Style = copy.Style;
		line->Actor = copy.Actor;
		line->Effect = copy.Effect;
	}
	if (!changed.empty())
		Commit(c, _("replace"), is_text ? AssFile::COMMIT_DIAG_TEXT : AssFile::COMMIT_DIAG_META);

	json::Object result;
	result["revision"] = c->subsController->GetRevision();
	result["lines_found"] = found;
	if (replace_with) result["replaced"] = static_cast<int>(matches);
	if (lines.size() < static_cast<size_t>(found)) result["note"] = agi::format("Only the first %d lines are shown.", limit);
	result["lines"] = std::move(lines);
	return JsonResult(result);
}

json::Object ShiftTimes(Request& request) {
	auto c = request.c;
	auto ms = request.Get<int>("ms");
	auto frames = request.Get<int>("frames");
	if (ms.has_value() == frames.has_value())
		throw ToolError("Give either ms or frames.");
	auto const& timecodes = c->project->Timecodes();
	if (frames && !timecodes.IsLoaded())
		throw ToolError("Frames need an open video or timecodes file.");

	auto lines = TargetLines(request);
	if (auto from = request.Get<int>("from_id")) {
		if (request.Get<std::vector<int>>("ids")) throw ToolError("Give either ids or from_id, not both.");
		lines.erase(lines.begin(), std::ranges::find(lines, request.FindLine(*from)));
	}

	auto times = request.Get<std::string>("times").value_or("both");
	TimeShift shift{ms ? *ms : *frames, frames.has_value(), times != "end", times != "start"};
	if (!shift.amount) throw ToolError("Shifting by 0 does nothing.");

	int stopped = 0;
	for (auto line : lines) {
		int before = shift.start ? line->Start : line->End;
		auto type = shift.start ? agi::vfr::START : agi::vfr::END;
		if ((frames ? timecodes.FrameAtTime(before, type) : before) + shift.amount < 0) ++stopped;
		shift.Apply(*line, timecodes);
	}
	Commit(c, _("shifting"), AssFile::COMMIT_DIAG_TIME);

	int negative = std::ranges::count_if(lines, [](AssDialogue *line) { return line->End < line->Start; });

	json::Object result;
	result["revision"] = c->subsController->GetRevision();
	result["lines"] = static_cast<int>(lines.size());
	if (stopped) result["stopped_at_zero"] = stopped;
	if (negative) result["end_before_start"] = negative;
	return JsonResult(result);
}

json::Object PostprocessTiming(Request& request) {
	auto c = request.c;
	auto get = [&](const char *name) { return request.Get<int>(name).value_or(0); };

	TimingPostprocessor processor;
	processor.lead_in = get("lead_in_ms");
	processor.lead_out = get("lead_out_ms");
	processor.max_gap = get("max_gap_ms");
	processor.max_overlap = get("max_overlap_ms");
	processor.bias = request.Get<double>("bias").value_or(.9);
	processor.start_before_keyframe = get("start_before_keyframe_ms");
	processor.start_after_keyframe = get("start_after_keyframe_ms");
	processor.end_before_keyframe = get("end_before_keyframe_ms");
	processor.end_after_keyframe = get("end_after_keyframe_ms");

	if (processor.start_before_keyframe || processor.start_after_keyframe || processor.end_before_keyframe || processor.end_after_keyframe) {
		processor.keyframes = c->project->Keyframes();
		if (processor.keyframes.empty() || !c->project->Timecodes().IsLoaded())
			throw ToolError("There are no keyframes to snap to. Open a video which has some, or a keyframe file with open_file.");
		if (auto provider = c->project->VideoProvider())
			processor.keyframes.push_back(provider->GetFrameCount() - 1);
	}
	else if (!processor.lead_in && !processor.lead_out && !processor.max_gap && !processor.max_overlap)
		throw ToolError("Give at least one thing to do.");

	std::set<std::string> styles;
	if (auto names = request.Get<std::vector<std::string>>("styles")) {
		for (auto const& name : *names) {
			if (!c->ass->GetStyle(name)) throw ToolError(agi::format("There is no style named \"%s\".", name));
			styles.insert(name);
		}
	}

	auto lines = TargetLines(request);
	std::erase_if(lines, [&](AssDialogue *line) { return line->Comment || (!styles.empty() && !styles.contains(line->Style)); });
	if (lines.empty()) throw ToolError("There is no such line which isn't a comment.");
	std::vector<std::pair<int, int>> before;
	for (auto line : lines) {
		if (line->Start > line->End)
			throw ToolError(agi::format("Line %d (ID %d) ends before it starts. Correct it first.", line->Row + 1, line->Id));
		before.emplace_back(line->Start, line->End);
	}

	processor.Apply(lines, c->project->Timecodes());

	json::Array changed;
	for (size_t i = 0; i < lines.size(); ++i) {
		if (lines[i]->Start != before[i].first || lines[i]->End != before[i].second) changed.push_back(lines[i]->Id);
	}
	if (!changed.empty()) Commit(c, _("timing processor"), AssFile::COMMIT_DIAG_TIME);

	json::Object result;
	result["revision"] = c->subsController->GetRevision();
	result["lines"] = static_cast<int>(lines.size());
	result["changed"] = static_cast<int>(changed.size());
	if (changed.size() > 200) changed.erase(changed.begin() + 200, changed.end());
	result["changed_ids"] = std::move(changed);
	return JsonResult(result);
}

json::Object ResampleResolution(Request& request) {
	auto c = request.c;
	auto provider = c->project->VideoProvider();
	auto get = [&](const char *name) { return request.Get<int>(name); };

	ResampleSettings settings;
	c->ass->GetResolution(settings.source_x, settings.source_y);
	if (auto width = get("source_width")) settings.source_x = *width;
	if (auto height = get("source_height")) settings.source_y = *height;
	if (provider)
		std::tie(settings.dest_x, settings.dest_y) = provider->GetDisplayResolution();
	else if (!get("width") || !get("height"))
		throw ToolError("No video is open: give the new resolution with width and height.");
	if (auto width = get("width")) settings.dest_x = *width;
	if (auto height = get("height")) settings.dest_y = *height;

	auto mode = request.Get<std::string>("aspect_ratio");
	const char *margins[] = {"margin_left", "margin_right", "margin_top", "margin_bottom"};
	bool manual = std::ranges::any_of(margins, [&](const char *name) { return get(name).has_value(); });
	if (manual) {
		if (mode) throw ToolError("Give either aspect_ratio or margins, not both.");
		settings.ar_mode = ResampleARMode::Manual;
		std::ranges::transform(margins, settings.margin, [&](const char *name) { return get(name).value_or(0); });
		if (settings.source_x + settings.margin[0] + settings.margin[1] < 1 || settings.source_y + settings.margin[2] + settings.margin[3] < 1)
			throw ToolError("These margins leave nothing of the picture.");
	}
	else {
		auto source = static_cast<double>(settings.source_x) / settings.source_y;
		auto dest = static_cast<double>(settings.dest_x) / settings.dest_y;
		if (!mode && std::abs(source - dest) / dest > .01)
			throw ToolError(agi::format("The aspect ratio would change, from %dx%d to %dx%d. Choose what to do with aspect_ratio: this depends on whether "
				"the picture is stretched, or has more or less of its sides.", settings.source_x, settings.source_y, settings.dest_x, settings.dest_y));
		settings.ar_mode = !mode || *mode == "stretch" ? ResampleARMode::Stretch : *mode == "add_borders" ? ResampleARMode::AddBorder : ResampleARMode::RemoveBorder;
	}

	using agi::ycbcr::Header;
	using agi::ycbcr::header_colorspace;
	auto from = request.Get<std::string>("source_matrix");
	auto to = request.Get<std::string>("matrix");
	if (from.has_value() != to.has_value()) throw ToolError("Give both source_matrix and matrix, or neither.");
	if (from)
		settings.matrix_conversion.emplace(std::get<header_colorspace>(Header(*from)), std::get<header_colorspace>(Header(*to)));
	else if (provider && request.Get<bool>("convert_colors").value_or(true))
		settings.matrix_conversion = GetMatrixConversion(*c->ass, provider->GetRealColorSpace());

	if (settings.source_x == settings.dest_x && settings.source_y == settings.dest_y && !manual && !settings.matrix_conversion)
		throw ToolError(agi::format("The script already has this resolution, %dx%d. Nothing was changed.", settings.dest_x, settings.dest_y));

	ResampleWithoutCommit(c->ass.get(), settings);
	Commit(c, _("resolution resampling"), AssFile::COMMIT_SCRIPTINFO | AssFile::COMMIT_STYLES | AssFile::COMMIT_DIAG_FULL);

	json::Object result;
	result["revision"] = c->subsController->GetRevision();
	result["from"] = agi::format("%dx%d", settings.source_x, settings.source_y);
	result["to"] = agi::format("%dx%d", settings.dest_x, settings.dest_y);
	if (auto const& conversion = settings.matrix_conversion) {
		result["colors_from"] = Header(conversion->first).to_existing_string();
		result["colors_to"] = Header(conversion->second).to_existing_string();
	}
	return JsonResult(result);
}

json::Object TransformFramerate(Request& request) {
	auto c = request.c;
	auto parse = [&](const char *name) -> agi::vfr::Framerate {
		auto value = *request.Get<std::string>(name);
		if (value == "video") {
			if (!c->project->Timecodes().IsLoaded()) throw ToolError("No video or timecodes file is open.");
			return c->project->Timecodes();
		}
		auto fps = DummyVideoProvider::TryParseFramerate(value);
		if (!fps) throw ToolError(agi::format("%s must be a number such as 25, a fraction such as 24000/1001, or video.", name));
		return *fps;
	};
	auto from = parse("from_fps");
	auto to = parse("to_fps");

	AssTransformFramerateFilter().Convert(c->ass.get(), std::move(from), std::move(to));
	Commit(c, _("Transform Framerate"), AssFile::COMMIT_DIAG_FULL);

	json::Object result;
	result["revision"] = c->subsController->GetRevision();
	result["lines"] = static_cast<int>(std::ranges::distance(c->ass->Events));
	return JsonResult(result);
}
}

void AddBatchTools(ToolMap& tools) {
	tools["set_selection"] = Immediate(SetSelection);
	tools["find_replace"] = Immediate(FindReplace);
	tools["shift_times"] = Immediate(ShiftTimes);
	tools["postprocess_timing"] = Immediate(PostprocessTiming);
	tools["resample_resolution"] = Immediate(ResampleResolution);
	tools["transform_framerate"] = Immediate(TransformFramerate);
}

}
