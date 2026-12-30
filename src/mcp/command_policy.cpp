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

/// @file command_policy.cpp
/// @brief Which commands MCP clients can run
/// @ingroup mcp

#include "command_policy.h"

#include <map>

namespace mcp {

CommandPolicy GetCommandPolicy(std::string_view command) {
	constexpr auto Replaced = CommandPolicy::Replaced;
	constexpr auto User = CommandPolicy::User;
	static const std::map<std::string_view, CommandPolicy> policies = {
		{"am/manager", {Replaced, "list_macros and run_macro. Only the user can load other scripts, as they can do anything"}},
		{"am/meta", {Replaced, "list_macros and run_macro"}},
		{"app/about", {User, "it only shows a dialog"}},
		{"app/exit", {User, "it would close Aegisub"}},
		{"app/language", {User, "it needs Aegisub to start again"}},
		{"app/options", {Replaced, "get_options and set_option"}},
		{"app/updates", {User, "it connects to the Internet"}},
		{"audio/open", {Replaced, "open_file"}},
		{"audio/save/clip", {Replaced, "save_file"}},
		{"edit/color/outline", {Replaced, "set_tags"}},
		{"edit/color/primary", {Replaced, "set_tags"}},
		{"edit/color/secondary", {Replaced, "set_tags"}},
		{"edit/color/shadow", {Replaced, "set_tags"}},
		{"edit/find_replace", {Replaced, "find_replace"}},
		{"edit/font", {Replaced, "set_tags"}},
		{"edit/line/copy", {Replaced, "list_lines or duplicate_lines, as the clipboard is that of the user"}},
		{"edit/line/cut", {Replaced, "move_lines or delete_lines, as the clipboard is that of the user"}},
		{"edit/line/paste", {Replaced, "add_lines, as the clipboard is that of the user"}},
		{"edit/line/paste/over", {Replaced, "update_lines, as the clipboard is that of the user"}},
		{"edit/redo", {Replaced, "redo"}},
		{"edit/undo", {Replaced, "undo"}},
		{"help/bugs", {User, "it opens a web page"}},
		{"help/contents", {User, "it opens a web page"}},
		{"help/irc", {User, "it opens a web page"}},
		{"help/video", {User, "it opens a web page"}},
		{"help/website", {User, "it opens a web page"}},
		{"keyframe/open", {Replaced, "open_file"}},
		{"keyframe/save", {Replaced, "save_file"}},
		{"subtitle/attachment", {Replaced, "manage_attachments"}},
		{"subtitle/close", {User, "it would close the window. close_file closes the script"}},
		{"subtitle/find", {Replaced, "find_replace"}},
		{"subtitle/find/next", {Replaced, "find_replace"}},
		{"subtitle/new", {Replaced, "close_file"}},
		{"subtitle/open", {Replaced, "open_file"}},
		{"subtitle/open/autosave", {Replaced, "open_file"}},
		{"subtitle/open/charset", {Replaced, "open_file"}},
		{"subtitle/open/video", {Replaced, "open_file"}},
		{"subtitle/properties", {Replaced, "set_script_info"}},
		{"subtitle/save", {Replaced, "save_subtitles"}},
		{"subtitle/save/as", {Replaced, "save_subtitles"}},
		{"subtitle/spellcheck", {Replaced, "check_spelling"}},
		{"time/shift", {Replaced, "shift_times"}},
		{"timecode/open", {Replaced, "open_file"}},
		{"timecode/save", {Replaced, "save_file"}},
		{"tool/export", {Replaced, "export_subtitles"}},
		{"tool/font_collector", {Replaced, "collect_fonts"}},
		{"tool/line/select", {Replaced, "set_selection, which can look for text too"}},
		{"tool/resampleres", {Replaced, "resample_resolution"}},
		{"tool/style/assistant", {Replaced, "update_lines, which can set the style of any lines"}},
		{"tool/style/manager", {Replaced, "list_styles, set_style, delete_styles and manage_style_catalog"}},
		{"tool/time/kanji", {Replaced, "match_karaoke"}},
		{"tool/time/postprocess", {Replaced, "postprocess_timing"}},
		{"tool/translation_assistant", {Replaced, "update_lines, which can translate any lines"}},
		{"video/copy_coordinates", {User, "it depends on where the mouse is"}},
		{"video/details", {Replaced, "get_status"}},
		{"video/jump", {Replaced, "seek_video"}},
		{"video/open", {Replaced, "open_file"}},
		{"video/open/dummy", {Replaced, "open_dummy_video"}},
	};
	auto it = policies.find(command);
	if (it != policies.end()) return it->second;

	if (command.starts_with("recent/")) return {Replaced, "open_file"};
	if (command.starts_with("automation/")) return {Replaced, "run_macro"};
	// These crash when the window isn't open
	if (command.starts_with("tool/styling_assistant/") || command.starts_with("tool/translation_assistant/"))
		return {User, "it is for a window which the user types in"};
	return {};
}

bool IsOptionProtected(std::string_view option) {
	for (std::string_view prefix : {
		"MCP/",
		// Scripts can do anything
		"Automation/", "Path/Automation/",
		// Connects to the Internet
		"App/Auto/Check For Updates", "Version/",
		// Only Aegisub has a use for these
		"App/First Start", "App/Hotkey Migrations"
	}) {
		if (option.starts_with(prefix)) return true;
	}
	return false;
}

}
