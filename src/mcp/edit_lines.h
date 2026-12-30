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

/// @file edit_lines.h
/// @brief Functions for the MCP tools which add or change lines
/// @ingroup mcp

#pragma once

#include "../ass_dialogue.h"
#include "../ass_file.h"

#include <libaegisub/cajun/elements.h>

#include <optional>
#include <vector>

class wxString;

namespace mcp {
class Request;

/// Change the members of a line which a client gave
/// @return The kind of change, for the commit
int EditLine(agi::Context *c, json::Object const& fields, AssDialogueBase& line);

/// Make a line from the members a client gave
/// @param what Tells the client which line is wrong
std::unique_ptr<AssDialogue> MakeLine(agi::Context *c, json::Object const& fields, std::string const& what);

/// Get where to put lines, from the arguments before and after
std::optional<EntryList<AssDialogue>::iterator> GetPosition(Request const& request);

/// Sort lines as in the script, and drop those given twice
std::vector<AssDialogue *> InScriptOrder(std::vector<AssDialogue *> lines);

/// Get the lines a tool acts on: those in its argument ids, or else all of them
std::vector<AssDialogue *> TargetLines(Request const& request);

/// Take lines out of the script and commit. The selection and the active line
/// stay the same as far as possible.
/// @param type Other changes made at the same time
void RemoveLines(agi::Context *c, std::vector<AssDialogue *> const& lines, wxString const& description, int type = 0);

/// Get the result of a change, with the lines the caller may want to use next
json::Object EditResult(agi::Context *c, std::vector<AssDialogue *> const& lines, bool show_ids);

}
