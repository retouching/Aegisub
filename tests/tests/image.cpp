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

#include <main.h>

#include <libaegisub/image.h>

#include <limits>

using namespace agi;

TEST(lagi_image, clamp) {
	EXPECT_EQ((PixelRect{0, 0, 5, 4}), (PixelRect{-5, -6, 10, 10}).Clamp(20, 20));
	EXPECT_EQ((PixelRect{15, 10, 5, 10}), (PixelRect{15, 10, 100, 100}).Clamp(20, 20));
	EXPECT_EQ((PixelRect{20, 0, 0, 5}), (PixelRect{30, 0, 5, 5}).Clamp(20, 20));
}

TEST(lagi_image, from_bgra) {
	// Two rows of two pixels with padding
	const uint8_t data[] = {
		1, 2, 3, 0,  4, 5, 6, 255,  0, 0,
		7, 8, 9, 51,  10, 11, 12, 0,  0, 0,
	};
	auto image = Image::FromBgra(data, 2, 10, false, {0, 0, 2, 2});
	EXPECT_EQ((Rgb{3, 2, 1}), image.At(0, 0));
	EXPECT_EQ((Rgb{12, 11, 10}), image.At(1, 1));

	image = Image::FromBgra(data, 2, 10, true, {1, 0, 1, 2});
	EXPECT_EQ(1, image.Width());
	EXPECT_EQ((Rgb{12, 11, 10}), image.At(0, 0));
	EXPECT_EQ((Rgb{6, 5, 4}), image.At(0, 1));

	image = Image::FromBgra(data, 2, 10, false, {0, 0, 2, 2}, Rgb{100, 100, 100});
	EXPECT_EQ((Rgb{100, 100, 100}), image.At(0, 0));
	EXPECT_EQ((Rgb{6, 5, 4}), image.At(1, 0));
	EXPECT_EQ((Rgb{82, 82, 81}), image.At(0, 1));
}

TEST(lagi_image, resize) {
	Image image(4, 2);
	image.At(0, 0) = image.At(1, 0) = image.At(0, 1) = image.At(1, 1) = {200, 100, 50};
	auto half = image.Resize(2, 1);
	EXPECT_EQ((Rgb{200, 100, 50}), half.At(0, 0));
	EXPECT_EQ((Rgb{0, 0, 0}), half.At(1, 0));
	EXPECT_EQ((Rgb{100, 50, 25}), image.Resize(1, 1).At(0, 0));
	// Each pixel covers one and a third of the source
	EXPECT_EQ((Rgb{100, 50, 25}), image.Resize(3, 2).At(1, 0));

	auto large = image.Resize(8, 4);
	EXPECT_EQ((Rgb{200, 100, 50}), large.At(0, 0));
	EXPECT_EQ((Rgb{150, 75, 38}), large.At(3, 2));
	EXPECT_EQ((Rgb{50, 25, 13}), large.At(4, 2));
	EXPECT_EQ((Rgb{0, 0, 0}), large.At(7, 3));

	EXPECT_EQ((Rgb{9, 9, 9}), Image(1, 1, {9, 9, 9}).Resize(3, 3).At(2, 2));
	EXPECT_EQ((Rgb{255, 255, 255}), Image(1919, 1079, {255, 255, 255}).Resize(640, 359).At(639, 358));
}

TEST(lagi_image, drawing_outside_is_ignored) {
	Image image(10, 10);
	image.Fill({-5, -5, 7, 7}, {255, 0, 0});
	image.Fill({20, 20, 5, 5}, {255, 0, 0});
	EXPECT_EQ((Rgb{255, 0, 0}), image.At(1, 1));
	EXPECT_EQ((Rgb{0, 0, 0}), image.At(2, 2));

	image.Paste(Image(4, 4, {0, 255, 0}), 8, -2);
	EXPECT_EQ((Rgb{0, 255, 0}), image.At(9, 1));
	EXPECT_EQ((Rgb{0, 0, 0}), image.At(9, 2));
	image.Paste(Image(4, 4), 50, 50);
	image.Label("123", -3, 8);
	image.Label("123", 100, 100);
}

TEST(lagi_image, line) {
	Image image(10, 10);
	Rgb white{255, 255, 255};
	image.Line(-1e12, 5, 1e12, 5, white);
	for (int x = 0; x < 10; ++x) EXPECT_EQ(white, image.At(x, 5));
	image.Line(0, 0, 9, 9, white);
	EXPECT_EQ(white, image.At(3, 3));
	image.Line(2, 9, 2, 0, white);
	EXPECT_EQ(white, image.At(2, 7));
	image.Line(4, 20, 9, 20, white);
	constexpr double nan = std::numeric_limits<double>::quiet_NaN();
	image.Line(nan, 0, 3, 0, white);
	image.Line(0, nan, 3, 0, white);
	image.Line(1, 1, 1, 1, white);
	EXPECT_EQ((Rgb{0, 0, 0}), image.At(8, 0));
}

TEST(lagi_image, round_step) {
	EXPECT_DOUBLE_EQ(100, RoundStep(80));
	EXPECT_DOUBLE_EQ(200, RoundStep(101));
	EXPECT_DOUBLE_EQ(100, RoundStep(100));
	EXPECT_DOUBLE_EQ(5, RoundStep(2.5));
	EXPECT_DOUBLE_EQ(.1, RoundStep(.1));
	EXPECT_DOUBLE_EQ(.05, RoundStep(.03));
}

TEST(lagi_image, grid) {
	Image image(1000, 500, {128, 128, 128});
	// The left side is at -50, and a pixel is half a unit
	DrawGrid(image, {-50, 0, .5, .5});
	auto bright = [&](int x, int y) { return image.At(x, y).r > 128; };
	EXPECT_TRUE(bright(100, 450));
	EXPECT_TRUE(bright(200, 450));
	EXPECT_FALSE(bright(150, 450));
	EXPECT_FALSE(bright(101, 450));
	EXPECT_TRUE(bright(950, 100));
	EXPECT_FALSE(bright(950, 150));

	// Extreme zoom must end
	DrawGrid(image, {1000, 1000, .0001, .0001});
}

TEST(lagi_image, visible_bounds) {
	std::vector<uint8_t> data(8 * 6 * 4);
	EXPECT_FALSE(VisibleBounds(data.data(), 8, 6, 32, false));
	data[(2 * 8 + 3) * 4 + 3] = 1;
	data[(4 * 8 + 1) * 4 + 3] = 255;
	EXPECT_EQ((PixelRect{1, 2, 3, 3}), VisibleBounds(data.data(), 8, 6, 32, false));
	EXPECT_EQ((PixelRect{1, 1, 3, 3}), VisibleBounds(data.data(), 8, 6, 32, true));
}

TEST(lagi_image, base64) {
	auto encode = [](std::string_view str) { return Base64({reinterpret_cast<const uint8_t *>(str.data()), str.size()}); };
	EXPECT_EQ("", encode(""));
	EXPECT_EQ("Zg==", encode("f"));
	EXPECT_EQ("Zm8=", encode("fo"));
	EXPECT_EQ("Zm9v", encode("foo"));
	EXPECT_EQ("Zm9vYmFy", encode("foobar"));
	EXPECT_EQ("//79", encode("\xFF\xFE\xFD"));
}
