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

/// @file tools_edit.cpp
/// @brief MCP tools which edit the lines of the script
/// @ingroup mcp

#include "request.h"

#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../compat.h"
#include "../include/aegisub/context.h"
#include "../project.h"
#include "../selection_controller.h"
#include "../subs_controller.h"

#include <libaegisub/format.h>
#include <libaegisub/json.h>
#include <libaegisub/vfr.h>

#include <algorithm>
#include <boost/algorithm/string/replace.hpp>
#include <set>
#include <unordered_map>

namespace mcp {
namespace {
using agi::mcp::GetArgument;
using LineIterator = EntryList<AssDialogue>::iterator;

/// Get the result of a change, with the lines the caller may want to use next
json::Object Result(agi::Context *c, std::vector<AssDialogue *> const& lines, bool show_ids) {
	json::Object result;
	result["revision"] = c->subsController->GetRevision();

	std::set<std::string> missing;
	json::Array ids;
	for (auto line : lines) {
		ids.push_back(line->Id);
		if (!c->ass->GetStyle(line->Style)) missing.insert(line->Style);
	}
	if (show_ids) result["ids"] = std::move(ids);
	if (!missing.empty()) {
		json::Array names;
		for (auto const& name : missing) names.push_back(name);
		result["missing_styles"] = std::move(names);
	}
	return JsonResult(result);
}

/// Sort lines as in the script, and drop those given twice
std::vector<AssDialogue *> InScriptOrder(std::vector<AssDialogue *> lines) {
	std::ranges::sort(lines, {}, &AssDialogue::Row);
	auto duplicates = std::ranges::unique(lines);
	lines.erase(duplicates.begin(), duplicates.end());
	return lines;
}

int TimeAtFrame(agi::Context *c, int frame, agi::vfr::Time type) {
	auto const& timecodes = c->project->Timecodes();
	if (!timecodes.IsLoaded())
		throw ToolError("Frame numbers need an open video or timecodes file.");
	return timecodes.TimeAtFrame(frame, type);
}

/// Change the members of a line which a client gave
/// @return The kind of change, for the commit
int Edit(agi::Context *c, json::Object const& fields, AssDialogueBase& line) {
	int type = 0;
	auto set = [&](auto& member, auto const& value, int kind) {
		if (member == value) return;
		member = value;
		type |= kind;
	};
	auto set_string = [&](auto& member, const char *name) {
		if (auto value = GetArgument<std::string>(fields, name))
			set(member, FieldValue(std::move(*value)), AssFile::COMMIT_DIAG_META);
	};
	auto set_int = [&](int& member, const char *name) {
		if (auto value = GetArgument<int>(fields, name))
			set(member, *value, AssFile::COMMIT_DIAG_META);
	};
	auto set_time = [&](agi::Time& member, const char *ms_name, const char *frame_name, agi::vfr::Time kind) {
		auto ms = GetArgument<int>(fields, ms_name);
		auto frame = GetArgument<int>(fields, frame_name);
		if (ms && frame)
			throw ToolError(agi::format("Give either %s or %s, not both.", ms_name, frame_name));
		if (frame) ms = TimeAtFrame(c, *frame, kind);
		if (ms) set(member, agi::Time(*ms), AssFile::COMMIT_DIAG_TIME);
	};

	set_time(line.Start, "start_ms", "first_frame", agi::vfr::START);
	set_time(line.End, "end_ms", "last_frame", agi::vfr::END);
	if (auto text = GetArgument<std::string>(fields, "text")) {
		boost::replace_all(*text, "\r\n", "\\N");
		boost::replace_all(*text, "\n", "\\N");
		set(line.Text, *text, AssFile::COMMIT_DIAG_TEXT);
	}
	set_string(line.Style, "style");
	set_string(line.Actor, "actor");
	set_string(line.Effect, "effect");
	set_int(line.Layer, "layer");
	set_int(line.Margin[0], "margin_left");
	set_int(line.Margin[1], "margin_right");
	set_int(line.Margin[2], "margin_vertical");
	if (auto comment = GetArgument<bool>(fields, "comment"))
		set(line.Comment, *comment, AssFile::COMMIT_DIAG_META);
	return type;
}

/// Get where to put lines, from the arguments before and after
std::optional<LineIterator> Position(Request const& request) {
	auto before = request.Get<int>("before");
	auto after = request.Get<int>("after");
	if (before && after)
		throw ToolError("Give either before or after, not both.");
	auto ass = request.c->ass.get();
	if (before) return ass->iterator_to(*request.FindLine(*before));
	if (after) return std::next(ass->iterator_to(*request.FindLine(*after)));
	return {};
}

/// Take lines out of the script and commit. The selection and the active line
/// stay the same as far as possible.
void RemoveLines(agi::Context *c, std::vector<AssDialogue *> const& lines, wxString const& description, int type = 0) {
	auto active = c->selectionController->GetActiveLine();
	auto selection = c->selectionController->GetSelectedSet();
	std::set<AssDialogue *> removed(lines.begin(), lines.end());

	if (!active || removed.contains(active)) {
		// Use the next line, or else the previous one
		AssDialogue *previous = nullptr, *next = nullptr;
		bool found = false;
		for (auto& line : c->ass->Events) {
			if (&line == active)
				found = true;
			else if (!removed.contains(&line)) {
				if (found) {
					next = &line;
					break;
				}
				previous = &line;
			}
		}
		active = next ? next : previous;
	}
	std::erase_if(selection, [&](AssDialogue *line) { return removed.contains(line); });

	// The selection refers to the lines until it changes, which has to happen
	// after the commit, so they have to live until then
	std::vector<std::unique_ptr<AssDialogue>> to_delete;
	for (auto line : removed) {
		c->ass->Events.erase(c->ass->iterator_to(*line));
		to_delete.emplace_back(line);
	}
	if (!active) {
		active = new AssDialogue;
		c->ass->Events.push_back(*active);
	}
	if (selection.empty()) selection.insert(active);

	Commit(c, description, type | AssFile::COMMIT_DIAG_ADDREM);
	c->selectionController->SetSelectionAndActive(std::move(selection), active);
}

json::Object AddLines(Request& request) {
	auto c = request.c;
	auto position = Position(request).value_or(c->ass->Events.end());

	// Only touch the script once everything is known to be fine
	std::vector<std::unique_ptr<AssDialogue>> added;
	for (json::Object const& fields : static_cast<json::Array const&>(*agi::json_util::find(request.Arguments(), "lines"))) {
		if (!fields.contains("start_ms") && !fields.contains("first_frame"))
			throw ToolError(agi::format("lines[%d] needs start_ms or first_frame.", added.size()));
		if (!fields.contains("end_ms") && !fields.contains("last_frame"))
			throw ToolError(agi::format("lines[%d] needs end_ms or last_frame.", added.size()));

		auto line = std::make_unique<AssDialogue>();
		Edit(c, fields, *line);
		if (line->End < line->Start)
			throw ToolError(agi::format("lines[%d] ends before it starts.", added.size()));
		added.push_back(std::move(line));
	}

	std::vector<AssDialogue *> lines;
	for (auto& line : added) {
		lines.push_back(line.get());
		c->ass->Events.insert(position, *line.release());
	}
	Commit(c, _("add lines"), AssFile::COMMIT_DIAG_ADDREM);
	return Result(c, lines, true);
}

json::Object UpdateLines(Request& request) {
	auto c = request.c;

	// Change copies first, so that an error leaves the script as it is
	std::vector<std::pair<AssDialogue *, AssDialogueBase>> edited;
	std::unordered_map<AssDialogue *, size_t> index;
	int type = 0;
	for (json::Object const& change : static_cast<json::Array const&>(*agi::json_util::find(request.Arguments(), "changes"))) {
		for (auto line : request.FindLines(*GetArgument<std::vector<int>>(change, "ids"))) {
			auto [it, is_new] = index.try_emplace(line, edited.size());
			if (is_new) edited.emplace_back(line, *line);
			type |= Edit(c, change, edited[it->second].second);
		}
	}
	for (auto const& [line, fields] : edited) {
		if (fields.End < fields.Start)
			throw ToolError(agi::format("Line %d would end before it starts. Nothing was changed.", line->Id));
	}
	if (!type)
		throw ToolError("Nothing to change: the lines already are like that.");

	std::vector<AssDialogue *> lines;
	for (auto& [line, fields] : edited) {
		static_cast<AssDialogueBase&>(*line) = std::move(fields);
		lines.push_back(line);
	}
	Commit(c, _("edit lines"), type);
	return Result(c, lines, false);
}

json::Object DeleteLines(Request& request) {
	auto lines = InScriptOrder(request.FindLines(*request.Get<std::vector<int>>("ids")));
	RemoveLines(request.c, lines, _("delete lines"));
	return Result(request.c, {}, false);
}

json::Object DuplicateLines(Request& request) {
	auto c = request.c;
	auto lines = InScriptOrder(request.FindLines(*request.Get<std::vector<int>>("ids")));
	auto position = std::next(c->ass->iterator_to(*lines.back()));
	for (auto& line : lines) {
		line = new AssDialogue(*line);
		c->ass->Events.insert(position, *line);
	}
	Commit(c, _("duplicate lines"), AssFile::COMMIT_DIAG_ADDREM);
	return Result(c, lines, true);
}

json::Object MoveLines(Request& request) {
	auto c = request.c;
	auto position = Position(request);
	if (!position) throw ToolError("Give either before or after.");

	auto lines = request.FindLines(*request.Get<std::vector<int>>("ids"));
	std::set<AssDialogue *> moved(lines.begin(), lines.end());
	if (moved.size() != lines.size())
		throw ToolError("The same line is there twice.");
	// The line to put them before may be one of those which move
	while (*position != c->ass->Events.end() && moved.contains(&**position))
		++*position;

	for (auto line : lines) {
		c->ass->Events.erase(c->ass->iterator_to(*line));
		c->ass->Events.insert(*position, *line);
	}
	Commit(c, _("move lines"), AssFile::COMMIT_ORDER);
	return Result(c, {}, false);
}

json::Object SplitLine(Request& request) {
	auto c = request.c;
	auto line = request.FindLine(*request.Get<int>("id"));
	auto times = *request.Get<std::vector<int>>("times_ms");
	auto texts = request.Get<std::vector<std::string>>("texts");
	if (texts && texts->size() != times.size() + 1)
		throw ToolError(agi::format("There are %d parts, but %d texts.", times.size() + 1, texts->size()));

	std::vector<agi::Time> limits{line->Start};
	limits.insert(limits.end(), times.begin(), times.end());
	limits.push_back(line->End);
	if (std::ranges::adjacent_find(limits, std::ranges::greater_equal()) != limits.end())
		throw ToolError(agi::format("The times must be in order, between %d and %d.", static_cast<int>(line->Start), static_cast<int>(line->End)));

	std::vector<AssDialogue *> parts{line};
	auto position = std::next(c->ass->iterator_to(*line));
	for (size_t i = 0; i < times.size(); ++i) {
		parts.push_back(new AssDialogue(*line));
		c->ass->Events.insert(position, *parts.back());
	}
	for (size_t i = 0; i < parts.size(); ++i) {
		parts[i]->Start = limits[i];
		parts[i]->End = limits[i + 1];
		if (texts) parts[i]->Text = boost::replace_all_copy((*texts)[i], "\n", "\\N");
	}
	Commit(c, _("split"), AssFile::COMMIT_DIAG_ADDREM | AssFile::COMMIT_DIAG_FULL);
	return Result(c, parts, true);
}

json::Object JoinLines(Request& request) {
	auto c = request.c;
	auto lines = InScriptOrder(request.FindLines(*request.Get<std::vector<int>>("ids")));
	if (lines.size() < 2) throw ToolError("It takes at least two lines.");
	auto mode = request.Get<std::string>("mode").value_or("space");

	auto first = lines.front();
	auto end = first->End;
	std::string text;
	for (auto line : lines) {
		if (mode == "karaoke")
			text += agi::format("{\\k%d}", (line->End - line->Start) / 10);
		else if (line != first) {
			if (mode == "keep_first") continue;
			text += mode == "line_break" ? "\\N" : " ";
		}
		text += line->Text.get();
	}
	for (auto line : lines) end = std::max(end, line->End);

	first->Text = text;
	first->End = end;
	RemoveLines(c, {lines.begin() + 1, lines.end()}, _("join lines"), AssFile::COMMIT_DIAG_FULL);
	return Result(c, {first}, true);
}

json::Object SortLines(Request& request) {
	auto c = request.c;
	auto by = *request.Get<std::string>("by");
	auto compare = by == "end" ? AssFile::CompEnd
		: by == "style" ? AssFile::CompStyle
		: by == "actor" ? AssFile::CompActor
		: by == "effect" ? AssFile::CompEffect
		: by == "layer" ? AssFile::CompLayer
		: AssFile::CompStart;

	std::set<AssDialogue *> limit;
	if (auto ids = request.Get<std::vector<int>>("ids")) {
		auto lines = request.FindLines(*ids);
		limit.insert(lines.begin(), lines.end());
	}
	c->ass->Sort(compare, limit);
	Commit(c, _("sort"), AssFile::COMMIT_ORDER);
	return Result(c, {}, false);
}

template<bool (SubsController::*IsEmpty)() const, wxString (SubsController::*Description)() const, void (SubsController::*Step)()>
json::Object StepHistory(Request& request) {
	auto controller = request.c->subsController.get();
	json::Array changes;
	for (int i = request.Get<int>("count").value_or(1); i > 0 && !(controller->*IsEmpty)(); --i) {
		changes.push_back(from_wx((controller->*Description)()));
		(controller->*Step)();
	}
	if (changes.empty()) throw ToolError("There is no change left.");

	json::Object result;
	result["revision"] = controller->GetRevision();
	result["changes"] = std::move(changes);
	return JsonResult(result);
}
}

void AddEditTools(ToolMap& tools) {
	tools["add_lines"] = Immediate(AddLines);
	tools["update_lines"] = Immediate(UpdateLines);
	tools["delete_lines"] = Immediate(DeleteLines);
	tools["duplicate_lines"] = Immediate(DuplicateLines);
	tools["move_lines"] = Immediate(MoveLines);
	tools["split_line"] = Immediate(SplitLine);
	tools["join_lines"] = Immediate(JoinLines);
	tools["sort_lines"] = Immediate(SortLines);
	tools["undo"] = Immediate(StepHistory<&SubsController::IsUndoStackEmpty, &SubsController::GetUndoDescription, &SubsController::Undo>);
	tools["redo"] = Immediate(StepHistory<&SubsController::IsRedoStackEmpty, &SubsController::GetRedoDescription, &SubsController::Redo>);
}

}
