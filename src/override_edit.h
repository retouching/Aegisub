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

/// @file override_edit.h
/// @see override_edit.cpp
/// @ingroup visual_ts

#pragma once

#include "vector2d.h"

#include <string>
#include <utility>
#include <vector>

class AssDialogue;
class AssFile;

/// Functions to read and change what the override tags of a line do to it as a
/// whole. File is always the one the line is in, for its styles.
namespace override_edit {

/// Get the alignment of a line, from 1 to 9
int GetAlignment(AssFile& file, AssDialogue const& line);
/// Get the line's position if it's set, or its default based on style if not
Vector2D GetPosition(AssFile& file, AssDialogue const& line);
/// Get the line's origin if it's set, or Vector2D::Bad() if not
Vector2D GetOrigin(AssDialogue const& line);
bool GetMove(AssDialogue const& line, Vector2D &p1, Vector2D &p2, int &t1, int &t2);
void GetRotation(AssFile& file, AssDialogue const& line, float &rx, float &ry, float &rz);
void GetShear(AssDialogue const& line, float& fax, float& fay);
void GetScale(AssFile& file, AssDialogue const& line, Vector2D &scale);
void GetClip(AssFile& file, AssDialogue const& line, Vector2D &p1, Vector2D &p2, bool &inverse);
std::string GetVectorClip(AssDialogue const& line, int &scale, bool &inverse);

/// Set tags at the start of a line, in place of those with the same effect
/// @param tags Name and value of each tag. When a name is there several times, all of them are added.
void Set(AssDialogue& line, std::vector<std::pair<std::string, std::string>> const& tags);
void Set(AssDialogue& line, std::string const& tag, std::string const& value);

}
