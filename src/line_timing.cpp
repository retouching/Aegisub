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

/// @file line_timing.cpp
/// @brief Changes to the times of many lines at once
/// @ingroup utility

#include "line_timing.h"

#include "ass_dialogue.h"

#include <algorithm>

void TimeShift::Apply(AssDialogue& line, agi::vfr::Framerate const& fps) const {
	auto shift = [&](agi::Time& time, agi::vfr::Time type) {
		time = by_frames ? fps.TimeAtFrame(amount + fps.FrameAtTime(time, type), type) : time + amount;
	};
	if (start) shift(line.Start, agi::vfr::START);
	if (end) shift(line.End, agi::vfr::END);
}

namespace {
int get_closest_kf(std::vector<int> const& kf, int frame) {
	const auto pos = std::ranges::upper_bound(kf, frame);
	// Return last keyframe if this is after the last one
	if (pos == end(kf)) return kf.back();
	// *pos is greater than frame, and *(pos - 1) is less than or equal to frame
	return (pos == begin(kf) || *pos - frame < frame - *(pos - 1)) ? *pos : *(pos - 1);
}

template<class Iter, class Field>
int safe_time(Iter begin, Iter end, AssDialogue *comp, int initial, Field field, int const& (*cmp)(int const&, int const&)) {
	// Compare to every previous line (yay for O(n^2)!) to see if it's OK to add lead-in
	for (; begin != end; ++begin) {
		// If the line doesn't already collide with this line, extend it only
		// to the edge of the line
		if (!comp->CollidesWith(*begin))
			initial = cmp(initial, (*begin)->*field);
	}
	return initial;
}
}

void TimingPostprocessor::Apply(std::vector<AssDialogue *> sorted, agi::vfr::Framerate const& fps) const {
	std::ranges::stable_sort(sorted, [](const AssDialogue *a, const AssDialogue *b) {
		return a->Start < b->Start;
	});

	// Add lead-in/out
	if (lead_in) {
		for (size_t i = 0; i < sorted.size(); ++i)
			sorted[i]->Start = safe_time(sorted.rend() - i, sorted.rend(),
				sorted[i], sorted[i]->Start - lead_in,
				&AssDialogue::End, &std::max<int>);
	}

	if (lead_out) {
		for (size_t i = 0; i < sorted.size(); ++i)
			sorted[i]->End = safe_time(sorted.begin() + i + 1, sorted.end(),
				sorted[i], sorted[i]->End + lead_out,
				&AssDialogue::Start, &std::min<int>);
	}

	// Make adjacent
	for (size_t i = 1; i < sorted.size(); ++i) {
		AssDialogue *prev = sorted[i - 1];
		AssDialogue *cur = sorted[i];

		int dist = cur->Start - prev->End;
		if ((dist < 0 && -dist <= max_overlap) || (dist > 0 && dist <= max_gap)) {
			int setPos = prev->End + int(dist * bias);
			cur->Start = setPos;
			prev->End = setPos;
		}
	}

	// Keyframe snapping
	if (keyframes.empty()) return;
	for (AssDialogue *cur : sorted) {
		// Get start/end frames
		int startF = fps.FrameAtTime(cur->Start, agi::vfr::START);
		int endF = fps.FrameAtTime(cur->End, agi::vfr::END);

		// Get closest for start
		int closest = get_closest_kf(keyframes, startF);
		int time = fps.TimeAtFrame(closest, agi::vfr::START);
		if ((closest > startF && time - cur->Start <= start_before_keyframe) || (closest < startF && cur->Start - time <= start_after_keyframe))
			cur->Start = time;

		// Get closest for end
		closest = get_closest_kf(keyframes, endF) - 1;
		time = fps.TimeAtFrame(closest, agi::vfr::END);
		if ((closest > endF && time - cur->End <= end_before_keyframe) || (closest < endF && cur->End - time <= end_after_keyframe))
			cur->End = time;
	}
}
