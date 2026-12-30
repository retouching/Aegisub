// Copyright (c) 2012, Thomas Goyne <plorkyeran@aegisub.org>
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

/// @file font_collection.h
/// @see font_collection.cpp
/// @ingroup font_collector

#pragma once

#include "font_file_lister.h"

#include <libaegisub/fs.h>

#include <vector>

class AssFile;

/// What to do with the fonts of a script
enum class FontCollectionMode {
	CheckFontsOnly = 0,
	CopyToFolder = 1,
	CopyToScriptFolder = 2,
	CopyToZip = 3,
	SymlinkToFolder = 4
};

struct FontCollection {
	/// Files of the fonts which were found
	std::vector<agi::fs::path> paths;
	/// Are all of them in the destination?
	bool copied = false;
};

/// Find the fonts a script uses, and copy them if asked to
/// @param destination Existing folder, or archive to create
/// @param status Gets messages for the user, with their style: 0 plain, 1 good, 2 error, 3 warning
FontCollection CollectFonts(const AssFile *subs, FontCollectionMode mode, agi::fs::path const& destination, FontCollectorStatusCallback const& status);
