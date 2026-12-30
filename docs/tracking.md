# Guide to tracking

Aegisub can follow a part of the picture through a shot, then make lines follow it: a translated sign, a shape which covers the original text, a clip. An [assistant](assistants.md) starts it, and you can correct it with the mouse.

<p align="center"><img src="images/sign.webp" width="830" alt="The same sign at the beginning and at the end of a shot, larger at the end. Above, it says 喫茶月光. Below, the subtitles replace it with Moonlight Café, in the same perspective."></p>

## Asking for it

Tell the assistant what to follow, when, and what to do with it:

- "The sign at 3:12 moves until the end of the shot. Put its translation over it, and have it follow."
- "Line 48 should stick to the phone from 5:20 to 5:24."
- "Follow the flag with points, and make the drawing bend with it."

Then ask it to check the first frame, the last one and a few between them.

## What works

| In the video | How it goes |
|---|---|
| A sign, a screen, a book, a poster | Well, even when it gets larger, turns or is seen from the side |
| A camera which moves over a still picture | Well |
| Hair, cloth, a face | With points, each of which has to be on a detail |
| Something which passes behind an object for a moment | Its place is guessed until it comes back |
| A plain surface, without details or corners | Badly, there is nothing to hold on to |
| Something which leaves the picture or turns its back | It stops there |

The surface behind the text is what should be followed, more than the text alone: a whole sign has more details than its letters. The part to follow should be flat, and leave out what moves differently.

## The outline over the video

Once something is followed, the button **Tracking** next to the video shows its outline, and the path of its center.

| Color | Meaning |
|---|---|
| Green | Reliable |
| Yellow | Less so, or mostly hidden. Look at it |
| Red | Hidden, so its place is guessed |
| Gray | Lost, or not there yet |

The name is in the corner of the video, with the confidence for this frame.

## When it loses its way

1. Go to the first frame where the outline is wrong.
2. Drag it where it belongs, by its center or by its corners. It turns white while you move it.
3. Release it. Aegisub follows it again from there, in both directions, up to the next frame which you corrected.

The assistant can do the same when you tell it in which frame it goes wrong. If the outline trembles, ask the assistant to smooth it.

If lines follow it already, ask for them to be made again: they don't change by themselves.

## Placing it by hand

Some shots can't be followed: the surface is plain, the picture is blurred, or a post hides most of the sign. The assistant can then look at a few frames and tell where the sign is in each of them. Aegisub goes straight from one position to the next.

- "It loses the poster behind the post. Place it by hand, every 10 frames."

The outline is green all along, since nothing is measured. Drag it in the frames where it is off. This adds a position, and the others stay.

## Behind what passes in front

The assistant can draw around what passes in front of the sign, such as a head or a post, and hide the translation there. This also works when the sign itself doesn't move.

- "The boy walks past the poster. Have the text go behind him."
- "His hand moves in jumps. Hold each outline until the next drawing."

It draws the outline every few frames, and more often where the shape changes. Animated characters often keep the same drawing for two or three frames. The assistant can hold an outline as long, so that the edge stays on the drawing instead of sliding from one to the next. Ask it to look at the edges, and to draw again the frames where the text covers something or is cut too early. A line can only have one clip, so this takes the place of the one it had.

## What it does to your lines

Each line becomes several ones. The original line stays above them as a comment, so that you can change it and start again. Where the movement is steady, each of them lasts for several frames, with `\move` for the position and `\t` for the size and the rotation. Where it isn't, there is one for each frame.

A long and uneven shot makes many lines: 10 seconds at 24 frames per second are 240 of them, for the text, and as many for the shape which covers the original. There are none for the frames in which the text would be outside of the picture.

## When playback stutters

Aegisub and most players for Windows can draw subtitles with xy-VSFilter, which is several times slower than libass when many texts change their size at once. If a shot stutters, tell the assistant:

- "The chart at 18:58 stutters with xy-VSFilter. Measure it, and make it lighter."

It can measure how long each frame takes with the renderer you use, find the lines which take the most, and make them again in a way which is quicker to draw. The file has more lines then, but looks the same.

A text of several rows seen from the side looks better with one line for each row.
