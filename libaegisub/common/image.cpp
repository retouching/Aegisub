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

#include "libaegisub/image.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace agi {
namespace {
/// Rows of a 5x7 font, with the leftmost pixel in the highest of 5 bits
struct Glyph {
	char c;
	std::array<uint8_t, 7> rows;
};
constexpr int glyph_width = 5, glyph_height = 7;
constexpr Glyph glyphs[] = {
	{'0', {0b01110, 0b10001, 0b10011, 0b10101, 0b11001, 0b10001, 0b01110}},
	{'1', {0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110}},
	{'2', {0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b01000, 0b11111}},
	{'3', {0b11111, 0b00010, 0b00100, 0b00010, 0b00001, 0b10001, 0b01110}},
	{'4', {0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010}},
	{'5', {0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110}},
	{'6', {0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110}},
	{'7', {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000}},
	{'8', {0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110}},
	{'9', {0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100}},
	{'-', {0b00000, 0b00000, 0b00000, 0b11111, 0b00000, 0b00000, 0b00000}},
	{'.', {0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b01100, 0b01100}},
	{':', {0b00000, 0b01100, 0b01100, 0b00000, 0b01100, 0b01100, 0b00000}},
};

uint8_t Blend(uint8_t from, uint8_t to, double opacity) {
	return static_cast<uint8_t>(std::lround(from + (to - from) * opacity));
}

/// How much each pixel of a row or column contributes to one of the result
struct Weights {
	int first;
	std::vector<float> weights;
};

std::vector<Weights> ComputeWeights(int from, int to) {
	std::vector<Weights> ret(to);
	double ratio = static_cast<double>(from) / to;
	for (int i = 0; i < to; ++i) {
		auto& w = ret[i];
		if (ratio > 1) {
			// The part of the source covered by the pixel
			double start = i * ratio, end = std::min<double>((i + 1) * ratio, from);
			w.first = static_cast<int>(start);
			for (int j = w.first; j < end; ++j)
				w.weights.push_back(static_cast<float>((std::min<double>(j + 1, end) - std::max<double>(j, start)) / (end - start)));
		}
		else {
			// The pixels whose centers are around that of the pixel
			double center = std::clamp((i + .5) * ratio - .5, 0., from - 1.);
			w.first = std::min(static_cast<int>(center), std::max(0, from - 2));
			double second = center - w.first;
			w.weights.push_back(static_cast<float>(1 - second));
			if (from > 1) w.weights.push_back(static_cast<float>(second));
		}
	}
	return ret;
}
}

PixelRect PixelRect::Clamp(int image_width, int image_height) const {
	int left = std::clamp(x, 0, image_width), top = std::clamp(y, 0, image_height);
	int right = std::clamp(x + width, left, image_width), bottom = std::clamp(y + height, top, image_height);
	return {left, top, right - left, bottom - top};
}

Image::Image(int width, int height, Rgb fill)
: width(width)
, height(height)
, pixels(static_cast<size_t>(width) * height, fill)
{
}

Image Image::FromBgra(const uint8_t *data, int height, ptrdiff_t pitch, bool flipped, PixelRect rect, std::optional<Rgb> background) {
	Image ret(rect.width, rect.height);
	for (int y = 0; y < rect.height; ++y) {
		int row = flipped ? height - 1 - (rect.y + y) : rect.y + y;
		auto src = data + row * pitch + rect.x * 4;
		for (int x = 0; x < rect.width; ++x, src += 4) {
			Rgb color{src[2], src[1], src[0]};
			if (background) {
				double alpha = src[3] / 255.;
				color = {Blend(background->r, color.r, alpha), Blend(background->g, color.g, alpha), Blend(background->b, color.b, alpha)};
			}
			ret.At(x, y) = color;
		}
	}
	return ret;
}

Image Image::Resize(int new_width, int new_height) const {
	if (new_width == width && new_height == height) return *this;

	auto columns = ComputeWeights(width, new_width);
	auto rows = ComputeWeights(height, new_height);

	// First the rows, as whole rows are faster to add up
	Image ret(new_width, new_height);
	std::vector<float> row(static_cast<size_t>(width) * 3);
	for (int y = 0; y < new_height; ++y) {
		std::ranges::fill(row, 0.f);
		for (size_t i = 0; i < rows[y].weights.size(); ++i) {
			auto src = reinterpret_cast<const uint8_t *>(&At(0, rows[y].first + static_cast<int>(i)));
			float weight = rows[y].weights[i];
			for (size_t x = 0; x < row.size(); ++x)
				row[x] += src[x] * weight;
		}
		for (int x = 0; x < new_width; ++x) {
			float r = .5f, g = .5f, b = .5f;
			auto src = &row[static_cast<size_t>(columns[x].first) * 3];
			for (float weight : columns[x].weights) {
				r += src[0] * weight;
				g += src[1] * weight;
				b += src[2] * weight;
				src += 3;
			}
			auto convert = [](float value) { return static_cast<uint8_t>(std::min(value, 255.f)); };
			ret.At(x, y) = {convert(r), convert(g), convert(b)};
		}
	}
	return ret;
}

void Image::Paste(Image const& other, int x, int y) {
	auto rect = PixelRect{x, y, other.width, other.height}.Clamp(width, height);
	for (int row = rect.y; row < rect.y + rect.height; ++row) {
		if (rect.width)
			std::copy_n(&other.At(rect.x - x, row - y), rect.width, &At(rect.x, row));
	}
}

void Image::Fill(PixelRect rect, Rgb color, double opacity) {
	rect = rect.Clamp(width, height);
	for (int y = rect.y; y < rect.y + rect.height; ++y) {
		for (int x = rect.x; x < rect.x + rect.width; ++x) {
			auto& pixel = At(x, y);
			pixel = {Blend(pixel.r, color.r, opacity), Blend(pixel.g, color.g, opacity), Blend(pixel.b, color.b, opacity)};
		}
	}
}

void Image::Line(double x1, double y1, double x2, double y2, Rgb color) {
	// Far away points would take forever, and may not even fit in an int
	auto clip = [](double& a1, double& b1, double& a2, double& b2, double max) {
		if (a1 > a2) { std::swap(a1, a2); std::swap(b1, b2); }
		if (!(a2 >= 0 && a1 <= max)) return false;
		if (a1 < 0) { b1 += (b2 - b1) * (0 - a1) / (a2 - a1); a1 = 0; }
		if (a2 > max) { b2 = b1 + (b2 - b1) * (max - a1) / (a2 - a1); a2 = max; }
		return true;
	};
	if (!clip(x1, y1, x2, y2, width - 1) || !clip(y1, x1, y2, x2, height - 1)) return;

	int steps = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(x2 - x1), std::abs(y2 - y1)))));
	for (int i = 0; i <= steps; ++i) {
		int x = static_cast<int>(std::lround(x1 + (x2 - x1) * i / steps));
		int y = static_cast<int>(std::lround(y1 + (y2 - y1) * i / steps));
		if (x >= 0 && y >= 0 && x < width && y < height) At(x, y) = color;
	}
}

PixelRect Image::LabelSize(std::string_view text, int scale) {
	return {0, 0, (static_cast<int>(text.size()) * (glyph_width + 1) + 1) * scale, (glyph_height + 2) * scale};
}

void Image::Label(std::string_view text, int x, int y, int scale) {
	auto size = LabelSize(text, scale);
	Fill({x, y, size.width, size.height}, {0, 0, 0}, .7);

	x += scale;
	y += scale;
	for (char c : text) {
		auto glyph = std::ranges::find(glyphs, c, &Glyph::c);
		if (glyph != std::end(glyphs)) {
			for (int row = 0; row < glyph_height; ++row) {
				for (int column = 0; column < glyph_width; ++column) {
					if (glyph->rows[row] >> (glyph_width - 1 - column) & 1)
						Fill({x + column * scale, y + row * scale, scale, scale}, {255, 255, 255});
				}
			}
		}
		x += (glyph_width + 1) * scale;
	}
}

double RoundStep(double min_step) {
	double power = std::pow(10., std::floor(std::log10(min_step)));
	for (double factor : {1., 2., 5.}) {
		// Leave some room for rounding errors
		if (power * factor >= min_step * .999999) return power * factor;
	}
	return power * 10;
}

void DrawGrid(Image& image, ImageView const& view, bool rows) {
	constexpr int min_spacing = 80;

	auto number = [](double value) {
		// Steps below one only happen with a strong zoom
		auto text = std::to_string(std::lround(value * 10) / 10.);
		text.erase(text.find('.') + 2);
		if (text.ends_with(".0")) text.resize(text.size() - 2);
		return text == "-0" ? std::string("0") : text;
	};
	auto each = [&](double origin, double unit, int size, auto&& function) {
		double step = std::max(RoundStep(min_spacing * unit), .1);
		for (double i = std::ceil(origin / step); ; ++i) {
			int pixel = static_cast<int>(std::lround((i * step - origin) / unit));
			if (pixel >= size) break;
			function(pixel, number(i * step));
		}
	};

	// A dark line next to a light one shows up on any background
	each(view.x, view.unit_x, image.Width(), [&](int x, std::string const&) {
		image.Fill({x, 0, 1, image.Height()}, {255, 255, 255}, .6);
		image.Fill({x + 1, 0, 1, image.Height()}, {0, 0, 0}, .6);
	});
	if (rows) each(view.y, view.unit_y, image.Height(), [&](int y, std::string const&) {
		image.Fill({0, y, image.Width(), 1}, {255, 255, 255}, .6);
		image.Fill({0, y + 1, image.Width(), 1}, {0, 0, 0}, .6);
	});

	// The labels of the columns are at the top, and those of the rows on the
	// left, below that of the first column if there is one
	auto label_height = Image::LabelSize("0").height;
	each(view.x, view.unit_x, image.Width(), [&](int x, std::string const& text) { image.Label(text, x + 2, 0); });
	if (rows) each(view.y, view.unit_y, image.Height(), [&](int y, std::string const& text) {
		if (y + 2 >= label_height) image.Label(text, 0, y + 2);
	});
}

std::optional<PixelRect> VisibleBounds(const uint8_t *data, int width, int height, ptrdiff_t pitch, bool flipped) {
	int left = width, right = -1, top = height, bottom = -1;
	for (int y = 0; y < height; ++y) {
		auto row = data + (flipped ? height - 1 - y : y) * pitch;
		for (int x = 0; x < width; ++x) {
			if (!row[x * 4 + 3]) continue;
			left = std::min(left, x);
			right = std::max(right, x);
			top = std::min(top, y);
			bottom = y;
		}
	}
	if (right < 0) return {};
	return PixelRect{left, top, right - left + 1, bottom - top + 1};
}

std::string Base64(std::span<const uint8_t> data) {
	constexpr const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string ret;
	ret.reserve((data.size() + 2) / 3 * 4);
	for (size_t i = 0; i < data.size(); i += 3) {
		uint32_t bits = data[i] << 16;
		if (i + 1 < data.size()) bits |= data[i + 1] << 8;
		if (i + 2 < data.size()) bits |= data[i + 2];
		ret += alphabet[bits >> 18];
		ret += alphabet[bits >> 12 & 63];
		ret += i + 1 < data.size() ? alphabet[bits >> 6 & 63] : '=';
		ret += i + 2 < data.size() ? alphabet[bits & 63] : '=';
	}
	return ret;
}

}
