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

#include "libaegisub/mcp/tools.h"

#include "libaegisub/exception.h"
#include "libaegisub/format.h"
#include "libaegisub/json.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace agi::mcp {
namespace {
using json_util::Type;

/// What a tool does to the user's work
enum Effect {
	/// Nothing
	ReadOnly,
	/// Only changes which can be undone in Aegisub
	Reversible,
	/// Overwrites files or drops changes
	Destructive,
};

#define REGION R"({
	"type": "object",
	"description": "Only the part of the picture within this rectangle, in the script's coordinates. Small regions are enlarged",
	"properties": {
		"x": {"type": "number", "description": "Left side"},
		"y": {"type": "number", "description": "Top side"},
		"width": {"type": "number", "minimum": 1, "description": "Width"},
		"height": {"type": "number", "minimum": 1, "description": "Height"}
	},
	"required": ["x", "y", "width", "height"]
})"

#define EXPECTED_REVISION R"("expected_revision": {
	"type": "integer",
	"description": "Change nothing if the script's revision is no longer this one, because the user has edited it in the meantime"
})"

/// Members of a line, except for its ID
#define LINE_FIELDS R"(
	"start_ms": {"type": "integer", "minimum": 0},
	"end_ms": {"type": "integer", "minimum": 0},
	"first_frame": {"type": "integer", "description": "First video frame to show the line on, instead of start_ms"},
	"last_frame": {"type": "integer", "description": "Last video frame to show the line on, instead of end_ms"},
	"text": {"type": "string", "description": "Text with its override tags, where \\N is a line break"},
	"style": {"type": "string"},
	"actor": {"type": "string"},
	"effect": {"type": "string"},
	"layer": {"type": "integer", "minimum": 0},
	"margin_left": {"type": "integer", "minimum": 0},
	"margin_right": {"type": "integer", "minimum": 0},
	"margin_vertical": {"type": "integer", "minimum": 0},
	"comment": {"type": "boolean", "description": "Is this a comment, which isn't shown on the video?"}
)"

#define SHAPES R"("shapes": {
	"type": "array",
	"minItems": 1,
	"description": "Shapes, in the script's coordinates. They are filled where they overlap",
	"items": {
		"type": "object",
		"properties": {
			"type": {"type": "string", "enum": ["rectangle", "ellipse", "polygon", "curve", "path"], "description": "rectangle and ellipse need x, y, width and height, polygon and curve need points, and path needs path. curve is a closed smooth curve through all the points"},
			"x": {"type": "number", "description": "Left side"},
			"y": {"type": "number", "description": "Top side"},
			"width": {"type": "number", "minimum": 0},
			"height": {"type": "number", "minimum": 0},
			"radius": {"type": "number", "minimum": 0, "description": "Radius of the corners of a rectangle"},
			"points": {"type": "array", "items": {"type": "number"}, "minItems": 6, "description": "Coordinates of the points: x1, y1, x2, y2..."},
			"path": {"type": "string", "description": "Drawing commands of ASS, such as m 0 0 l 10 0 10 10"}
		},
		"required": ["type"]
	}
})"

/// Which frames to track, and how
#define TRACKING R"("frame": {"type": "integer", "description": "Frame in which this position is right. By default, the one Aegisub shows"},
	"first_frame": {"type": "integer", "description": "First frame to look at"},
	"last_frame": {"type": "integer", "description": "Last frame to look at. It stops earlier when the scene changes"},
	"line_id": {"type": "integer", "description": "Look at the frames of this line, instead of giving the first and last ones"},
	"search": {"type": "number", "minimum": 1, "maximum": 1000, "description": "How far it can go beyond where it is expected in the next frame, in the script's coordinates. Raise it when something fast is lost"},
	"max_hidden": {"type": "integer", "minimum": 0, "maximum": 200, "description": "For how many frames it can be hidden before giving up, 12 by default"},
	"name": {"type": "string", "description": "Name to tell it apart from others"})"

/// What to search for in the lines
#define FIND R"("find": {"type": "string", "description": "Text or regular expression to look for"},
	"field": {"type": "string", "enum": ["text", "style", "actor", "effect"], "description": "Where to look for it, the text by default"},
	"match": {"type": "string", "enum": ["contains", "whole", "regex"], "description": "Is it a part of the field (default), all of it, or a regular expression?"},
	"match_case": {"type": "boolean", "description": "Tell upper and lower case apart, off by default"},
	"skip_tags": {"type": "boolean", "description": "Look at the text as if it had no override tags"},
	"type": {"type": "string", "enum": ["dialogue", "comment"], "description": "Only look at the lines of this type"})"

/// A tool implemented by Aegisub
Tool AppTool(Effect effect, const char *name, const char *description, const char *properties, std::vector<std::string> required = {}) {
	json::Object schema;
	schema["type"] = "object";
	schema["properties"] = json_util::from_string(properties);
	schema["additionalProperties"] = false;
	if (!required.empty()) {
		json::Array names;
		for (auto& argument : required)
			names.push_back(std::move(argument));
		schema["required"] = std::move(names);
	}
	return {name, description, std::move(schema), effect == ReadOnly, effect == Destructive, false};
}

/// A tool implemented by the bridge. These only affect the connection.
Tool BridgeTool(const char *name, const char *description, const char *properties, std::vector<std::string> required = {}) {
	auto tool = AppTool(ReadOnly, name, description, properties, std::move(required));
	tool.bridge = true;
	return tool;
}

std::vector<Tool> MakeTools() {
	std::vector<Tool> tools;

	tools.push_back(BridgeTool("list_windows",
		"List the open Aegisub windows that accept connections, with the ID and the open script of each. "
		"Only needed when there are several: with a single one, the other tools connect to it by themselves.",
		"{}"));

	tools.push_back(BridgeTool("select_window",
		"Choose which Aegisub window the other tools act on.",
		R"({"id": {"type": "string", "description": "ID from list_windows"}})",
		{"id"}));

	tools.push_back(BridgeTool("launch_aegisub",
		"Start Aegisub and connect to its window. Only for when the user doesn't have it open already.",
		"{}"));
	tools.back().read_only = false;

	tools.push_back(AppTool(ReadOnly, "get_status",
		"Get the state of Aegisub: the open script, video and audio files, the video's resolution and frame rate, "
		"the script's resolution, the current frame, how many lines are selected, unsaved changes, and the dialog "
		"which keeps it busy if there is one. Call this first.",
		"{}"));

	tools.push_back(AppTool(ReadOnly, "list_lines",
		"Get subtitle lines, in the order of the script. Without arguments, get all of them; the arguments combine to "
		"narrow them down. Lines are identified by their ID, which stays the same when others are added or removed, "
		"unlike the number shown in the grid. Members which are missing have their default value: not a comment, layer "
		"0, empty actor and effect, and margins of 0, which stand for those of the style.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "description": "Only the lines with these IDs"},
			"selected": {"type": "boolean", "description": "Only the lines the user has selected"},
			"text": {"type": "string", "description": "Only the lines whose text, tags included, contains this, ignoring case"},
			"style": {"type": "string", "description": "Only the lines with this style"},
			"actor": {"type": "string", "description": "Only the lines with this actor"},
			"type": {"type": "string", "enum": ["dialogue", "comment"], "description": "Only the lines of this type"},
			"from_ms": {"type": "integer", "description": "Only the lines which end after this time"},
			"to_ms": {"type": "integer", "description": "Only the lines which start before this time"},
			"frames": {"type": "boolean", "description": "Also get the first and last video frames each line is visible on"},
			"offset": {"type": "integer", "minimum": 0, "description": "How many of the matching lines to skip, see next_offset in the result"},
			"limit": {"type": "integer", "minimum": 1, "maximum": 1000, "description": "How many lines to get at most, 200 by default"}
		})"));

	tools.push_back(AppTool(ReadOnly, "list_styles",
		"Get the styles of the script, with the number of lines which use each. Colors are &HAABBGGRR, where an alpha of "
		"00 is opaque. Sizes and positions are in the script's resolution.",
		"{}"));

	tools.push_back(AppTool(ReadOnly, "get_script_info",
		"Get the [Script Info] section of the script, and the list of its attached fonts and pictures.",
		"{}"));

	tools.push_back(AppTool(Reversible, "set_selection",
		"Select lines in the grid, to show them to the user or before a command which acts on the selected lines. Give either their ids or "
		"what to find in them.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines to select"},
			)" FIND R"(,
			"invert": {"type": "boolean", "description": "With find, use the lines which don't match instead"},
			"action": {"type": "string", "enum": ["set", "add", "remove", "keep"], "description": "Select only these lines (default), add them to the selection, remove them from it, or keep only them in it"},
			"active_id": {"type": "integer", "description": "ID of the line to open in the edit box, by default the first one"}
		})"));

	tools.push_back(AppTool(ReadOnly, "view_frame",
		"See a frame of the video, as Aegisub renders it with the subtitles. All positions, here and in the other tools, are "
		"in the script's coordinates (PlayRes), as in \\pos, and not in pixels of the image: the result tells which "
		"part of the script's coordinates the image shows. Use grid to read positions off the image, and region to "
		"enlarge a detail before giving an exact position. What the user sees in the window doesn't change.",
		R"({
			"frame": {"type": "integer", "description": "Frame number, starting at 0. The frame shown in the window by default"},
			"time_ms": {"type": "integer", "description": "Time of the frame, instead of its number"},
			"show": {"type": "string", "enum": ["all", "video", "subtitles"], "description": "Only the video, or only the subtitles on a gray background. Both by default"},
			"region": )" REGION R"(,
			"grid": {"type": "boolean", "description": "Draw a grid labeled with the script's coordinates"},
			"max_size": {"type": "integer", "minimum": 64, "maximum": 2048, "description": "Longest side of the image in pixels, 1280 by default"}
		})"));

	tools.push_back(AppTool(ReadOnly, "view_contact_sheet",
		"See several frames of the video in one image, evenly spread over a range. Each is labeled with its frame number. "
		"Good to find out when something appears, how it moves or where the scene changes.",
		R"({
			"from_frame": {"type": "integer", "description": "First frame"},
			"from_ms": {"type": "integer", "description": "Time of the first frame, instead of its number"},
			"to_frame": {"type": "integer", "description": "Last frame"},
			"to_ms": {"type": "integer", "description": "Time of the last frame, instead of its number"},
			"count": {"type": "integer", "minimum": 1, "maximum": 36, "description": "How many frames to show, 9 by default"},
			"show": {"type": "string", "enum": ["all", "video", "subtitles"], "description": "Only the video, or only the subtitles on a gray background. Both by default"},
			"region": )" REGION R"(,
			"max_size": {"type": "integer", "minimum": 256, "maximum": 2048, "description": "Width of the image in pixels, 1568 by default"}
		})"));

	tools.push_back(AppTool(ReadOnly, "get_sign_guide",
		"Read how to replace the text of a sign so that it looks like a part of the picture: covering it, matching it, following "
		"it, hiding it behind someone, checking it, and keeping it quick to draw. Read it once before this kind of work.",
		"{}"));

	tools.push_back(AppTool(ReadOnly, "measure_rendering",
		"Measure how long drawing the subtitles takes in each frame of a shot, with the renderer Aegisub uses here. Playback stutters "
		"when it comes close to frame_lasts_ms, and slower computers than this one need a margin. Use ids to find which lines take "
		"the most. get_sign_guide tells how to make them lighter.",
		R"({
			"first_frame": {"type": "integer", "description": "First frame of the shot"},
			"last_frame": {"type": "integer", "description": "Last frame of the shot"},
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "Only draw these lines. All of them by default"}
		})",
		{"first_frame", "last_frame"}));

	tools.push_back(AppTool(ReadOnly, "get_rendered_bounds",
		"Measure where lines appear on the video, with their borders and shadows, in the script's coordinates. Each line "
		"is rendered on its own: when several lines would overlap, Aegisub moves those without \\pos out of the way, "
		"which this doesn't take into account.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "maxItems": 100, "description": "IDs of the lines"},
			"frame": {"type": "integer", "description": "Frame to measure them on. By default, the one in the middle of each line"},
			"time_ms": {"type": "integer", "description": "Time of the frame, instead of its number"}
		})",
		{"ids"}));

	tools.push_back(AppTool(ReadOnly, "pick_colors",
		"Get the exact colors of a frame at some positions, for instance to match those of a sign. Colors are &HBBGGRR&, "
		"as in \\c.",
		R"({
			"points": {"type": "array", "minItems": 1, "maxItems": 100, "description": "Where to look, in the script's coordinates", "items": {
				"type": "object",
				"properties": {
					"x": {"type": "number", "description": "Horizontal position"},
					"y": {"type": "number", "description": "Vertical position"}
				},
				"required": ["x", "y"]
			}},
			"radius": {"type": "integer", "minimum": 0, "maximum": 50, "description": "Average the pixels up to this far from each point, 0 by default"},
			"frame": {"type": "integer", "description": "Frame number, starting at 0. The frame shown in the window by default"},
			"time_ms": {"type": "integer", "description": "Time of the frame, instead of its number"},
			"show": {"type": "string", "enum": ["all", "video", "subtitles"], "description": "Only the video, which is the default, only the subtitles on a gray background, or both"}
		})",
		{"points"}));

	tools.push_back(AppTool(Reversible, "seek_video",
		"Show a frame of the video to the user in the window. To look at a frame yourself, use view_frame.",
		R"({
			"frame": {"type": "integer", "description": "Frame number, starting at 0"},
			"time_ms": {"type": "integer", "description": "Time of the frame, instead of its number"}
		})"));

	tools.push_back(AppTool(ReadOnly, "view_audio",
		"See a part of the audio as a waveform above a spectrogram, with times in milliseconds. Speech shows up as "
		"stacked bright bands in the spectrogram. The start of each line is drawn in cyan with its number, and its end in pink.",
		R"({
			"from_ms": {"type": "integer", "description": "Start time"},
			"to_ms": {"type": "integer", "description": "End time, at most two minutes later. A few seconds give a precise view"},
			"lines": {"type": "boolean", "description": "Draw where the lines start and end, true by default"},
			"width": {"type": "integer", "minimum": 200, "maximum": 2048, "description": "Width of the image in pixels, 1280 by default"}
		})",
		{"from_ms", "to_ms"}));

	tools.push_back(AppTool(ReadOnly, "get_audio_levels",
		"Measure how loud the audio is over time, to find out exactly when someone starts or stops speaking. Levels are in "
		"dB: 0 is the loudest, and -96 is silence.",
		R"({
			"from_ms": {"type": "integer", "description": "Start time"},
			"to_ms": {"type": "integer", "description": "End time"},
			"step_ms": {"type": "integer", "minimum": 5, "maximum": 10000, "description": "Duration each level covers, 50 by default. There are at most 2000 levels"}
		})",
		{"from_ms", "to_ms"}));

	tools.push_back(AppTool(Reversible, "play",
		"Play a line or a range of the video and audio to the user. You can't hear it: use view_audio instead.",
		R"({
			"id": {"type": "integer", "description": "ID of the line to play"},
			"from_ms": {"type": "integer", "description": "Start time, instead of a line"},
			"to_ms": {"type": "integer", "description": "End time, instead of a line"}
		})"));

	tools.push_back(AppTool(Reversible, "stop", "Stop playing the video and audio.", "{}"));

	tools.push_back(AppTool(Reversible, "add_lines",
		"Add subtitle lines. They go at the end of the script unless before or after is given. The result has the IDs of "
		"the new lines, in the same order. Like all the tools which edit the script, it adds one step to the undo history.",
		R"({
			"lines": {"type": "array", "minItems": 1, "maxItems": 2000, "description": "The new lines. Each needs a start, an end and a text", "items": {
				"type": "object",
				"properties": {)" LINE_FIELDS R"(},
				"required": ["text"]
			}},
			"before": {"type": "integer", "description": "ID of the line to insert them before"},
			"after": {"type": "integer", "description": "ID of the line to insert them after"},
			)" EXPECTED_REVISION R"(
		})",
		{"lines"}));

	tools.push_back(AppTool(Reversible, "update_lines",
		"Change subtitle lines. Each change applies to all the lines in its ids, and only to the members it has. "
		"Use a single call for many lines: either all the changes are made or none is.",
		R"({
			"changes": {"type": "array", "minItems": 1, "maxItems": 2000, "description": "What to change", "items": {
				"type": "object",
				"properties": {
					"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines to change"},
					)" LINE_FIELDS R"(
				},
				"required": ["ids"]
			}},
			)" EXPECTED_REVISION R"(
		})",
		{"changes"}));

	tools.push_back(AppTool(Reversible, "delete_lines",
		"Delete subtitle lines. An empty script always gets a new empty line.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines to delete"},
			)" EXPECTED_REVISION R"(
		})",
		{"ids"}));

	tools.push_back(AppTool(Reversible, "duplicate_lines",
		"Copy subtitle lines. The copies go right after the last of the lines, and the result has their IDs.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines to copy"},
			)" EXPECTED_REVISION R"(
		})",
		{"ids"}));

	tools.push_back(AppTool(Reversible, "move_lines",
		"Move subtitle lines to another place of the script, in the order given. When lines on the same layer overlap, the "
		"later ones in the script are drawn above.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines to move"},
			"before": {"type": "integer", "description": "ID of the line to move them before"},
			"after": {"type": "integer", "description": "ID of the line to move them after"},
			)" EXPECTED_REVISION R"(
		})",
		{"ids"}));

	tools.push_back(AppTool(Reversible, "split_line",
		"Cut a subtitle line into several which follow each other. The first one keeps the ID. The times in \\move, \\t, "
		"\\fad and karaoke tags count from the start of each line, and aren't adjusted.",
		R"({
			"id": {"type": "integer", "description": "ID of the line to split"},
			"times_ms": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "Times to cut it at, in order"},
			"texts": {"type": "array", "items": {"type": "string"}, "description": "Text of each part: one more than there are times. All parts keep the whole text by default"},
			)" EXPECTED_REVISION R"(
		})",
		{"id", "times_ms"}));

	tools.push_back(AppTool(Reversible, "join_lines",
		"Merge subtitle lines into the first of them, which then lasts until the end of the last one.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 2, "description": "IDs of the lines to join"},
			"mode": {"type": "string", "enum": ["space", "line_break", "karaoke", "keep_first"], "description": "What to put between the texts: a space (default), a line break, or karaoke tags with the duration of each line. keep_first drops the texts of the others"},
			)" EXPECTED_REVISION R"(
		})",
		{"ids"}));

	tools.push_back(AppTool(Reversible, "sort_lines",
		"Sort the subtitle lines. Lines which are equal keep their order.",
		R"({
			"by": {"type": "string", "enum": ["start", "end", "style", "actor", "effect", "layer"], "description": "What to sort them by"},
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 2, "description": "Only sort these lines, among the places they take"},
			)" EXPECTED_REVISION R"(
		})",
		{"by"}));

	tools.push_back(AppTool(Reversible, "find_replace",
		"Find text in the lines, and replace it if replace_with is given. To only narrow lines down, list_lines is simpler. The result "
		"shows the lines as they are afterwards.",
		R"({
			)" FIND R"(,
			"replace_with": {"type": "string", "description": "What to put in its place, which can be empty. With a regular expression, $1 is its first group and a backslash has to be doubled, as in \\\\N"},
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines to look at, all of them by default"},
			)" EXPECTED_REVISION R"(
		})",
		{"find"}));

	tools.push_back(AppTool(Reversible, "shift_times",
		"Move lines in time, all of them by default, for instance when the video has a different beginning.",
		R"({
			"ms": {"type": "integer", "description": "How much later, in milliseconds. Negative for earlier"},
			"frames": {"type": "integer", "description": "How much later, in frames of the video, instead of ms"},
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines to move"},
			"from_id": {"type": "integer", "description": "Move this line and all those after it in the script, instead of giving ids"},
			"times": {"type": "string", "enum": ["both", "start", "end"], "description": "Which times to move, both by default"},
			)" EXPECTED_REVISION R"(
		})"));

	tools.push_back(AppTool(Reversible, "postprocess_timing",
		"Correct the times of lines which were timed to the voices: start them a bit earlier and end them later, join those which "
		"almost touch, and snap them to scene changes. Only what is given is done, in this order. Common values are 100 and 350 for the leads, 300 "
		"for gaps, 50 for overlaps, and 150 to 250 for keyframes. Comments are left alone.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines to correct, all of them by default. Others aren't taken into account"},
			"styles": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Only the lines with these styles. Leave out those of signs and songs"},
			"lead_in_ms": {"type": "integer", "minimum": 0, "description": "Start lines this much earlier, unless another one is there"},
			"lead_out_ms": {"type": "integer", "minimum": 0, "description": "End lines this much later, unless another one is there"},
			"max_gap_ms": {"type": "integer", "minimum": 0, "description": "Join lines with at most this much time between them"},
			"max_overlap_ms": {"type": "integer", "minimum": 0, "description": "Separate lines which overlap by at most this"},
			"bias": {"type": "number", "minimum": 0, "maximum": 1, "description": "Where joined lines meet: 0 is the end of the first one, 1 the start of the second, 0.9 by default"},
			"start_before_keyframe_ms": {"type": "integer", "minimum": 0, "description": "Move starts to a keyframe which comes at most this much later"},
			"start_after_keyframe_ms": {"type": "integer", "minimum": 0, "description": "Move starts to a keyframe which was at most this much earlier"},
			"end_before_keyframe_ms": {"type": "integer", "minimum": 0, "description": "Move ends to a keyframe which comes at most this much later"},
			"end_after_keyframe_ms": {"type": "integer", "minimum": 0, "description": "Move ends to a keyframe which was at most this much earlier"},
			)" EXPECTED_REVISION R"(
		})"));

	tools.push_back(AppTool(Reversible, "resample_resolution",
		"Change the resolution of the script to that of the video, or to another one, and move and resize everything along so that "
		"it looks the same. Also converts colors when the video has another color matrix.",
		R"({
			"width": {"type": "integer", "minimum": 1, "maximum": 999999, "description": "New width, that of the video by default"},
			"height": {"type": "integer", "minimum": 1, "maximum": 999999, "description": "New height, that of the video by default"},
			"source_width": {"type": "integer", "minimum": 1, "maximum": 999999, "description": "Width the lines are made for, that of the script by default"},
			"source_height": {"type": "integer", "minimum": 1, "maximum": 999999, "description": "Height the lines are made for, that of the script by default"},
			"aspect_ratio": {"type": "string", "enum": ["stretch", "add_borders", "remove_borders"], "description": "Needed when the aspect ratio changes: is the new picture stretched, or does it show more or less of the sides?"},
			"margin_left": {"type": "integer", "description": "How much the new picture has more on this side, instead of aspect_ratio. Negative for less"},
			"margin_right": {"type": "integer", "description": "The same on the right"},
			"margin_top": {"type": "integer", "description": "The same at the top"},
			"margin_bottom": {"type": "integer", "description": "The same at the bottom"},
			"convert_colors": {"type": "boolean", "description": "Convert the colors to the matrix of the video if it isn't that of the script, on by default"},
			"source_matrix": {"type": "string", "enum": ["TV.601", "PC.601", "TV.709", "PC.709", "TV.FCC", "PC.FCC", "TV.240M", "PC.240M"], "description": "Convert the colors from this matrix"},
			"matrix": {"type": "string", "enum": ["TV.601", "PC.601", "TV.709", "PC.709", "TV.FCC", "PC.FCC", "TV.240M", "PC.240M"], "description": "Convert the colors to this matrix"},
			)" EXPECTED_REVISION R"(
		})"));

	tools.push_back(AppTool(Reversible, "transform_framerate",
		"Convert the times of the whole script, tags included, from a video at some frame rate to the same video at another one, such as "
		"after a PAL speedup. Every line stays on the same frames.",
		R"({
			"from_fps": {"type": "string", "description": "Frame rate the script is for: a number, a fraction such as 24000/1001, or video for that of the open video"},
			"to_fps": {"type": "string", "description": "Frame rate to convert to, in the same way"},
			)" EXPECTED_REVISION R"(
		})",
		{"from_fps", "to_fps"}));

	tools.push_back(AppTool(Reversible, "check_spelling",
		"Find the words which aren't in the user's dictionary, with suggestions. Names often aren't in there either, so only correct what "
		"is really wrong, with find_replace or update_lines.",
		R"({
			"language": {"type": "string", "description": "Dictionary to use, such as en_US or fr_FR, by default the one the user chose. An unknown one gives the list of those which exist"},
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines to check, all of them by default"},
			"styles": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Only the lines with these styles"},
			"comments": {"type": "boolean", "description": "Check comments too"},
			"add_words": {"type": "array", "items": {"type": "string"}, "description": "Words to add to the user's dictionary first, if the user wants to"},
			"remove_words": {"type": "array", "items": {"type": "string"}, "description": "Words to remove from the user's dictionary first"}
		})"));

	tools.push_back(AppTool(Reversible, "match_karaoke",
		"Give the karaoke times of lines in romaji to the same lines in Japanese, by grouping the syllables with the characters they are "
		"for. Works without groups most of the time: check those in the result. The text is replaced along with its tags, and lines which fail "
		"stay as they are.",
		R"({
			"source_style": {"type": "string", "description": "Style of the lines in romaji, which have karaoke tags"},
			"target_style": {"type": "string", "description": "Style of the lines in Japanese, in the same order"},
			"pairs": {"type": "array", "minItems": 1, "description": "Lines to match, instead of styles", "items": {
				"type": "object",
				"properties": {
					"source_id": {"type": "integer", "description": "ID of the line in romaji"},
					"target_id": {"type": "integer", "description": "ID of the line in Japanese"},
					"groups": {"type": "array", "description": "How to group the whole line, for when it can't be guessed", "items": {
						"type": "object",
						"properties": {
							"syllables": {"type": "integer", "minimum": 0, "description": "How many of the next syllables"},
							"characters": {"type": "integer", "minimum": 0, "description": "How many of the next characters they are for"}
						},
						"required": ["syllables", "characters"]
					}}
				},
				"required": ["source_id", "target_id"]
			}},
			)" EXPECTED_REVISION R"(
		})"));

	tools.push_back(AppTool(Reversible, "set_style",
		"Change a style, or create it if there is none with this name. What isn't given stays the same, or is that of "
		"Aegisub's default style for a new one. All lines which use the style change with it. Colors can be &HAABBGGRR or #RRGGBB.",
		R"({
			"name": {"type": "string", "description": "Name of the style"},
			"new_name": {"type": "string", "description": "Rename the style, also in the lines which use it"},
			"copy_from": {"type": "string", "description": "Name of the style to take what isn't given from"},
			"font": {"type": "string", "description": "Name of the font family"},
			"size": {"type": "number", "minimum": 0, "description": "Font size"},
			"primary_color": {"type": "string", "description": "Color of the text"},
			"secondary_color": {"type": "string", "description": "Color of karaoke syllables before they are sung"},
			"outline_color": {"type": "string", "description": "Color of the outline"},
			"shadow_color": {"type": "string", "description": "Color of the shadow"},
			"bold": {"type": "boolean", "description": "Bold"},
			"italic": {"type": "boolean", "description": "Italic"},
			"underline": {"type": "boolean", "description": "Underline"},
			"strikeout": {"type": "boolean", "description": "Strikeout"},
			"scale_x": {"type": "number", "minimum": 0, "description": "Horizontal scale in percent"},
			"scale_y": {"type": "number", "minimum": 0, "description": "Vertical scale in percent"},
			"spacing": {"type": "number", "description": "Extra space between characters"},
			"angle": {"type": "number", "description": "Rotation in degrees, counterclockwise"},
			"border_style": {"type": "integer", "enum": [1, 3, 4], "description": "1: outline and shadow; 3: opaque box; 4: a single box behind all lines"},
			"outline": {"type": "number", "minimum": 0, "description": "Width of the outline"},
			"shadow": {"type": "number", "minimum": 0, "description": "Distance of the shadow"},
			"alignment": {"type": "integer", "minimum": 1, "maximum": 9, "description": "Position on the screen as on a numeric keypad: 2 is bottom center, 8 is top center"},
			"margin_left": {"type": "integer", "minimum": 0, "description": "Left margin"},
			"margin_right": {"type": "integer", "minimum": 0, "description": "Right margin"},
			"margin_vertical": {"type": "integer", "minimum": 0, "description": "Vertical margin"},
			"encoding": {"type": "integer", "minimum": -1, "maximum": 255, "description": "Font encoding, 1 unless the font needs another one"},
			)" EXPECTED_REVISION R"(
		})",
		{"name"}));

	tools.push_back(AppTool(Reversible, "delete_styles",
		"Delete styles of the script. Fails if lines use one of them, unless replace_with is given.",
		R"({
			"names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Names of the styles to delete"},
			"replace_with": {"type": "string", "description": "Name of the style to give to the lines which use them"},
			)" EXPECTED_REVISION R"(
		})",
		{"names"}));

	tools.push_back(AppTool(Reversible, "set_script_info",
		"Change entries of the [Script Info] section, such as Title, PlayResX, PlayResY, WrapStyle or ScaledBorderAndShadow. "
		"Changing the resolution this way doesn't move nor resize the existing lines.",
		R"({
			"entries": {"type": "array", "minItems": 1, "description": "Entries to set", "items": {
				"type": "object",
				"properties": {
					"name": {"type": "string"},
					"value": {"type": "string", "description": "Leave it out to remove the entry"}
				},
				"required": ["name"]
			}},
			)" EXPECTED_REVISION R"(
		})",
		{"entries"}));

	tools.push_back(AppTool(Reversible, "undo",
		"Undo the last changes to the script, whether you or the user made them: the result tells which. Yours are marked with (AI).",
		R"({
			"count": {"type": "integer", "minimum": 1, "maximum": 100, "description": "How many changes to undo, 1 by default"},
			)" EXPECTED_REVISION R"(
		})"));

	tools.push_back(AppTool(Reversible, "redo",
		"Redo the last changes which were undone.",
		R"({
			"count": {"type": "integer", "minimum": 1, "maximum": 100, "description": "How many changes to redo, 1 by default"},
			)" EXPECTED_REVISION R"(
		})"));

	tools.push_back(AppTool(ReadOnly, "get_line_geometry",
		"Get where lines are and how they are transformed, from their override tags and style: position, movement, origin of the "
		"rotations, alignment, rotation, scale, shear and clip. This doesn't take \\t into account. Use get_rendered_bounds for the "
		"area they really take.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "maxItems": 1000, "description": "IDs of the lines"}
		})",
		{"ids"}));

	tools.push_back(AppTool(Reversible, "set_tags",
		"Set override tags at the start of lines, in place of the same tags there. The rest of the text stays the same. For "
		"instance \\pos(320,50)\\frz15\\blur0.6, or \\move, \\fad, \\t, \\an, \\fscx or \\1c.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines"},
			"tags": {"type": "string", "description": "Tags to set, without the braces"},
			"remove": {"type": "array", "items": {"type": "string"}, "description": "Names of tags to remove from the whole text first, such as \\clip"},
			)" EXPECTED_REVISION R"(
		})",
		{"ids"}));

	tools.push_back(AppTool(Reversible, "offset_position",
		"Move lines on the screen by a distance, along with their \\pos, \\move, \\org and \\clip. Lines without a position get one, "
		"where they would be by default plus the distance.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines"},
			"x": {"type": "number", "description": "Distance to the right, in the script's coordinates"},
			"y": {"type": "number", "description": "Distance to the bottom"},
			"move_clip": {"type": "boolean", "description": "Move the clip along, true by default"},
			)" EXPECTED_REVISION R"(
		})",
		{"ids", "x", "y"}));

	tools.push_back(AppTool(Reversible, "set_perspective",
		"Lay lines flat on a surface of the video, such as a sign seen from the side: finds the \\pos, \\org, \\frx, \\fry, "
		"\\frz, \\fax, \\fscx and \\fscy which do it, and replaces those the lines have. Find the corners with view_frame and its "
		"region argument first, and look at the result afterwards. Layers of the same text stay on top of each other. "
		"If the surface moves, then use track_region with the perspective model and apply_track. Needs an open video.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "maxItems": 100, "description": "IDs of the lines, with text or drawings"},
			"points": {"type": "array", "items": {"type": "number"}, "minItems": 8, "maxItems": 8, "description": "Corners of the surface: x1, y1, x2, y2..., clockwise from the one where the top left corner of the text goes, in the script's coordinates"},
			"fit": {"type": "string", "enum": ["inside", "stretch", "keep"], "description": "How large to make each line. inside, the default, makes it as large as possible without changing its proportions. stretch fills the surface. keep only changes the perspective, for a text which already has the right size"},
			"size": {"type": "number", "minimum": 1, "maximum": 1000, "description": "Percentage of that size, 100 by default. Use less to leave a margin around the text"},
			"aspect_ratio": {"type": "number", "minimum": 0.01, "maximum": 100, "description": "Width of the surface divided by its height, as seen from the front. By default, guessed from the lengths of its sides, which is wrong if it is seen at a sharp angle"},
			)" EXPECTED_REVISION R"(
		})",
		{"ids", "points"}));

	tools.push_back(AppTool(Reversible, "set_clip",
		"Only show the part of lines which is inside some shapes, or outside of them, for instance to put a sign behind "
		"someone. Replaces the clip they have. Look at the result with view_frame. The user can then adjust it with the "
		"clip tools. To remove a clip, use set_tags.",
		R"({
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines"},
			)" SHAPES R"(,
			"inverse": {"type": "boolean", "description": "Hide what is inside the shapes instead"},
			)" EXPECTED_REVISION R"(
		})",
		{"ids", "shapes"}));

	tools.push_back(AppTool(Reversible, "draw_shape",
		"Draw filled shapes on the video with a subtitle line, for instance to cover a sign before writing over it. Over a pattern, "
		"draw one for each zone of color, each on its own layer. "
		"It has no outline nor shadow, and the primary color of its style unless tags say otherwise. Look at the result with view_frame, "
		"and give the id to correct it.",
		R"({
			)" SHAPES R"(,
			"tags": {"type": "string", "description": "Override tags for the line, such as \\1c&H203040&\\blur1. \\pos is already set"},
			"id": {"type": "integer", "description": "Change the shapes of this line instead of adding one. What isn't given stays the same"},
			"start_ms": {"type": "integer", "minimum": 0, "description": "Start time"},
			"end_ms": {"type": "integer", "minimum": 0, "description": "End time"},
			"first_frame": {"type": "integer", "description": "First video frame to show it on, instead of start_ms"},
			"last_frame": {"type": "integer", "description": "Last video frame to show it on, instead of end_ms"},
			"style": {"type": "string", "description": "Style of the line"},
			"layer": {"type": "integer", "minimum": 0, "description": "Layer of the line. Higher ones are drawn above"},
			"actor": {"type": "string", "description": "Actor of the line"},
			"effect": {"type": "string", "description": "Effect of the line"},
			"before": {"type": "integer", "description": "ID of the line to insert it before. At the end by default"},
			"after": {"type": "integer", "description": "ID of the line to insert it after"},
			)" EXPECTED_REVISION R"(
		})",
		{"shapes"}));

	tools.push_back(AppTool(ReadOnly, "track_region",
		"Follow a part of the picture through the video: a sign, a screen, a piece of clothing. Look at the frame with "
		"view_frame first to get precise coordinates. The region should be on a single flat surface, contain details, and leave "
		"out what moves differently. Track the surface behind the text to replace, not only the text. It works backwards too. "
		"This doesn't change the script: check the result with view_track, then use apply_track. If it isn't done in time, "
		"it goes on in the background, and get_track waits for it.",
		R"({
			"region": )" REGION R"(,
			"points": {"type": "array", "items": {"type": "number"}, "minItems": 6, "description": "Polygon around the region instead of a rectangle: x1, y1, x2, y2..., in the script's coordinates. For a tilted sign, give its four corners"},
			"model": {"type": "string", "enum": ["position", "position_scale", "position_rotation", "similarity", "affine", "perspective"], "description": "How it can change. The simplest one which fits is the most stable. similarity is position, scale and rotation, and is the default. affine can also stretch and shear. perspective is for flat surfaces which turn relative to the camera"},
			"exclude": {"type": "array", "items": {"type": "array", "items": {"type": "number"}, "minItems": 6}, "description": "Polygons to ignore within the region, such as something in front of it in this frame"},
			)" TRACKING R"(
		})"));

	tools.push_back(AppTool(ReadOnly, "track_points",
		"Follow points which don't all move together, such as those of a face, of cloth or of water. Choose corners and other "
		"details which can be told apart from what is around. With apply_track, drawings and clips bend with the points, "
		"and text follows them as a whole. For something flat, track_region is more accurate.",
		R"({
			"points": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 200, "description": "Coordinates of the points: x1, y1, x2, y2..., in the script's coordinates"},
			"size": {"type": "number", "minimum": 4, "maximum": 400, "description": "Size of the square to recognize around each point, in the script's coordinates. Small ones follow details better, large ones are safer"},
			)" TRACKING R"(
		})",
		{"points"}));

	tools.push_back(AppTool(ReadOnly, "place_track",
		"Make a track by hand: tell where something is in some frames, as seen with view_frame, and it goes straight from one to "
		"the next. Nothing is searched for in the video. Use it for what the other tools lose, for a movement of your own, or to "
		"cut out what passes in front of a sign: draw the outline of a person or an object every few frames, then give this track "
		"to apply_track in behind. More frames are needed where the speed or the shape changes. Animated characters usually keep the "
		"same drawing for 2 or 3 frames, then jump to the next one: find in which frames it changes, use hold, and give the "
		"outline of each drawing. Check it with view_track, and add or change frames with correct_track.",
		R"({
			"positions": {"type": "array", "minItems": 1, "maxItems": 2000, "description": "Where it is, in at least the first and last frames. One is enough for something which doesn't move, with hold and last_frame. Lines to move with it have to be placed on the first one given here", "items": {"type": "object", "properties": {
				"frame": {"type": "integer", "description": "Video frame"},
				"points": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 400, "description": "x1, y1, x2, y2..., in the script's coordinates, with the same points in the same order in each frame, unless hold is used. One point is enough to follow a position, two tell the scale and rotation, and the four corners of something flat its perspective. For an outline, go around it"}
			}, "required": ["frame", "points"]}},
			"hold": {"type": "boolean", "description": "Stay at each position until the next one instead of going there gradually. An outline can then have another number of points in each"},
			"last_frame": {"type": "integer", "description": "With hold, the frame until which it stays at the last position"},
			"name": {"type": "string", "description": "Name to tell it apart from others"}
		})",
		{"positions"}));

	tools.push_back(AppTool(ReadOnly, "list_tracks",
		"List what was tracked and how it went.", "{}"));

	tools.push_back(AppTool(ReadOnly, "get_track",
		"Get where something tracked is in each frame. Waits until it is done. x and y are those of its center, scale is 1 "
		"and rotation 0 in the frame it was given in. A confidence below 0.75, a visible part below 0.55 or a guessed position needs a look with view_track.",
		R"({
			"id": {"type": "integer", "description": "ID of the track"},
			"from_frame": {"type": "integer", "description": "First frame to get"},
			"to_frame": {"type": "integer", "description": "Last frame to get"},
			"count": {"type": "integer", "minimum": 0, "maximum": 500, "description": "How many frames to get, evenly spread. 25 by default, 0 to only know how it went"},
			"corners": {"type": "boolean", "description": "Also get the outline in each frame, as x1, y1, x2, y2... This is always there for affine and perspective"}
		})",
		{"id"}));

	tools.push_back(AppTool(ReadOnly, "view_track",
		"See the outline of something tracked on several frames of the video, to check it. The outline is green where it is "
		"reliable, yellow where it is less so, and red where it is guessed. Compare how it lies on the picture between frames.",
		R"({
			"id": {"type": "integer", "description": "ID of the track"},
			"frames": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "maxItems": 25, "description": "Frames to see. By default, some spread evenly and the least reliable ones"},
			"count": {"type": "integer", "minimum": 1, "maximum": 25, "description": "How many frames to see when they aren't given, 9 by default"},
			"zoom": {"type": "boolean", "description": "Only show what is around it, which is the default. Otherwise, show whole frames"},
			"show": {"type": "string", "enum": ["video", "all"], "description": "Also show the subtitles with all, to check a line which follows it. Only the video by default"},
			"outline": {"type": "boolean", "description": "Draw the outline. It is by default"},
			"max_size": {"type": "integer", "minimum": 256, "maximum": 2048, "description": "Width of the image in pixels, 1568 by default"}
		})",
		{"id"}));

	tools.push_back(AppTool(ReadOnly, "show_track",
		"Show something tracked in Aegisub's window, for the user: its outline and its path, with the same colors as view_track, "
		"which move along with the video. It can be shown while it is still being tracked. The user can then drag it with the mouse "
		"where it is wrong, which does the same as correct_track. get_track tells which frames were corrected.",
		R"({
			"id": {"type": "integer", "description": "ID of the track"},
			"show": {"type": "boolean", "description": "Show it, which is the default, or go back to the standard tool of the video"}
		})",
		{"id"}));

	tools.push_back(AppTool(ReadOnly, "correct_track",
		"Tell where something tracked really is in a frame, when view_track shows that it is off or it was lost. It is followed "
		"again from there in both directions, up to the other frames where the position was given. Something placed by hand "
		"only goes through this position too, or stays there until the next one with hold.",
		R"({
			"id": {"type": "integer", "description": "ID of the track"},
			"frame": {"type": "integer", "description": "Frame to correct"},
			"points": {"type": "array", "items": {"type": "number"}, "minItems": 2, "description": "Where the points it was given with are in this frame: x1, y1, x2, y2..., in the same order and in the script's coordinates. For a rectangle, these are its corners, clockwise from the top left one"},
			"move_x": {"type": "number", "description": "Move it right by this much instead, compared to where it is now"},
			"move_y": {"type": "number", "description": "Move it down by this much"}
		})",
		{"id", "frame"}));

	tools.push_back(AppTool(ReadOnly, "smooth_track",
		"Remove small shakes from a track. Too much of it makes the text lag behind sudden moves. It replaces the previous "
		"smoothing, and applies to lines when apply_track is used again.",
		R"({
			"id": {"type": "integer", "description": "ID of the track"},
			"frames": {"type": "number", "minimum": 0, "maximum": 100, "description": "About how many frames to average. 0 to use what was measured as it is, 3 to 9 for most cases"}
		})",
		{"id", "frames"}));

	tools.push_back(AppTool(Reversible, "apply_track",
		"Make lines follow something tracked. Position them on the frame it was tracked from first, as they should look there. "
		"They are replaced with copies which follow it with \\move and \\t, or of a frame each where it doesn't go straight, and are "
		"kept as comments. "
		"Rotation, perspective, scale, borders, clips, fades, animations and karaoke are taken care of. Use it again with the same "
		"lines after a correction: the previous copies are replaced. Check it with view_track and show set to all. "
		"It can also hide lines behind something which passes in front of them, whether they move or not.",
		R"({
			"id": {"type": "integer", "description": "ID of the track to follow. Without it, the lines stay where they are, and only behind or inside applies"},
			"behind": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "maxItems": 20, "description": "IDs of tracks whose outlines are in front of the lines, which are hidden there: someone who walks past a sign, for instance. This replaces the clip of the lines"},
			"inside": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "maxItems": 20, "description": "The other way around: the lines can only be seen inside these outlines, such as a window"},
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines"},
			"placed_frame": {"type": "integer", "description": "Frame in which the lines are at the right place. By default, the one it was tracked from"},
			"model": {"type": "string", "enum": ["position", "similarity", "affine", "perspective"], "description": "What to follow: only its position, or also its scale and rotation, and so on. By default, all of it for a region, and similarity for points"},
			"scale_borders": {"type": "boolean", "description": "Change the size of borders, shadows and blur with the scale, which is the default"},
			"move_clip": {"type": "boolean", "description": "Have clips follow too, which is the default. Otherwise they stay where they are"},
			"bend": {"type": "boolean", "description": "Move each point of drawings, instead of using rotations. This is the default for points"},
			"use_move": {"type": "boolean", "description": "Use \\move and \\t where possible, which is the default. Otherwise each position gets a line"},
			"light": {"type": "boolean", "description": "Make texts which xy-VSFilter draws faster, when 10 or more change their size together: it stays the same for a few frames where the tolerance allows it, and words are joined with \\h. This makes more lines"},
			"tolerance": {"type": "number", "minimum": 0, "maximum": 10, "description": "How far from the track \\move and \\t can be, in the script's coordinates. 0.1 by default"},
			"keep_original": {"type": "boolean", "description": "Keep the lines as comments, which is the default. Otherwise they are deleted"},
			)" EXPECTED_REVISION R"(
		})",
		{"ids"}));

	tools.push_back(AppTool(ReadOnly, "delete_track",
		"Forget something tracked, or stop tracking it. Lines which follow it stay as they are.",
		R"({
			"id": {"type": "integer", "description": "ID of the track"}
		})",
		{"id"}));

	tools.push_back(AppTool(Destructive, "open_file",
		"Open a subtitle, video, audio, timecodes or keyframes file in the window, in place of the current one of this kind. "
		"The result is that of get_status. A long video may take minutes to index the first time.",
		R"({
			"path": {"type": "string", "description": "Absolute path of the file"},
			"type": {"type": "string", "enum": ["subtitles", "video", "audio", "timecodes", "keyframes"], "description": "What to open it as. By default, it depends on the extension. Use subtitles to read those inside of a video, and audio for its sound"},
			"track": {"type": "integer", "minimum": 0, "description": "Number of the track to open, for files which have several of this kind. Without it, the error lists them"},
			"encoding": {"type": "string", "description": "Character set of a subtitle file, detected by default"},
			"discard_changes": {"type": "boolean", "description": "Open the subtitles even though the current ones have unsaved changes, which are lost. Ask the user first"}
		})",
		{"path"}));

	tools.push_back(AppTool(Destructive, "close_file",
		"Close one of the open files. Closing the subtitles starts a new script.",
		R"({
			"type": {"type": "string", "enum": ["subtitles", "video", "audio", "timecodes", "keyframes"], "description": "What to close"},
			"discard_changes": {"type": "boolean", "description": "Close the subtitles even though they have unsaved changes, which are lost. Ask the user first"}
		})",
		{"type"}));

	tools.push_back(AppTool(Destructive, "save_subtitles",
		"Save the script to the file it was opened from, or to another one, which then becomes the open file.",
		R"({
			"path": {"type": "string", "description": "Absolute path of another file, ending in .ass"},
			"overwrite": {"type": "boolean", "description": "Replace this other file if it exists"}
		})"));

	tools.push_back(AppTool(Destructive, "export_subtitles",
		"Write a copy of the script to a file, in the format of its extension: .ass, .ssa, .srt, .ttxt or .txt. "
		"The open file stays the same.",
		R"({
			"path": {"type": "string", "description": "Absolute path of the file"},
			"overwrite": {"type": "boolean", "description": "Replace the file if it exists"},
			"encoding": {"type": "string", "description": "Character set, UTF-8 by default"},
			"filters": {"type": "array", "items": {"type": "string"}, "description": "Names of the export filters to apply, none by default. An unknown name gives the list of those which exist"}
		})",
		{"path"}));

	tools.push_back(AppTool(Destructive, "save_file",
		"Write the timecodes or keyframes of the video to a file, or a part of the audio.",
		R"({
			"type": {"type": "string", "enum": ["timecodes", "keyframes", "audio_clip"], "description": "What to save"},
			"path": {"type": "string", "description": "Absolute path of the file, ending in .txt, or in .wav for audio"},
			"overwrite": {"type": "boolean", "description": "Replace the file if it exists"},
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "For audio, from the start of the first of these lines to the end of the last"},
			"from_ms": {"type": "integer", "minimum": 0, "description": "For audio, where to start instead"},
			"to_ms": {"type": "integer", "minimum": 0, "description": "For audio, where to end instead"}
		})",
		{"type", "path"}));

	tools.push_back(AppTool(Destructive, "open_dummy_video",
		"Open a video made of a single color in place of the current one, to work on a script without its video.",
		R"({
			"width": {"type": "integer", "minimum": 1, "maximum": 10000, "description": "Width, that of the script by default"},
			"height": {"type": "integer", "minimum": 1, "maximum": 10000, "description": "Height, that of the script by default"},
			"fps": {"type": "string", "description": "Frames per second, such as 25 or 24000/1001, which is the default"},
			"frames": {"type": "integer", "description": "How many frames it has, 40000 by default"},
			"duration_ms": {"type": "integer", "description": "How long it is, instead of frames"},
			"color": {"type": "string", "description": "Color, such as #2FA3FE, which is the default"},
			"pattern": {"type": "boolean", "description": "Add a checkerboard pattern"}
		})"));

	tools.push_back(AppTool(Destructive, "collect_fonts",
		"Find the font files the script uses, and which fonts or characters are missing. Can copy them to a folder or an archive, to "
		"send them along with the script.",
		R"({
			"folder": {"type": "string", "description": "Absolute path of a folder to copy them to. Files which are already there stay as they are"},
			"zip": {"type": "string", "description": "Absolute path of an archive to put them in instead, ending in .zip"},
			"overwrite": {"type": "boolean", "description": "Replace the archive if it exists"}
		})"));

	tools.push_back(AppTool(Destructive, "manage_attachments",
		"Attach fonts and pictures to the script, or delete or extract those which are. get_script_info lists them.",
		R"({
			"action": {"type": "string", "enum": ["add", "delete", "extract"], "description": "What to do"},
			"paths": {"type": "array", "items": {"type": "string"}, "description": "To add, absolute paths of the files, such as those collect_fonts finds"},
			"names": {"type": "array", "items": {"type": "string"}, "description": "To delete or extract, names of the attachments"},
			"path": {"type": "string", "description": "To extract, absolute path of the file to write"},
			"overwrite": {"type": "boolean", "description": "Replace this file if it exists"},
			)" EXPECTED_REVISION R"(
		})",
		{"action"}));

	tools.push_back(AppTool(Destructive, "manage_style_catalog",
		"Use the catalogs where the user keeps styles to share them between scripts: see them, copy styles from and to the script, and "
		"delete them. Also copies styles from another script. Changes to catalogs are saved right away, and can't be undone.",
		R"({
			"action": {"type": "string", "enum": ["list", "copy_to_script", "copy_to_catalog", "delete_styles", "delete_catalog"], "description": "What to do. Without a catalog, list gets the names of all of them. Copying to a catalog which doesn't exist makes it"},
			"catalog": {"type": "string", "description": "Name of the catalog"},
			"names": {"type": "array", "items": {"type": "string"}, "description": "Names of the styles, all of them by default when copying"},
			"from_file": {"type": "string", "description": "With copy_to_script, absolute path of a subtitle file to copy styles from, instead of a catalog"},
			"overwrite": {"type": "boolean", "description": "Replace styles which have the same name when copying"},
			)" EXPECTED_REVISION R"(
		})",
		{"action"}));

	tools.push_back(AppTool(ReadOnly, "list_commands",
		"List the commands of Aegisub's menus and toolbars, to use them with run_command. Those which open a dialog have a tool "
		"to use instead.",
		R"({
			"search": {"type": "string", "description": "Only those whose name or description contains these words, such as snap or keyframe"}
		})"));

	tools.push_back(AppTool(Destructive, "run_command",
		"Run a command of Aegisub's menus or toolbars, for what has no tool of its own: snapping times to the video or keyframes, "
		"making times continuous, toggling bold, splitting karaoke, recombining lines, zoom, aspect ratio, display modes. "
		"Most of them act on the selected lines, or the active one.",
		R"({
			"name": {"type": "string", "description": "Name from list_commands, such as time/snap/scene"},
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines to select first"},
			"active_id": {"type": "integer", "description": "ID of the line to make active first, among the selected ones"},
			"value": {"type": "string", "description": "Only for video/aspect/custom: the aspect ratio, such as 2.35 or 16:9"},
			)" EXPECTED_REVISION R"(
		})",
		{"name"}));

	tools.push_back(AppTool(ReadOnly, "get_options",
		"Get the user's preferences and their values.",
		R"({
			"search": {"type": "string", "description": "Only those whose name contains this, such as Grid, Timing or Video/Provider. There are more than 300 in all"}
		})"));

	tools.push_back(AppTool(Destructive, "set_option",
		"Change one of the user's preferences, when the user asks for it. Some only take effect once Aegisub is started again.",
		R"({
			"name": {"type": "string", "description": "Name from get_options"},
			"value": {"type": "string", "description": "New value as text: true, 12, #FF8000, or a JSON array for a list. Goes back to the default without it"}
		})",
		{"name"}));

	tools.push_back(AppTool(ReadOnly, "list_macros",
		"List the macros of the automation scripts which are loaded, such as the karaoke templater, to use them with run_macro.",
		R"({
			"search": {"type": "string", "description": "Only those whose title, description or script contains these words"}
		})"));

	tools.push_back(AppTool(Destructive, "run_macro",
		"Run a macro on some lines. If it opens a dialog, it is stopped without changing anything, and the result describes the dialog: "
		"use this again with the answer in dialogs. A macro which opens several dialogs needs the answers to all of them, in order. "
		"Undo reverts what it did to the script.",
		R"({
			"name": {"type": "string", "description": "Name or title from list_macros"},
			"ids": {"type": "array", "items": {"type": "integer"}, "minItems": 1, "description": "IDs of the lines to select first. By default, those which are selected"},
			"active_id": {"type": "integer", "description": "ID of the line to make active first, among the selected ones"},
			"dialogs": {"type": "array", "description": "Answers to the dialogs it opens, in order", "items": {"type": "object", "properties": {
				"values": {"type": "object", "description": "Values of the controls to change, by name. The others keep the value they have"},
				"button": {"type": "string", "description": "Button to press, by default the one which accepts"},
				"paths": {"type": "array", "items": {"type": "string"}, "description": "For a dialog which asks for files, their absolute paths"}
			}}},
			)" EXPECTED_REVISION R"(
		})",
		{"name"}));

	return tools;
}

const char *TypeName(Type type) {
	switch (type) {
		case Type::Array:   return "array";
		case Type::Object:  return "object";
		case Type::Integer: return "integer";
		case Type::Double:  return "number";
		case Type::String:  return "string";
		case Type::Boolean: return "boolean";
		case Type::Null:    return "null";
	}
	throw InternalError("Unknown JSON type");
}

double ToDouble(json::UnknownElement const& number) {
	if (json_util::type_of(number) == Type::Integer)
		return static_cast<double>(static_cast<json::Integer const&>(number));
	return static_cast<json::Double const&>(number);
}

int ToInt(json::UnknownElement const& number) {
	// Nothing in Aegisub goes beyond an int, so clamping can't change what a
	// valid number means
	constexpr double min = std::numeric_limits<int>::min(), max = std::numeric_limits<int>::max();
	return static_cast<int>(std::clamp(ToDouble(number), min, max));
}

bool HasType(json::UnknownElement const& value, std::string_view expected) {
	auto type = json_util::type_of(value);
	if (expected == TypeName(type)) return true;
	if (expected == "number") return type == Type::Integer;
	// JSON makes no difference between 1 and 1.0
	if (expected == "integer" && type == Type::Double) {
		double d = static_cast<json::Double const&>(value), unused;
		return std::abs(d) < 1e15 && std::modf(d, &unused) == 0;
	}
	return false;
}

std::optional<std::string> Check(json::Object const& schema, json::UnknownElement const& value, std::string const& path);

std::optional<std::string> CheckObject(json::Object const& schema, json::Object const& object, std::string const& path) {
	auto prefix = path.empty() ? path : path + ".";

	if (auto required = json_util::find(schema, "required")) {
		for (auto const& name : static_cast<json::Array const&>(*required)) {
			auto const& str = static_cast<json::String const&>(name);
			if (!object.contains(str))
				return "Missing argument: " + prefix + str;
		}
	}

	auto properties = json_util::find(schema, "properties");
	// Its members aren't known in advance
	if (!properties) return {};
	for (auto const& [name, value] : object) {
		auto property = json_util::find(*properties, name);
		if (!property)
			return "Unknown argument: " + prefix + name;
		if (auto error = Check(*property, value, prefix + name))
			return error;
	}
	return {};
}

std::optional<std::string> CheckArray(json::Object const& schema, json::Array const& array, std::string const& path) {
	auto limit = [&](const char *name) -> std::optional<size_t> {
		if (auto value = json_util::find(schema, name))
			return static_cast<size_t>(static_cast<json::Integer const&>(*value));
		return {};
	};
	if (auto min = limit("minItems"); min && array.size() < *min)
		return agi::format("%s must have at least %d elements", path, *min);
	if (auto max = limit("maxItems"); max && array.size() > *max)
		return agi::format("%s must have at most %d elements", path, *max);

	if (auto items = json_util::find(schema, "items")) {
		for (size_t i = 0; i < array.size(); ++i) {
			if (auto error = Check(*items, array[i], agi::format("%s[%d]", path, i)))
				return error;
		}
	}
	return {};
}

std::optional<std::string> Check(json::Object const& schema, json::UnknownElement const& value, std::string const& path) {
	if (auto type = json_util::find_string(schema, "type"); type && !HasType(value, *type))
		return agi::format("%s must be of type %s, not %s", path, *type, TypeName(json_util::type_of(value)));

	if (auto values = json_util::find(schema, "enum")) {
		auto line = json_util::to_line(value);
		auto const& array = static_cast<json::Array const&>(*values);
		if (std::ranges::none_of(array, [&](auto const& allowed) { return json_util::to_line(allowed) == line; }))
			return agi::format("%s must be one of %s", path, json_util::to_line(array));
	}

	switch (json_util::type_of(value)) {
		case Type::Object:
			return CheckObject(schema, value, path);
		case Type::Array:
			return CheckArray(schema, value, path);
		case Type::Integer:
		case Type::Double:
			if (auto min = json_util::find(schema, "minimum"); min && ToDouble(value) < ToDouble(*min))
				return agi::format("%s must be at least %s", path, json_util::to_line(*min));
			if (auto max = json_util::find(schema, "maximum"); max && ToDouble(value) > ToDouble(*max))
				return agi::format("%s must be at most %s", path, json_util::to_line(*max));
			return {};
		default:
			return {};
	}
}
}

std::span<const Tool> Tools() {
	static const auto tools = MakeTools();
	return tools;
}

Tool const* FindTool(std::string_view name) {
	auto tools = Tools();
	auto it = std::ranges::find(tools, name, &Tool::name);
	return it == tools.end() ? nullptr : &*it;
}

json::Object ListTools() {
	json::Array list;
	for (auto const& tool : Tools()) {
		json::Object annotations;
		annotations["readOnlyHint"] = tool.read_only;
		if (!tool.read_only) annotations["destructiveHint"] = tool.destructive;
		// Everything happens within Aegisub and the user's files
		annotations["openWorldHint"] = false;

		json::Object entry;
		entry["name"] = tool.name;
		entry["description"] = tool.description;
		entry["inputSchema"] = json_util::from_string(json_util::to_line(tool.schema));
		entry["annotations"] = std::move(annotations);
		list.push_back(std::move(entry));
	}

	json::Object result;
	result["tools"] = std::move(list);
	return result;
}

std::optional<std::string> CheckArguments(json::Object const& schema, json::Object const& arguments) {
	return CheckObject(schema, arguments, "");
}

template<>
std::optional<bool> GetArgument(json::Object const& arguments, std::string_view name) {
	auto value = json_util::find(arguments, name);
	if (!value) return {};
	return static_cast<json::Boolean const&>(*value);
}

template<>
std::optional<double> GetArgument(json::Object const& arguments, std::string_view name) {
	auto value = json_util::find(arguments, name);
	if (!value) return {};
	return ToDouble(*value);
}

template<>
std::optional<int> GetArgument(json::Object const& arguments, std::string_view name) {
	auto value = json_util::find(arguments, name);
	if (!value) return {};
	return ToInt(*value);
}

template<>
std::optional<std::string> GetArgument(json::Object const& arguments, std::string_view name) {
	auto value = json_util::find(arguments, name);
	if (!value) return {};
	return static_cast<json::String const&>(*value);
}

template<>
std::optional<std::vector<int>> GetArgument(json::Object const& arguments, std::string_view name) {
	auto value = json_util::find(arguments, name);
	if (!value) return {};
	std::vector<int> values;
	for (auto const& element : static_cast<json::Array const&>(*value))
		values.push_back(ToInt(element));
	return values;
}

template<>
std::optional<std::vector<double>> GetArgument(json::Object const& arguments, std::string_view name) {
	auto value = json_util::find(arguments, name);
	if (!value) return {};
	std::vector<double> values;
	for (auto const& element : static_cast<json::Array const&>(*value))
		values.push_back(ToDouble(element));
	return values;
}

template<>
std::optional<std::vector<std::string>> GetArgument(json::Object const& arguments, std::string_view name) {
	auto value = json_util::find(arguments, name);
	if (!value) return {};
	std::vector<std::string> values;
	for (auto const& element : static_cast<json::Array const&>(*value))
		values.push_back(static_cast<json::String const&>(element));
	return values;
}

json::Object TextResult(std::string text, bool is_error) {
	json::Object block;
	block["type"] = "text";
	block["text"] = std::move(text);
	json::Array content;
	content.push_back(std::move(block));

	json::Object result;
	result["content"] = std::move(content);
	if (is_error) result["isError"] = true;
	return result;
}

}
