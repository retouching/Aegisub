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

/// @file tools_command.cpp
/// @brief MCP tools which run the commands and macros of Aegisub
/// @ingroup mcp

#include "command_policy.h"
#include "request.h"

#include "../ass_dialogue.h"
#include "../auto4_base.h"
#include "../command/command.h"
#include "../compat.h"
#include "../frame_main.h"
#include "../include/aegisub/context.h"
#include "../options.h"
#include "../project.h"
#include "../selection_controller.h"
#include "../subs_controller.h"
#include "../video_controller.h"

#include <libaegisub/format.h>
#include <libaegisub/fs.h>
#include <libaegisub/json.h>
#include <libaegisub/split.h>

#include <algorithm>
#include <boost/algorithm/string/trim.hpp>
#include <functional>
#include <wx/string.h>

namespace mcp {
namespace {
std::string Lower(std::string const& text) { return from_wx(to_wx(text).Lower()); }

/// Does a name or description contain all words of a search?
bool Matches(std::string const& text, std::optional<std::string> const& search) {
	if (!search) return true;
	auto lower = Lower(text);
	for (auto word : agi::Split(*search, ' ')) {
		if (lower.find(Lower(std::string(word))) == std::string::npos) return false;
	}
	return true;
}

/// Select the lines something has to be done with
void Select(Request const& request) {
	auto controller = request.c->selectionController.get();
	auto ids = request.Get<std::vector<int>>("ids");
	auto active = request.Get<int>("active_id");
	if (!ids && !active) return;

	Selection selection;
	if (ids) {
		auto lines = request.FindLines(*ids);
		selection.insert(lines.begin(), lines.end());
	}
	auto line = active ? request.FindLine(*active) : nullptr;
	if (selection.empty())
		selection.insert(line);
	else if (!line)
		line = selection.contains(controller->GetActiveLine()) ? controller->GetActiveLine() : request.FindLine(ids->front());
	else if (!selection.contains(line))
		throw ToolError("The active line must be one of the selected ones.");
	controller->SetSelectionAndActive(std::move(selection), line);
}

/// Describe what is selected and shown after a command or macro
/// @param revision Revision of the script before it
void DescribeState(agi::Context *c, int revision, json::Object& result) {
	int now = c->subsController->GetRevision();
	result["revision"] = now;
	result["script_changed"] = now != revision;

	auto selected = c->selectionController->GetSortedSelection();
	json::Array ids;
	constexpr size_t limit = 100;
	for (auto line : selected) {
		if (ids.size() == limit) break;
		ids.push_back(line->Id);
	}
	result["selected_ids"] = std::move(ids);
	if (selected.size() > limit) result["selected"] = static_cast<int>(selected.size());
	if (auto line = c->selectionController->GetActiveLine()) result["active_id"] = line->Id;
	if (c->project->VideoProvider()) result["frame"] = c->videoController->GetFrameN();
}

json::Object ListCommands(Request& request) {
	auto search = request.Get<std::string>("search");
	json::Array commands;
	for (auto name_view : cmd::get_registered_commands()) {
		std::string name(name_view);
		if (name.starts_with("automation/") || name.starts_with("recent/")) continue;
		auto command = cmd::get(name);
		auto help = from_wx(command->StrHelp());
		if (!Matches(name + " " + help + " " + from_wx(command->StrDisplay(request.c)), search)) continue;

		json::Object entry;
		entry["name"] = name;
		entry["description"] = help;
		auto policy = GetCommandPolicy(name);
		if (policy.kind == CommandPolicy::Replaced)
			entry["use_instead"] = std::string(policy.note);
		else if (policy.kind == CommandPolicy::User)
			entry["only_for_the_user"] = std::string(policy.note);
		else {
			if (!command->Validate(request.c)) entry["available"] = false;
			if (command->Type() & (cmd::COMMAND_TOGGLE | cmd::COMMAND_RADIO)) entry["active"] = command->IsActive(request.c);
		}
		commands.push_back(std::move(entry));
	}
	if (commands.empty()) throw ToolError("No command matches this.");
	json::Object result;
	result["commands"] = std::move(commands);
	return JsonResult(result);
}

/// Set an aspect ratio, which the command asks to the user
void SetAspectRatio(agi::Context *c, std::string const& value) {
	auto ratio = VideoController::ParseAspectRatio(value);
	if (!ratio)
		throw ToolError("Give the aspect ratio with value, such as 2.35, 16:9 or 853x480. It must be between 0.5 and 5.");
	c->videoController->Stop();
	c->videoController->SetAspectRatio(*ratio);
	c->frame->SetDisplayMode(1, -1);
}

json::Object RunCommand(Request& request) {
	auto c = request.c;
	auto name = *request.Get<std::string>("name");
	auto policy = GetCommandPolicy(name);
	if (policy.kind == CommandPolicy::Replaced)
		throw ToolError(agi::format("%s can't be used this way. Use %s instead.", name, policy.note));
	if (policy.kind == CommandPolicy::User)
		throw ToolError(agi::format("Only the user can use %s: %s.", name, policy.note));

	cmd::Command *command;
	try {
		command = cmd::get(name);
	}
	catch (cmd::CommandNotFound const&) {
		throw ToolError(agi::format("There is no command named %s. Use list_commands to find it.", name));
	}

	int revision = c->subsController->GetRevision();
	Select(request);
	if (!command->Validate(c))
		throw ToolError("This command can't be used now. It may need a video, audio or several selected lines: " + from_wx(command->StrHelp()));

	auto value = request.Get<std::string>("value");
	if (name == "video/aspect/custom")
		SetAspectRatio(c, value.value_or(""));
	else if (value)
		throw ToolError("This command doesn't take a value.");
	else
		(*command)(c);

	json::Object result;
	DescribeState(c, revision, result);
	if (command->Type() & (cmd::COMMAND_TOGGLE | cmd::COMMAND_RADIO)) result["active"] = command->IsActive(c);
	return JsonResult(result);
}

struct Macro {
	cmd::Command *command;
	Automation4::Script *script;
};

std::vector<Macro> GetMacros(agi::Context *c) {
	std::vector<Macro> macros;
	for (auto manager : {static_cast<Automation4::ScriptManager *>(config::global_scripts), static_cast<Automation4::ScriptManager *>(c->local_scripts.get())}) {
		for (auto const& script : manager->GetScripts()) {
			for (auto command : script->GetMacros()) macros.push_back({command, script.get()});
		}
	}
	return macros;
}

json::Object ListMacros(Request& request) {
	auto c = request.c;
	auto search = request.Get<std::string>("search");
	json::Array macros;
	for (auto const& [command, script] : GetMacros(c)) {
		auto title = from_wx(command->StrDisplay(c));
		auto file = script->GetPrettyFilename().string();
		bool available = command->Validate(c);
		auto help = from_wx(command->StrHelp());
		if (!Matches(title + " " + help + " " + file, search)) continue;

		json::Object entry;
		entry["name"] = std::string(command->name());
		entry["title"] = title;
		if (!help.empty()) entry["description"] = help;
		entry["script"] = file;
		if (!available) entry["available"] = false;
		if (command->Type() & cmd::COMMAND_TOGGLE) entry["active"] = command->IsActive(c);
		macros.push_back(std::move(entry));
	}

	json::Object result;
	result["macros"] = std::move(macros);
	json::Array failed;
	for (auto manager : {static_cast<Automation4::ScriptManager *>(config::global_scripts), static_cast<Automation4::ScriptManager *>(c->local_scripts.get())}) {
		for (auto const& script : manager->GetScripts()) {
			if (!script->GetLoadedState()) failed.push_back(script->GetPrettyFilename().string() + ": " + script->GetDescription());
		}
	}
	if (!failed.empty()) result["scripts_with_errors"] = std::move(failed);
	return JsonResult(result);
}

/// Answers the dialogs of a macro with what the client gave
class Answers final : public Automation4::Unattended {
	json::Array const *answers;
	Unattended *previous;

	/// Get the answer to the next dialog
	/// @param describe Describe it, in case there isn't one
	json::Object const *Next(std::function<json::Object ()> const& describe) {
		// It may still open dialogs once it has been cancelled
		if (stopped()) return nullptr;
		if (!answers || used == answers->size()) {
			dialog = describe();
			return nullptr;
		}
		return &static_cast<json::Object const&>((*answers)[used++]);
	}
	bool stopped() const { return dialog || !error.empty(); }

public:
	size_t used = 0;
	/// Dialog which had no answer
	std::optional<json::Object> dialog;
	std::string log, error;

	explicit Answers(json::Array const *answers) : answers(answers), previous(std::exchange(current, this)) { }
	~Answers() { current = previous; }

	bool Answer(Automation4::ScriptDialog& opened) override {
		auto answer = Next([&] { return opened.Describe(); });
		if (!answer) return false;
		try {
			if (answer->contains("paths"))
				throw Automation4::AutomationError("This dialog doesn't ask for files.");
			auto values = agi::json_util::find(*answer, "values");
			static const json::Object none;
			opened.Answer(values ? static_cast<json::Object const&>(*values) : none, agi::mcp::GetArgument<std::string>(*answer, "button"));
			return true;
		}
		catch (Automation4::AutomationError const& e) {
			error = agi::format("Answer %d doesn't fit the dialog: %s", used, e.GetMessage());
			dialog = opened.Describe();
			return false;
		}
	}

	std::optional<std::vector<std::string>> Answer(Automation4::FileDialog const& opened) override {
		auto describe = [&] {
			json::Object ret;
			ret["type"] = opened.save ? "save a file" : opened.multiple ? "open files" : "open a file";
			ret["message"] = opened.message;
			if (!opened.directory.empty()) ret["directory"] = opened.directory;
			if (!opened.file.empty()) ret["file"] = opened.file;
			ret["file_types"] = opened.wildcard;
			return ret;
		};
		auto answer = Next(describe);
		if (!answer) return {};
		auto paths = agi::mcp::GetArgument<std::vector<std::string>>(*answer, "paths");
		if (paths && !paths->empty() && (opened.multiple || paths->size() == 1)) {
			auto missing = std::ranges::find_if(*paths, [&](auto const& path) { return opened.must_exist && !agi::fs::FileExists(path); });
			if (missing == paths->end()) return paths;
			error = "There is no file named " + *missing;
		}
		else
			error = agi::format("Answer %d must have paths, with %s.", used, opened.multiple ? "the chosen files" : "a single file");
		dialog = describe();
		return {};
	}

	void Log(std::string const& text) override {
		// Some tell about each line
		if (log.size() < 20000) log += text;
	}
	void Fail(std::string const& text) override { if (!stopped()) error = "The macro ended with an error: " + text; }
};

json::Object RunMacro(Request& request) {
	auto c = request.c;
	auto name = *request.Get<std::string>("name");
	std::vector<cmd::Command *> found;
	for (auto const& macro : GetMacros(c)) {
		if (macro.command->name() == name) {
			found = {macro.command};
			break;
		}
		if (from_wx(macro.command->StrDisplay(c)) == name) found.push_back(macro.command);
	}
	if (found.empty()) throw ToolError(agi::format("There is no macro named %s. Use list_macros to see those there are.", name));
	if (found.size() > 1) throw ToolError("Several macros have this title. Use the name given by list_macros.");
	auto command = found.front();

	int revision = c->subsController->GetRevision();
	Select(request);
	if (!command->Validate(c)) throw ToolError("This macro can't be used with these lines: " + from_wx(command->StrHelp()));

	auto given = agi::json_util::find(request.Arguments(), "dialogs");
	auto answers = given ? &static_cast<json::Array const&>(*given) : nullptr;
	Answers user(answers);
	(*command)(c);

	json::Object result;
	DescribeState(c, revision, result);
	boost::trim(user.log);
	if (!user.log.empty()) result["log"] = user.log;
	if (user.dialog) {
		if (!user.error.empty()) result["error"] = user.error;
		result["dialog"] = std::move(*user.dialog);
		result["next_step"] = agi::format("The macro was stopped at this dialog, and changed nothing. Use run_macro again with answers to %s in dialogs.",
			user.error.empty() && user.used > 0 ? agi::format("the same %d dialogs and to this one", user.used) : std::string("it"));
	}
	else if (!user.error.empty())
		throw ToolError(user.error + (user.log.empty() ? "" : "\n" + user.log));
	else if (answers && user.used < answers->size())
		result["note"] = agi::format("The macro opened only %d dialogs, so that the other answers weren't used.", user.used);
	return JsonResult(result);
}
}

void AddCommandTools(ToolMap& tools) {
	tools["list_commands"] = Immediate(ListCommands);
	tools["run_command"] = Immediate(RunCommand);
	tools["list_macros"] = Immediate(ListMacros);
	tools["run_macro"] = Immediate(RunMacro);
}

}
