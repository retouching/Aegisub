// Copyright (c) 2006, Rodrigo Braz Monteiro
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//   * Redistributions of source code must retain the above copyright notice,
//     this list of conditions and the following disclaimer.
//   * Redistributions in binary form must reproduce the above copyright notice,
//     this list of conditions and the following disclaimer in the documentation
//     and/or other materials provided with the distribution.
//   * Neither the name of the Aegisub Group nor the names of its contributors
//     may be used to endorse or promote products derived from this software
//     without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
// Aegisub Project http://www.aegisub.org/

/// @file line_timing.h
/// @brief Changes to the times of many lines at once
/// @ingroup utility

#pragma once

#include <libaegisub/vfr.h>

#include <vector>

class AssDialogue;

/// Moves lines in time
struct TimeShift {
	/// How much later, in milliseconds or in frames
	int amount = 0;
	bool by_frames = false;

	/// Which times to change
	bool start = true;
	bool end = true;

	/// @param fps Only used when shifting by frames
	void Apply(AssDialogue& line, agi::vfr::Framerate const& fps) const;
};

/// Corrects common issues with the times of lines. Everything is in
/// milliseconds, and 0 disables it.
struct TimingPostprocessor {
	/// How much earlier to start each line and how much later to end it, as
	/// long as it doesn't run into another line
	int lead_in = 0;
	int lead_out = 0;

	/// Longest gap and longest overlap of lines which are to follow each other
	/// without interruption
	int max_gap = 0;
	int max_overlap = 0;
	/// Where such lines meet: 0 is the end of the first, 1 the start of the second
	double bias = 0;

	/// Frames to snap to, in order. Can be empty.
	std::vector<int> keyframes;
	/// How far before or after a keyframe a line can start to be snapped to it
	int start_before_keyframe = 0;
	int start_after_keyframe = 0;
	/// How far before or after a keyframe a line can end to be snapped to it
	int end_before_keyframe = 0;
	int end_after_keyframe = 0;

	/// @param lines Lines, none of which can end before it starts
	/// @param fps Only used when snapping to keyframes
	void Apply(std::vector<AssDialogue *> lines, agi::vfr::Framerate const& fps) const;
};
