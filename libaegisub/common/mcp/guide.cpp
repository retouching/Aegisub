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

/// @file guide.cpp
/// @brief How to do some kinds of work well with the tools
/// @ingroup libaegisub

#include "libaegisub/mcp/tools.h"

namespace agi::mcp {

std::string_view SignGuide() {
	return R"(How to replace the text of a sign so that it looks like a part of the picture.

1. Look first
- view_contact_sheet finds the first and last frames of the shot. The lines have to start and end exactly there.
- view_frame with show set to video and a region enlarges each text. Note its size, weight, slant, color, softness, and what is around and behind it.
- Compare the first, middle and last frames. Does the camera move or zoom? Does someone pass in front?
- Pick the frame in which the sign is the largest, sharp and whole. Place everything on this one.

2. Track, if it moves
- track_region on the surface behind the text, with the simplest model which fits. Then view_track.
- A camera which glides over a still picture: smooth_track with 9 to 15 frames. Something which is held or jumps: 0 to 3.

3. Cover the original text
- pick_colors on each side of the text, a few units away from it. Don't guess colors from the image.
- The same color everywhere: one shape, about 3 units larger than the text and no more. It needs no blur.
- A pattern, a gradient or a drawing behind the text: one shape for each zone of color, whose edges go on along those of the picture, with \blur1 to \blur2. A plain rectangle there always shows.
- Leave lines, arrows, frames and faces next to the text alone. Move or shrink the translation rather than cover them.
- Lines of the same layer are drawn in the order of the script. Give each shape which overlaps another its own layer, and the text the highest.

4. Write the translation
- Same place, height, weight and color as the original, in a font which looks like it. Same alignment too: \an4 for a column on the left, \an5 in a box.
- \blur0.4 to \blur0.8 matches the softness of most videos. Pure black and white rarely match: pick the colors.
- set_perspective for what is seen from the side. get_rendered_bounds tells whether the text stays inside its frame.
- A long translation goes on two lines, or gets smaller, before it gets too close to the edges.

5. What passes in front
- place_track with hold: in animation, a drawing stays for 2 or 3 frames, then jumps. Find in which frames it changes, and draw one outline for each.
- Enlarge the edge with a small region, and put the points in the middle of the black line around the character. A point every 5 to 15 units, more where it bends.
- An arm or a bag which only moves keeps its shape: use the same points, moved.

6. Attach
- apply_track with all the lines of the sign in one call, placed_frame, and behind for the outlines.

7. Check before you say that it is done
- view_frame with a region of 200 to 400 units around each text, in the first frame, the last one and several between them. Look at the same region with show set to video.
- Look for bits of the original text, a cover whose edge shows, a line or an arrow which is cut, text over what should be in front, text which slides over the surface.
- Correct what you see, and look again. A small image of the whole frame hides all of this.

8. Keep it light
- measure_rendering on the shot. Under a third of frame_lasts_ms is comfortable.
- libass is fast. xy-VSFilter, which many people use on Windows, draws each word again in each frame where its size or angle changes. A text costs it far more than a shape, and a text with \bord twice as much as without.
- So put a text in the script once: no second copy for a glow or a shadow. For a glow around many texts which zoom, draw one soft shape behind each instead of \bord.
- 10 texts or more which zoom together: apply_track with light.
- Don't put \blur on a cover of the same color as what surrounds it, nor make shapes larger than needed. Vector clips are slow too: only use one where something really passes in front.
)";
}

}
