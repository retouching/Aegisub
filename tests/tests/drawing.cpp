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

#include <libaegisub/ass/drawing.h>

#include <main.h>

using namespace agi::ass;

TEST(lagi_drawing, numbers) {
	EXPECT_EQ("0", FormatNumber(0));
	EXPECT_EQ("0", FormatNumber(-0.001));
	EXPECT_EQ("-0.01", FormatNumber(-0.006));
	EXPECT_EQ("1", FormatNumber(0.999));
	EXPECT_EQ("12.5", FormatNumber(12.5));
	EXPECT_EQ("100", FormatNumber(100));
	EXPECT_EQ("-3.142", FormatNumber(-3.14159, 3));
	EXPECT_EQ("3", FormatNumber(3.14159, 0));
	EXPECT_EQ("1920.05", FormatNumber(1920.05));
}

TEST(lagi_drawing, parse) {
	EXPECT_EQ("m 0 0 l 10 0 10 10 b 1 2 3 4 5 6", Drawing("m 0 0 l 10 0 10 10 b 1 2 3 4 5 6").ToString());
	EXPECT_EQ("m 1.5 -2 l 3 4", Drawing("  m1.5 -2.00l3\t4 ").ToString());
	EXPECT_EQ("m 0 0 s 1 1 2 2 3 3 c", Drawing("m 0 0 s 1 1 2 2 3 3 c").ToString());
	EXPECT_EQ("m 0 0 l 1 1", Drawing("5 6 m 0 0 l 1 1 7 ? l").ToString());
	EXPECT_TRUE(Drawing("").Empty());
	EXPECT_TRUE(Drawing("hello").Empty());
}

TEST(lagi_drawing, rectangle) {
	Drawing drawing;
	drawing.AddRectangle(10, 20, 30, 40);
	EXPECT_EQ("m 10 20 l 40 20 40 60 10 60", drawing.ToString());
	EXPECT_TRUE(drawing.IsRectangle());
	EXPECT_TRUE(Drawing("m 0 0 l 0 5 6 5 6 0 0 0").IsRectangle());
	EXPECT_FALSE(Drawing("m 0 0 l 0 5 6 5 6 1").IsRectangle());
	EXPECT_FALSE(Drawing("m 0 0 l 0 5 6 5").IsRectangle());
	drawing.Append(drawing);
	EXPECT_EQ("m 10 20 l 40 20 40 60 10 60 m 10 20 l 40 20 40 60 10 60", drawing.ToString());
	EXPECT_FALSE(drawing.IsRectangle());

	Drawing rounded;
	rounded.AddRectangle(0, 0, 100, 50, 10);
	EXPECT_EQ((Bounds{0, 0, 100, 50}), rounded.GetBounds());
	EXPECT_EQ("m 10 0 l 90 0 b 95.52 0 100 4.48 100 10 l 100 40", rounded.ToString().substr(0, 48));

	// The radius can't be more than half of a side
	Drawing pill;
	pill.AddRectangle(0, 0, 100, 50, 1000);
	EXPECT_EQ("m 25 0 l 75 0", pill.ToString().substr(0, 13));
}

TEST(lagi_drawing, ellipse) {
	Drawing drawing;
	drawing.AddEllipse(-10, 0, 20, 40);
	EXPECT_EQ((Bounds{-10, 0, 10, 40}), drawing.GetBounds());
	EXPECT_EQ("m 0 0 b 5.52 0 10 8.95 10 20 10 31.05", drawing.ToString().substr(0, 37));
}

TEST(lagi_drawing, curve) {
	const Point points[] = {{0, 0}, {60, 0}, {60, 60}, {0, 60}};
	Drawing closed;
	closed.AddCurve(points);
	EXPECT_EQ("m 0 0 b 10 -10 50 -10 60 0 70 10 70 50 60 60 50 70 10 70 0 60 -10 50 -10 10 0 0", closed.ToString());

	Drawing open;
	open.AddCurve(points, false);
	EXPECT_EQ("m 0 0 b 10 0 50 -10 60 0 70 10 70 50 60 60 50 70 10 60 0 60", open.ToString());

	Drawing line;
	line.AddCurve(std::span(points).first(2));
	EXPECT_EQ("m 0 0 l 60 0", line.ToString());
}

TEST(lagi_drawing, transform) {
	Drawing drawing("m 0 0 l 10 0 b 1 2 3 4 5 6");
	drawing.Transform([](Point p) { return Point{p.y + 1, p.x * 2}; });
	EXPECT_EQ("m 1 0 l 1 20 b 3 2 5 6 7 10", drawing.ToString());
}

TEST(lagi_drawing, subdivide) {
	Drawing square("m 0 0 l 10 0 10 10 0 10");
	square.Subdivide(5);
	EXPECT_EQ("m 0 0 l 5 0 10 0 10 5 10 10 5 10 0 10 0 5 0 0", square.ToString());
	square.Subdivide(100);
	EXPECT_EQ("m 0 0 l 5 0 10 0 10 5 10 10 5 10 0 10 0 5 0 0", square.ToString());

	Drawing curve("m 0 0 b 0 10 10 10 10 0 m 20 20 l 30 20 30 30");
	curve.Subdivide(16);
	EXPECT_EQ("m 0 0 b 0 5 2.5 7.5 5 7.5 7.5 7.5 10 5 10 0 l 0 0 m 20 20 l 30 20 30 30 20 20", curve.ToString());
}
