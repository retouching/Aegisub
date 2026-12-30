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

/// @file describe.cpp
/// @see describe.h
/// @ingroup mcp

#include "describe.h"

#include "modal_guard.h"

#include "../ass_dialogue.h"
#include "../ass_file.h"
#include "../ass_style.h"
#include "../async_video_provider.h"
#include "../audio_controller.h"
#include "../compat.h"
#include "../include/aegisub/context.h"
#include "../project.h"
#include "../selection_controller.h"
#include "../subs_controller.h"
#include "../video_controller.h"

#include <libaegisub/audio/provider.h>

#include <algorithm>

namespace mcp {
namespace {
json::Object Size(int width, int height) {
	json::Object size;
	size["width"] = width;
	size["height"] = height;
	return size;
}

json::Object ScriptStatus(agi::Context *c) {
	json::Object script;
	auto path = c->subsController->Filename();
	// Otherwise it is just the name shown for new files
	if (path.is_absolute()) script["path"] = path.string();
	script["unsaved_changes"] = c->subsController->IsModified();
	script["revision"] = c->subsController->GetRevision();
	script["lines"] = static_cast<int64_t>(std::ranges::distance(c->ass->Events));
	script["styles"] = static_cast<int64_t>(std::ranges::distance(c->ass->Styles));
	script["selected_lines"] = static_cast<int64_t>(c->selectionController->GetSelectedSet().size());
	if (auto line = c->selectionController->GetActiveLine()) script["active_line"] = line->Id;

	int w = 0, h = 0;
	c->ass->GetResolution(w, h);
	script["resolution"] = Size(w, h);

	if (!c->subsController->IsUndoStackEmpty()) script["undo"] = from_wx(c->subsController->GetUndoDescription());
	if (!c->subsController->IsRedoStackEmpty()) script["redo"] = from_wx(c->subsController->GetRedoDescription());
	return script;
}

json::Object VideoStatus(agi::Context *c, AsyncVideoProvider const& provider) {
	auto const& timecodes = c->project->Timecodes();
	int frame = c->videoController->GetFrameN();

	json::Object video;
	video["path"] = c->project->VideoName().string();
	video["resolution"] = Size(provider.GetWidth(), provider.GetHeight());
	auto [display_w, display_h] = provider.GetDisplayResolution();
	if (display_w != provider.GetWidth() || display_h != provider.GetHeight())
		video["displayed_as"] = Size(display_w, display_h);
	video["frames"] = provider.GetFrameCount();
	video["fps"] = timecodes.FPS();
	video["variable_frame_rate"] = timecodes.IsVFR();
	video["duration_ms"] = timecodes.TimeAtFrame(provider.GetFrameCount());
	video["current_frame"] = frame;
	video["current_ms"] = timecodes.TimeAtFrame(frame);
	video["playing"] = c->videoController->IsPlaying();
	video["keyframes"] = static_cast<int64_t>(c->project->Keyframes().size());
	return video;
}
}

json::Object DescribeStatus(agi::Context *c) {
	json::Object status;
	if (auto dialog = ModalGuard::Get()->OpenDialog())
		status["open_dialog"] = *dialog;
	status["script"] = ScriptStatus(c);

	if (auto provider = c->project->VideoProvider())
		status["video"] = VideoStatus(c, *provider);
	else {
		status["video"] = json::Null();
		if (c->project->Timecodes().IsLoaded())
			status["timecodes_fps"] = c->project->Timecodes().FPS();
	}

	if (auto provider = c->project->AudioProvider()) {
		json::Object audio;
		audio["path"] = c->project->AudioName().string();
		audio["duration_ms"] = provider->GetNumSampleFrames() * 1000 / provider->GetSampleRate();
		audio["sample_rate"] = provider->GetSampleRate();
		audio["channels"] = provider->GetChannels();
		audio["playing"] = c->audioController->IsPlaying();
		audio["can_play"] = c->audioController->CanPlay();
		status["audio"] = std::move(audio);
	}
	else
		status["audio"] = json::Null();

	return status;
}

json::Object DescribeLine(AssDialogue const& line, agi::vfr::Framerate const *timecodes) {
	json::Object ret;
	ret["id"] = line.Id;
	ret["number"] = line.Row + 1;
	ret["start_ms"] = static_cast<int>(line.Start);
	ret["end_ms"] = static_cast<int>(line.End);
	ret["style"] = line.Style.get();
	ret["text"] = line.Text.get();
	if (line.Comment) ret["comment"] = true;
	if (line.Layer) ret["layer"] = line.Layer;
	if (!line.Actor.get().empty()) ret["actor"] = line.Actor.get();
	if (!line.Effect.get().empty()) ret["effect"] = line.Effect.get();
	if (line.Margin[0]) ret["margin_left"] = line.Margin[0];
	if (line.Margin[1]) ret["margin_right"] = line.Margin[1];
	if (line.Margin[2]) ret["margin_vertical"] = line.Margin[2];
	if (timecodes) {
		ret["first_frame"] = timecodes->FrameAtTime(line.Start, agi::vfr::START);
		ret["last_frame"] = timecodes->FrameAtTime(line.End, agi::vfr::END);
	}
	return ret;
}

json::Object DescribeStyle(AssStyle const& style) {
	json::Object ret;
	ret["name"] = style.name;
	ret["font"] = style.font;
	ret["size"] = style.fontsize;
	ret["primary_color"] = style.primary.GetAssStyleFormatted();
	ret["secondary_color"] = style.secondary.GetAssStyleFormatted();
	ret["outline_color"] = style.outline.GetAssStyleFormatted();
	ret["shadow_color"] = style.shadow.GetAssStyleFormatted();
	ret["bold"] = style.bold;
	ret["italic"] = style.italic;
	ret["underline"] = style.underline;
	ret["strikeout"] = style.strikeout;
	ret["scale_x"] = style.scalex;
	ret["scale_y"] = style.scaley;
	ret["spacing"] = style.spacing;
	ret["angle"] = style.angle;
	ret["border_style"] = style.borderstyle;
	ret["outline"] = style.outline_w;
	ret["shadow"] = style.shadow_w;
	ret["alignment"] = style.alignment;
	ret["margin_left"] = style.Margin[0];
	ret["margin_right"] = style.Margin[1];
	ret["margin_vertical"] = style.Margin[2];
	ret["encoding"] = style.encoding;
	return ret;
}

}
