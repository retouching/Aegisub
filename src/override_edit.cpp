// Copyright (c) 2013, Thomas Goyne <plorkyeran@aegisub.org>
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

/// @file override_edit.cpp
/// @brief Read and change the override tags which apply to a whole line
/// @ingroup visual_ts

#include "override_edit.h"

#include "ass_dialogue.h"
#include "ass_file.h"
#include "ass_style.h"

#include <libaegisub/format.h>
#include <libaegisub/of_type_adaptor.h>
#include <libaegisub/string.h>

#include <algorithm>

namespace override_edit {
namespace {
typedef const std::vector<AssOverrideParameter> * param_vec;

// Find a tag's parameters in a line or return nullptr if it's not found
param_vec find_tag(std::vector<std::unique_ptr<AssDialogueBlock>>& blocks, std::string const& tag_name) {
	for (auto ovr : blocks | agi::of_type<AssDialogueBlockOverride>()) {
		for (auto const& tag : ovr->Tags) {
			if (tag.Name == tag_name)
				return &tag.Params;
		}
	}

	return nullptr;
}

// Get a Vector2D from the given tag parameters, or Vector2D::Bad() if they are not valid
Vector2D vec_or_bad(param_vec tag, size_t x_idx, size_t y_idx) {
	if (!tag ||
		tag->size() <= x_idx || tag->size() <= y_idx ||
		(*tag)[x_idx].omitted || (*tag)[y_idx].omitted)
	{
		return Vector2D();
	}
	return Vector2D((*tag)[x_idx].Get<float>(), (*tag)[y_idx].Get<float>());
}

Vector2D GetResolution(AssFile const& file) {
	int w, h;
	file.GetResolution(w, h);
	return Vector2D(w, h);
}

/// Get the other name of a tag, or a tag which can't be there at the same time
std::string_view Rival(std::string_view tag) {
	constexpr std::pair<std::string_view, std::string_view> rivals[] = {
		{"\\1c", "\\c"},
		{"\\frz", "\\fr"},
		{"\\an", "\\a"},
		{"\\pos", "\\move"},
		{"\\clip", "\\iclip"},
		{"\\fad", "\\fade"},
	};
	for (auto [a, b] : rivals) {
		if (tag == a) return b;
		if (tag == b) return a;
	}
	return {};
}
}

int GetAlignment(AssFile& file, AssDialogue const& line) {
	int align = 2;
	if (AssStyle *style = file.GetStyle(line.Style))
		align = style->alignment;

	auto blocks = line.ParseTags();
	param_vec align_tag;
	int ovr_align = 0;
	if ((align_tag = find_tag(blocks, "\\an")))
		ovr_align = (*align_tag)[0].Get<int>(ovr_align);
	else if ((align_tag = find_tag(blocks, "\\a")))
		ovr_align = AssStyle::SsaToAss((*align_tag)[0].Get<int>(2));

	if (ovr_align > 0 && ovr_align <= 9)
		align = ovr_align;
	return align;
}

Vector2D GetPosition(AssFile& file, AssDialogue const& line) {
	auto blocks = line.ParseTags();

	if (Vector2D ret = vec_or_bad(find_tag(blocks, "\\pos"), 0, 1)) return ret;
	if (Vector2D ret = vec_or_bad(find_tag(blocks, "\\move"), 0, 1)) return ret;

	// Get default position
	auto margin = line.Margin;
	if (AssStyle *style = file.GetStyle(line.Style)) {
		for (int i = 0; i < 3; i++) {
			if (margin[i] == 0)
				margin[i] = style->Margin[i];
		}
	}

	int align = GetAlignment(file, line);

	// Alignment type
	int hor = (align - 1) % 3;
	int vert = (align - 1) / 3;

	// Calculate positions
	auto script_res = GetResolution(file);
	int x, y;
	if (hor == 0)
		x = margin[0];
	else if (hor == 1)
		x = (script_res.X() + margin[0] - margin[1]) / 2;
	else
		x = script_res.X() - margin[1];

	if (vert == 0)
		y = script_res.Y() - margin[2];
	else if (vert == 1)
		y = script_res.Y() / 2;
	else
		y = margin[2];

	return Vector2D(x, y);
}

Vector2D GetOrigin(AssDialogue const& line) {
	auto blocks = line.ParseTags();
	return vec_or_bad(find_tag(blocks, "\\org"), 0, 1);
}

bool GetMove(AssDialogue const& line, Vector2D &p1, Vector2D &p2, int &t1, int &t2) {
	auto blocks = line.ParseTags();

	param_vec tag = find_tag(blocks, "\\move");
	if (!tag)
		return false;

	p1 = vec_or_bad(tag, 0, 1);
	p2 = vec_or_bad(tag, 2, 3);
	// VSFilter actually defaults to -1, but it uses <= 0 to check for default and 0 seems less bug-prone
	t1 = (*tag)[4].Get<int>(0);
	t2 = (*tag)[5].Get<int>(0);

	return p1 && p2;
}

void GetRotation(AssFile& file, AssDialogue const& line, float &rx, float &ry, float &rz) {
	rx = ry = rz = 0.f;

	if (AssStyle *style = file.GetStyle(line.Style))
		rz = style->angle;

	auto blocks = line.ParseTags();

	if (param_vec tag = find_tag(blocks, "\\frx"))
		rx = tag->front().Get(rx);
	if (param_vec tag = find_tag(blocks, "\\fry"))
		ry = tag->front().Get(ry);
	if (param_vec tag = find_tag(blocks, "\\frz"))
		rz = tag->front().Get(rz);
	else if ((tag = find_tag(blocks, "\\fr")))
		rz = tag->front().Get(rz);
}

void GetShear(AssDialogue const& line, float& fax, float& fay) {
	fax = fay = 0.f;

	auto blocks = line.ParseTags();

	if (param_vec tag = find_tag(blocks, "\\fax"))
		fax = tag->front().Get(fax);
	if (param_vec tag = find_tag(blocks, "\\fay"))
		fay = tag->front().Get(fay);
}

void GetScale(AssFile& file, AssDialogue const& line, Vector2D &scale) {
	float x = 100.f, y = 100.f;

	if (AssStyle *style = file.GetStyle(line.Style)) {
		x = style->scalex;
		y = style->scaley;
	}

	auto blocks = line.ParseTags();

	if (param_vec tag = find_tag(blocks, "\\fscx"))
		x = tag->front().Get(x);
	if (param_vec tag = find_tag(blocks, "\\fscy"))
		y = tag->front().Get(y);

	scale = Vector2D(x, y);
}

void GetClip(AssFile& file, AssDialogue const& line, Vector2D &p1, Vector2D &p2, bool &inverse) {
	inverse = false;

	auto blocks = line.ParseTags();
	param_vec tag = find_tag(blocks, "\\iclip");
	if (tag)
		inverse = true;
	else
		tag = find_tag(blocks, "\\clip");

	if (tag && tag->size() == 4) {
		p1 = vec_or_bad(tag, 0, 1);
		p2 = vec_or_bad(tag, 2, 3);
	}
	else {
		p1 = Vector2D(0, 0);
		p2 = GetResolution(file) - 1;
	}
}

std::string GetVectorClip(AssDialogue const& line, int &scale, bool &inverse) {
	auto blocks = line.ParseTags();

	scale = 1;
	inverse = false;

	param_vec tag = find_tag(blocks, "\\iclip");
	if (tag)
		inverse = true;
	else
		tag = find_tag(blocks, "\\clip");

	if (tag && tag->size() == 4) {
		return agi::format("m %.2f %.2f l %.2f %.2f %.2f %.2f %.2f %.2f"
			, (*tag)[0].Get<double>(), (*tag)[1].Get<double>()
			, (*tag)[2].Get<double>(), (*tag)[1].Get<double>()
			, (*tag)[2].Get<double>(), (*tag)[3].Get<double>()
			, (*tag)[0].Get<double>(), (*tag)[3].Get<double>());
	}
	if (tag) {
		scale = std::max((*tag)[0].Get(scale), 1);
		return (*tag)[1].Get<std::string>("");
	}

	return "";
}

void Set(AssDialogue& line, std::vector<std::pair<std::string, std::string>> const& tags) {
	// Get block at start
	auto blocks = line.ParseTags();
	AssDialogueBlock *block = blocks.front().get();

	if (block->GetType() == AssBlockType::OVERRIDE) {
		auto ovr = static_cast<AssDialogueBlockOverride*>(block);
		// Remove old of same
		std::erase_if(ovr->Tags, [&](AssOverrideTag const& old) {
			return std::ranges::any_of(tags, [&](auto const& tag) { return old.Name == tag.first || old.Name == Rival(tag.first); });
		});
		for (auto const& [tag, value] : tags)
			ovr->AddTag(tag + value);

		line.UpdateText(blocks);
	}
	else {
		std::string text = "{";
		for (auto const& [tag, value] : tags)
			agi::AppendStr(text, tag, value);
		line.Text = agi::Str(text, "}", line.Text.get());
	}
}

void Set(AssDialogue& line, std::string const& tag, std::string const& value) {
	Set(line, {{tag, value}});
}

}
