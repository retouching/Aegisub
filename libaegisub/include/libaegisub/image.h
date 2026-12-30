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

/// @file image.h
/// @brief Simple operations on images, which don't need a GUI toolkit
/// @ingroup libaegisub

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace agi {

struct Rgb {
	uint8_t r, g, b;
	bool operator==(Rgb const&) const = default;
};

/// A rectangle of pixels
struct PixelRect {
	int x, y, width, height;
	bool operator==(PixelRect const&) const = default;
	/// Get the part which is within an image of the given size
	PixelRect Clamp(int image_width, int image_height) const;
};

/// An RGB image, whose rows go from top to bottom without padding
class Image {
	int width = 0;
	int height = 0;
	std::vector<Rgb> pixels;

public:
	Image() = default;
	Image(int width, int height, Rgb fill = {0, 0, 0});

	/// Copy a part of a BGRA image, as made by video providers
	/// @param rect Must be within the image
	/// @param pitch Bytes per row
	/// @param flipped The rows go from bottom to top
	/// @param background Shown through transparent pixels. Without it, the alpha channel is ignored.
	static Image FromBgra(const uint8_t *data, int height, ptrdiff_t pitch, bool flipped, PixelRect rect, std::optional<Rgb> background = {});

	int Width() const { return width; }
	int Height() const { return height; }

	Rgb& At(int x, int y) { return pixels[static_cast<size_t>(y) * width + x]; }
	Rgb const& At(int x, int y) const { return pixels[static_cast<size_t>(y) * width + x]; }

	const uint8_t *Data() const { return reinterpret_cast<const uint8_t *>(pixels.data()); }

	/// Resize, averaging pixels when shrinking and interpolating when enlarging
	Image Resize(int new_width, int new_height) const;

	/// Copy another image onto this one, except for what is outside of it
	void Paste(Image const& other, int x, int y);

	/// Fill a rectangle, except for what is outside of the image
	/// @param opacity From 0 to 1
	void Fill(PixelRect rect, Rgb color, double opacity = 1.);

	/// Draw a line one pixel wide
	void Line(double x1, double y1, double x2, double y2, Rgb color);

	/// Draw a number in a box, so that it is readable on any background
	/// @param text Digits, and the characters - . : and space
	/// @param x Left side of the box
	/// @param y Top side of the box
	void Label(std::string_view text, int x, int y, int scale = 2);

	/// Size of the box drawn by Label
	static PixelRect LabelSize(std::string_view text, int scale = 2);
};

/// How the pixels of an image relate to other coordinates
struct ImageView {
	/// Coordinates of the top left corner
	double x, y;
	/// Size of a pixel
	double unit_x, unit_y;
};

/// Draw a grid with round coordinates, and label its lines
/// @param rows Also draw the horizontal lines
void DrawGrid(Image& image, ImageView const& view, bool rows = true);

/// Get a round step, of the form 1, 2 or 5 times a power of ten
double RoundStep(double min_step);

/// Find the smallest rectangle with all visible pixels of a BGRA image
/// @return Nothing if all pixels are transparent
std::optional<PixelRect> VisibleBounds(const uint8_t *data, int width, int height, ptrdiff_t pitch, bool flipped);

std::string Base64(std::span<const uint8_t> data);

}
