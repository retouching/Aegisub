// Copyright (c) 2010, Thomas Goyne <plorkyeran@aegisub.org>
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

/// @file style_renamer.cpp
/// @brief Update the lines of a file which use a renamed style
/// @ingroup style_editor

#include "style_renamer.h"

#include "ass_dialogue.h"
#include "ass_file.h"

#include <libaegisub/of_type_adaptor.h>

StyleRenamer::StyleRenamer(AssFile& file, std::string source_name, std::string new_name)
: file(file)
, source_name(std::move(source_name))
, new_name(std::move(new_name))
{
}

void StyleRenamer::ProcessTag(std::string const& tag, AssOverrideParameter *param, void *userData) {
	StyleRenamer *self = static_cast<StyleRenamer*>(userData);
	if (tag == "\\r" && param->GetType() == VariableDataType::TEXT && param->Get<std::string>() == self->source_name) {
		self->found_any = true;
		if (self->do_replace)
			param->Set(self->new_name);
	}
}

void StyleRenamer::Walk(bool replace) {
	do_replace = replace;

	for (auto& diag : file.Events) {
		found_any = false;

		auto blocks = diag.ParseTags();
		for (auto block : blocks | agi::of_type<AssDialogueBlockOverride>())
			block->ProcessParameters(&StyleRenamer::ProcessTag, this);
		// Leave the text of the other lines alone, as this normalizes it
		if (replace && found_any)
			diag.UpdateText(blocks);

		if (diag.Style == source_name) {
			found_any = true;
			if (replace)
				diag.Style = new_name;
		}

		if (found_any && !replace) return;
	}
}

bool StyleRenamer::NeedsReplace() {
	Walk(false);
	return found_any;
}

void StyleRenamer::Replace() {
	Walk(true);
}
