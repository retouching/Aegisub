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

#include <libaegisub/motion/projection.h>
#include <libaegisub/motion/track.h>

#include <main.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <future>
#include <numbers>
#include <random>

using namespace agi::motion;

namespace {
constexpr int Width = 480, Height = 270;

/// A picture full of random shapes
struct Texture {
	int width, height;
	std::vector<std::array<float, 3>> pixels;

	/// @param size Typical size of the shapes
	Texture(int width, int height, unsigned seed, double size) : width(width), height(height) {
		std::minstd_rand random(seed);
		auto pick = [&](double from, double to) { return from + (to - from) * (random() % 10000) / 10000.; };
		pixels.assign(static_cast<size_t>(width) * height, {90, 100, 110});
		int count = static_cast<int>(3 * width * height / (size * size));
		for (int i = 0; i < count; ++i) {
			double cx = pick(0, width), cy = pick(0, height), rx = pick(.2, .8) * size, ry = pick(.2, .8) * size;
			bool ellipse = random() % 2;
			std::array<float, 3> color{static_cast<float>(pick(20, 235)), static_cast<float>(pick(20, 235)), static_cast<float>(pick(20, 235))};
			for (int y = std::max(0, static_cast<int>(cy - ry)); y < std::min<double>(height, cy + ry); ++y) {
				for (int x = std::max(0, static_cast<int>(cx - rx)); x < std::min<double>(width, cx + rx); ++x) {
					if (!ellipse || std::hypot((x - cx) / rx, (y - cy) / ry) < 1)
						pixels[static_cast<size_t>(y) * width + x] = color;
				}
			}
		}
	}

	std::array<float, 3> operator()(double x, double y) const {
		x = std::clamp(x - .5, 0., width - 1.001);
		y = std::clamp(y - .5, 0., height - 1.001);
		int column = static_cast<int>(x), row = static_cast<int>(y);
		auto fx = static_cast<float>(x - column), fy = static_cast<float>(y - row);
		auto top = &pixels[static_cast<size_t>(row) * width + column], bottom = top + width;
		std::array<float, 3> ret;
		for (int i = 0; i < 3; ++i)
			ret[i] = (1 - fy) * ((1 - fx) * top[0][i] + fx * top[1][i]) + fy * ((1 - fx) * bottom[0][i] + fx * bottom[1][i]);
		return ret;
	}
};

/// A board which moves in front of a picture
struct Scene {
	/// The textures have two pixels per pixel of the video
	Texture board{320, 200, 1, 24};
	Texture background{Width * 2, Height * 2, 2, 60};
	/// Where the board is in the first frame
	agi::ass::Bounds area{120, 60, 280, 160};

	std::function<Transform(int)> motion = [](int) { return Transform(); };
	/// Bend the board
	std::function<Point(Point, int)> bend = [](Point p, int) { return p; };
	double noise = 0;
	std::function<double(int)> brightness = [](int) { return 1.; };
	/// Something in front of the board
	std::function<agi::ass::Bounds(int)> cover = [](int) { return agi::ass::Bounds{}; };
	/// Part of the time between two frames during which the picture is taken
	double shutter = 0;

	std::vector<unsigned char> Render(int frame) const {
		std::vector<float> sums(Width * Height * 3);
		int exposures = shutter > 0 ? 8 : 1;
		auto front = cover(frame);
		for (int exposure = 0; exposure < exposures; ++exposure) {
			auto transform = motion(frame);
			if (exposures > 1) {
				double t = ((exposure + .5) / exposures - .5) * shutter;
				auto before = motion(frame - 1), after = motion(frame + 1);
				for (int i = 0; i < 9; ++i) transform.m[i] += t * (after.m[i] - before.m[i]) / 2;
			}
			auto inverse = transform.Inverse();
			for (int y = 0; y < Height; ++y) {
				for (int x = 0; x < Width; ++x) {
					auto out = &sums[(static_cast<size_t>(y) * Width + x) * 3];
					for (double sy : {.25, .75}) {
						for (double sx : {.25, .75}) {
							Point p{x + sx, y + sy};
							auto q = bend(inverse(p), frame);
							std::array<float, 3> color;
							if (p.x >= front.left && p.x < front.right && p.y >= front.top && p.y < front.bottom)
								color = {40, 200, 90};
							else if (q.x >= area.left && q.x < area.right && q.y >= area.top && q.y < area.bottom)
								color = board((q.x - area.left) * 2, (q.y - area.top) * 2);
							else
								color = background(p.x * 2, p.y * 2);
							for (int i = 0; i < 3; ++i) out[i] += color[i];
						}
					}
				}
			}
		}

		std::minstd_rand random(1000 + frame);
		std::normal_distribution<double> normal(0, std::max(noise, 1e-9));
		double factor = brightness(frame) / (4 * exposures);
		std::vector<unsigned char> pixels(Width * Height * 4, 255);
		for (size_t i = 0; i < Width * Height; ++i) {
			for (int channel = 0; channel < 3; ++channel)
				pixels[i * 4 + channel] = static_cast<unsigned char>(std::clamp(sums[i * 3 + channel] * factor + normal(random) + .5, 0., 255.));
		}
		return pixels;
	}
};

/// Render frames at the same time, as this is what takes the longest
std::vector<std::vector<unsigned char>> RenderAll(Scene const& scene, int frames) {
	std::vector<std::future<std::vector<unsigned char>>> tasks;
	for (int frame = 0; frame < frames; ++frame)
		tasks.push_back(std::async(std::launch::async, [&scene, frame] { return scene.Render(frame); }));
	std::vector<std::vector<unsigned char>> pictures;
	for (auto& task : tasks) pictures.push_back(task.get());
	return pictures;
}

Picture View(std::vector<unsigned char> const& pixels) { return {pixels.data(), Width * 4, Width, Height}; }

std::vector<Point> Polygon(agi::ass::Bounds const& bounds) {
	auto corners = Corners(bounds);
	return {corners.begin(), corners.end()};
}

/// Differences between where the board is and where it was found
struct Errors {
	double position = 0, angle = 0, scale = 0;
	/// Average and largest distance of the corners
	double corners = 0, worst = 0;
	double confidence = 1, visible = 1;
};

Errors Measure(Scene const& scene, Model model, int frames = 100) {
	auto pictures = RenderAll(scene, frames);
	RegionTracker tracker(View(pictures[0]), Polygon({scene.area.left + 4, scene.area.top + 4, scene.area.right - 4, scene.area.bottom - 4}), {}, model);
	Errors errors;
	Transform guess;
	Point center{(scene.area.left + scene.area.right) / 2, (scene.area.top + scene.area.bottom) / 2};
	for (int frame = 1; frame < frames; ++frame) {
		auto match = tracker.Track(View(pictures[frame]), guess, 16);
		guess = match.transform;

		auto expected = scene.motion(frame);
		auto distance = [&](Point p) { auto d = expected(p) - match.transform(p); return std::hypot(d.x, d.y); };
		auto a = expected.Derivative(center), b = match.transform.Derivative(center);
		errors.position += distance(center) / (frames - 1);
		errors.angle += std::abs(std::atan2(a[2], a[0]) - std::atan2(b[2], b[0])) * 180 / std::numbers::pi / (frames - 1);
		errors.scale += std::abs(match.transform.Scale(center) / expected.Scale(center) - 1) / (frames - 1);
		for (auto corner : Corners(scene.area)) {
			errors.corners += distance(corner) / 4 / (frames - 1);
			errors.worst = std::max(errors.worst, distance(corner));
		}
		errors.confidence = std::min(errors.confidence, match.confidence);
		errors.visible = std::min(errors.visible, match.visible);
	}
	return errors;
}

/// Measure two scenes at the same time
std::pair<Errors, Errors> Measure(Scene const& a, Model model_a, Scene const& b, Model model_b) {
	auto other = std::async(std::launch::async, [&] { return Measure(a, model_a); });
	auto second = Measure(b, model_b);
	return {other.get(), second};
}

Transform Around(Point center, Transform const& transform) {
	return Transform::Translation(center) * transform * Transform::Translation({-center.x, -center.y});
}

Transform Moving(int frame) {
	return Transform::Translation({60 * std::sin(frame / 25.), 30 * std::sin(frame / 17.)});
}

Transform Turning(int frame) {
	return Transform::Translation({40 * std::sin(frame / 25.), 20 * std::sin(frame / 17.)})
		* Around({200, 110}, Transform::Similarity(1 + .4 * std::sin(frame / 30.), .6 * std::sin(frame / 20.), {}));
}

Transform Tilting(int frame) {
	double t = std::sin(frame / 30.), s = std::sin(frame / 19.);
	return *Transform::FromQuads({{{120, 60}, {280, 60}, {280, 160}, {120, 160}}},
		{{{120 + 40 * t, 60 + 25 * t}, {280 + 10 * s, 60 - 15 * t}, {280 - 20 * t, 160 + 20 * s}, {120 + 15 * s, 160 - 20 * t}}});
}
}

TEST(lagi_motion, transform) {
	auto near = [](Point a, Point b) { return std::hypot(a.x - b.x, a.y - b.y) < 1e-9; };
	auto a = Transform::Similarity(2, std::numbers::pi / 2, {10, 0});
	EXPECT_TRUE(near({10, 2}, a(Point{1, 0})));
	EXPECT_TRUE(near({1, 0}, a.Inverse()(Point{10, 2})));
	EXPECT_NEAR(2, a.Scale({5, 5}), 1e-9);

	Quad from{{{0, 0}, {100, 0}, {100, 50}, {0, 50}}}, to{{{10, 5}, {90, 15}, {95, 60}, {0, 40}}};
	auto b = Transform::FromQuads(from, to);
	ASSERT_TRUE(b);
	for (int i = 0; i < 4; ++i) EXPECT_TRUE(near(to[i], (*b)(from[i])));
	EXPECT_TRUE(near(a((*b)(Point{30, 20})), (a * *b)(Point{30, 20})));
	auto derivative = b->Derivative({30, 20});
	auto step = ((*b)(Point{30.0001, 20}) - (*b)(Point{30, 20})) * 10000;
	EXPECT_NEAR(step.x, derivative[0], 1e-4);
	EXPECT_NEAR(step.y, derivative[2], 1e-4);

	EXPECT_FALSE(Transform::FromQuads({{{0, 0}, {50, 0}, {100, 0}, {0, 50}}}, to));
}

TEST(lagi_motion, polygons) {
	std::vector<Point> triangle{{0, 0}, {10, 0}, {0, 10}};
	EXPECT_EQ(50, Area(triangle));
	EXPECT_TRUE(Contains(triangle, {2, 2}));
	EXPECT_FALSE(Contains(triangle, {8, 8}));
	EXPECT_EQ((agi::ass::Bounds{0, 0, 10, 10}), GetBounds(triangle));
}

TEST(lagi_motion, position) {
	Scene scene;
	scene.motion = Moving;
	auto errors = Measure(scene, Model::Position);
	EXPECT_LT(errors.position, .25);
	EXPECT_LT(errors.worst, .5);
	EXPECT_GT(errors.confidence, .9);
}

TEST(lagi_motion, scale_and_rotation) {
	Scene scene;
	scene.motion = Turning;
	auto errors = Measure(scene, Model::Similarity);
	EXPECT_LT(errors.position, .25);
	EXPECT_LT(errors.angle, .3);
	EXPECT_LT(errors.scale, .01);
	EXPECT_LT(errors.worst, 1);
	EXPECT_GT(errors.confidence, .9);
}

TEST(lagi_motion, perspective) {
	Scene scene;
	scene.motion = Tilting;
	auto errors = Measure(scene, Model::Perspective);
	EXPECT_LT(errors.corners, .5);
	EXPECT_LT(errors.worst, 1);
	EXPECT_GT(errors.confidence, .9);
}

TEST(lagi_motion, noise_and_light) {
	Scene scene;
	scene.motion = Turning;
	scene.noise = 8;
	scene.brightness = [](int frame) { return 1 - .5 * std::abs(std::sin(frame / 15.)); };
	auto tilting = scene;
	tilting.motion = Tilting;
	auto [turned, tilted] = Measure(scene, Model::Similarity, tilting, Model::Perspective);
	EXPECT_LT(turned.position, .25);
	EXPECT_LT(turned.angle, .3);
	EXPECT_LT(turned.scale, .01);
	EXPECT_LT(tilted.corners, .5);
}

TEST(lagi_motion, partly_covered) {
	Scene scene;
	scene.motion = Turning;
	// Goes in front of a third of the board
	scene.cover = [](int frame) { return agi::ass::Bounds{frame * 5. - 60, 0, frame * 5., Height}; };
	auto tilting = scene;
	tilting.motion = Tilting;
	auto [turned, tilted] = Measure(scene, Model::Similarity, tilting, Model::Perspective);
	EXPECT_LT(turned.position, .25);
	EXPECT_LT(turned.angle, .3);
	EXPECT_LT(turned.scale, .01);
	EXPECT_LT(turned.visible, .8);
	EXPECT_LT(tilted.corners, .5);
}

TEST(lagi_motion, motion_blur) {
	Scene scene;
	scene.motion = [](int frame) { return Transform::Translation({80 * std::sin(frame / 10.), 40 * std::sin(frame / 7.)}); };
	scene.shutter = .5;
	auto errors = Measure(scene, Model::Position);
	EXPECT_LT(errors.position, .25);
}

namespace {
/// Follow the board through a scene
Track::Run Follow(Scene const& scene, Model model, int frames, Follower::Options const& options = {}) {
	auto pictures = RenderAll(scene, frames);
	Follower follower(View(pictures[0]), Polygon(scene.area), {}, model, options);
	Track::Run run;
	std::vector<std::optional<Track::Position>> hidden;
	for (int frame = 1; frame < frames; ++frame) {
		auto step = follower.Next(View(pictures[frame]));
		if (step.status == Follower::Status::Lost) {
			run.reason = step.reason;
			break;
		}
		if (step.status == Follower::Status::Hidden) {
			hidden.push_back({});
			continue;
		}
		run.positions.insert(run.positions.end(), hidden.begin(), hidden.end());
		hidden.clear();
		run.positions.push_back(Track::Position{step.match.transform, Track::Source::Measured, step.match.confidence, step.match.visible, step.match.error});
	}
	return run;
}

double Distance(Point a, Point b) { return std::hypot(a.x - b.x, a.y - b.y); }
}

TEST(lagi_motion, hidden_for_a_while) {
	Scene scene;
	scene.motion = Moving;
	scene.cover = [](int frame) { return frame > 20 && frame < 28 ? agi::ass::Bounds{0, 0, Width, Height} : agi::ass::Bounds{}; };
	auto run = Follow(scene, Model::Similarity, 45);
	EXPECT_EQ(Follower::Reason::None, run.reason);
	ASSERT_EQ(44, run.positions.size());
	for (int frame = 1; frame < 45; ++frame) {
		ASSERT_EQ(frame <= 20 || frame >= 28, !!run.positions[frame - 1]) << frame;
		if (auto const& position = run.positions[frame - 1]) {
			EXPECT_LT(Distance(Moving(frame)(Point{200, 110}), position->transform(Point{200, 110})), .1) << frame;
		}
	}

	Track track{Polygon(scene.area), {{0, {Transform(), run, {}}}}};
	auto positions = track.Positions();
	ASSERT_EQ(45, positions.size());
	EXPECT_EQ(Track::Source::Given, positions[0].source);
	EXPECT_EQ(Track::Source::Measured, positions[20].source);
	EXPECT_EQ(Track::Source::Guessed, positions[24].source);
	EXPECT_LT(Distance(Moving(24)(Point{200, 110}), positions[24].transform(Point{200, 110})), .3);
}

TEST(lagi_motion, scene_change) {
	Scene scene;
	scene.motion = [](int frame) { return frame < 15 ? Moving(frame) : Transform::Translation({5000, 0}); };
	scene.brightness = [](int frame) { return frame < 15 ? 1 : .4; };
	auto run = Follow(scene, Model::Similarity, 40);
	EXPECT_EQ(Follower::Reason::SceneChange, run.reason);
	EXPECT_EQ(14, run.positions.size());
}

TEST(lagi_motion, leaves_the_picture) {
	Scene scene;
	scene.motion = [](int frame) { return Transform::Translation({frame * 9., 0}); };
	auto run = Follow(scene, Model::Similarity, 60);
	EXPECT_EQ(Follower::Reason::OutOfPicture, run.reason);
	// Its left side is at 480 in the frame 40
	EXPECT_GE(run.positions.size(), 30);
	EXPECT_LE(run.positions.size(), 40);
}

TEST(lagi_motion, uniform_region) {
	Scene scene;
	std::ranges::fill(scene.board.pixels, std::array<float, 3>{120, 120, 120});
	auto picture = scene.Render(0);
	auto inside = Polygon({140, 80, 260, 140});
	EXPECT_GT(RegionTracker(View(picture), inside, {}, Model::Position).Precision(), 1);

	// A single edge doesn't tell how the region moves along it
	for (int y = 0; y < scene.board.height; ++y)
		std::fill_n(&scene.board.pixels[y * scene.board.width], scene.board.width / 2, std::array<float, 3>{40, 40, 40});
	picture = scene.Render(0);
	EXPECT_GT(RegionTracker(View(picture), inside, {}, Model::Position).Precision(), .3);

	EXPECT_LT(RegionTracker(View(Scene().Render(0)), inside, {}, Model::Position).Precision(), .02);
}

TEST(lagi_motion, changes_of_appearance) {
	// Another board appears gradually on top of the first one
	Scene scene;
	Texture other{320, 200, 7, 24};
	auto pictures = std::vector<std::vector<unsigned char>>();
	auto first = scene.board.pixels;
	scene.motion = Moving;
	for (int frame = 0; frame < 60; ++frame) {
		float part = std::min(frame / 50.f, 1.f);
		for (size_t i = 0; i < first.size(); ++i) {
			for (int channel = 0; channel < 3; ++channel)
				scene.board.pixels[i][channel] = (1 - part) * first[i][channel] + part * other.pixels[i][channel];
		}
		pictures.push_back(scene.Render(frame));
	}
	Follower follower(View(pictures[0]), Polygon(scene.area), {}, Model::Similarity, {});
	for (int frame = 1; frame < 60; ++frame) {
		auto step = follower.Next(View(pictures[frame]));
		ASSERT_EQ(Follower::Status::Found, step.status) << frame;
		EXPECT_LT(Distance(Moving(frame)(Point{200, 110}), step.match.transform(Point{200, 110})), .5) << frame;
	}
}

TEST(lagi_motion, points) {
	std::vector<Point> points;
	for (int y = 75; y < 160; y += 23) {
		for (int x = 135; x < 280; x += 26) points.push_back({static_cast<double>(x), static_cast<double>(y)});
	}

	auto follow = [&](Scene const& scene, std::function<Point(Point, int)> const& where) {
		auto pictures = RenderAll(scene, 60);
		PointsFollower follower(View(pictures[0]), points, 21, {});
		double sum = 0, worst = 0;
		for (int frame = 1; frame < 60; ++frame) {
			auto step = follower.Next(View(pictures[frame]));
			EXPECT_EQ(Follower::Status::Found, step.status) << frame;
			if (step.status != Follower::Status::Found) break;
			for (size_t i = 0; i < points.size(); ++i) {
				double distance = Distance(where(points[i], frame), step.points[i].position);
				sum += distance / points.size() / 59;
				worst = std::max(worst, distance);
			}
		}
		return std::make_pair(sum, worst);
	};

	Scene scene, covered, bent;
	scene.motion = Turning;
	auto turned = [](Point p, int frame) { return Turning(frame)(p); };
	auto simple = std::async(std::launch::async, [&] { return follow(scene, turned); });

	// Some points are guessed from the others
	covered.motion = Turning;
	covered.cover = [](int frame) { return agi::ass::Bounds{frame * 5., 0, frame * 5. + 40, Height}; };
	auto guessed = std::async(std::launch::async, [&] { return follow(covered, turned); });

	auto wave = [](double y, int frame) { return 6 * (std::sin(y / 18 + frame / 12.) - std::sin(y / 18)); };
	bent.motion = Moving;
	bent.bend = [=](Point p, int frame) { return Point{p.x - wave(p.y, frame), p.y}; };
	auto [mean, worst] = follow(bent, [=](Point p, int frame) { return Moving(frame)(Point{p.x + wave(p.y, frame), p.y}); });
	EXPECT_LT(mean, .5);
	EXPECT_LT(worst, 2);

	std::tie(mean, worst) = simple.get();
	EXPECT_LT(mean, .25);
	EXPECT_LT(worst, 1.5);
	std::tie(mean, worst) = guessed.get();
	EXPECT_LT(mean, .5);
	EXPECT_LT(worst, 3);
}

TEST(lagi_motion, corrections) {
	// The first run is wrong from the frame 10 on, which the second anchor corrects
	Track track{Polygon({0, 0, 100, 50}), {}};
	Track::Anchor a, b{Transform::Translation({20, 0}), {}, {}};
	for (int i = 1; i <= 40; ++i) a.forward.positions.push_back(Track::Position{Transform::Translation({i * 1.5, 0})});
	for (int i = 1; i <= 10; ++i) b.backward.positions.push_back(Track::Position{Transform::Translation({20. - i, 0})});
	for (int i = 1; i <= 5; ++i) b.forward.positions.push_back(Track::Position{Transform::Translation({20. + i, 0})});
	track.anchors[0] = a;
	track.anchors[20] = b;

	auto positions = track.Positions();
	EXPECT_EQ(26, positions.size());
	EXPECT_NEAR(7.5, positions[5].transform(Point{0, 0}).x, 1e-6);
	EXPECT_NEAR(.25 * 22.5 + .75 * 15, positions[15].transform(Point{0, 0}).x, 1e-6);
	EXPECT_NEAR(20, positions[20].transform(Point{0, 0}).x, 1e-6);
	EXPECT_NEAR(25, positions[25].transform(Point{0, 0}).x, 1e-6);
}

TEST(lagi_motion, smooth) {
	std::minstd_rand random(3);
	std::normal_distribution<double> noise(0, .5);
	Track track{Polygon({0, 0, 100, 50}), {}};
	Track::Anchor anchor;
	for (int i = 1; i < 100; ++i)
		anchor.forward.positions.push_back(Track::Position{Transform::Translation({noise(random), noise(random)}) * Turning(i)});
	track.anchors[0] = anchor;

	auto error = [&](double smooth) {
		double sum = 0;
		for (auto const& [frame, position] : track.Positions(smooth)) sum += Distance(position.transform(Point{50, 25}), Turning(frame)(Point{50, 25}));
		return sum / 100;
	};
	EXPECT_LT(error(8), error(0) * .5);

	// It stays a move, scale and rotation
	auto position = track.Positions(8)[50].transform;
	EXPECT_NEAR(position.m[0], position.m[4], 1e-6);
	EXPECT_NEAR(position.m[1], -position.m[3], 1e-6);
}

TEST(lagi_motion, deformation) {
	std::vector<Point> from{{0, 0}, {100, 0}, {100, 100}, {0, 100}, {50, 50}};
	auto turn = Around({30, 20}, Transform::Similarity(1.2, .3, {5, 5}));
	std::vector<Point> to;
	for (auto p : from) to.push_back(turn(p));
	Deformation same(from, to);
	EXPECT_LT(Distance(turn(Point{20, 70}), same({20, 70})), 1e-6);
	EXPECT_LT(Distance(turn(Point{200, 10}), same({200, 10})), 1e-6);

	to[4] = to[4] + Point{10, 0};
	Deformation bent(from, to);
	EXPECT_EQ(to[4], bent({50, 50}));
	EXPECT_LT(Distance(turn(Point{1, 1}), bent({1, 1})), 1);
	EXPECT_GT(Distance(turn(Point{48, 52}), bent({48, 52})), 5);

	// Two points tell about scale and rotation
	Deformation two({{0, 0}, {10, 0}}, {{5, 5}, {5, 25}});
	EXPECT_LT(Distance({-15, 5}, two({0, 10})), 1e-6);
	EXPECT_LT(Distance({8, 11}, Deformation({{5, 5}}, {{8, 9}})({5, 7})), 1e-6);
}

TEST(lagi_motion, fit) {
	std::vector<Point> from{{0, 0}, {100, 10}, {90, 100}, {10, 110}, {50, 40}, {20, 60}, {70, 80}};
	auto check = [&](Transform const& transform, Model model, bool outlier) {
		std::vector<Point> to;
		for (auto p : from) to.push_back(transform(p));
		if (outlier) to[5] = to[5] + Point{15, -20};
		auto fit = Fit(from, to, model);
		ASSERT_TRUE(fit);
		EXPECT_LT(Distance(transform(Point{40, 70}), (*fit)(Point{40, 70})), outlier ? .1 : 1e-6);
	};
	for (bool outlier : {false, true}) {
		check(Transform::Translation({10, 20}), Model::Position, outlier);
		check(Transform::Similarity(1.3, .4, {10, 20}), Model::Similarity, outlier);
		check(Transform{{1, .2, 5, -.1, 1.4, 8, 0, 0, 1}}, Model::Affine, outlier);
		check(Transform{{1, .2, 5, -.1, 1.4, 8, .001, -.002, 1}}, Model::Perspective, outlier);
	}
	EXPECT_FALSE(Fit({{0, 0}}, {{1, 1}}, Model::Similarity));
}

TEST(lagi_motion, projection) {
	auto same = [](Transform const& a, Transform const& b) {
		for (Point p : {Point{0, 0}, Point{60, 0}, Point{-20, 45}, Point{70, -30}}) {
			if (Distance(a(p), b(p)) > 1e-6) return false;
		}
		return true;
	};

	// What libass draws, as measured on its output
	Projection tilted{{320, 180}, {100, 300}, 20, -30, 40, .8, 1.2, -.3};
	auto corner = tilted.ToTransform(156.25, 0)(Point{120, 60});
	EXPECT_NEAR(367.138, corner.x, .01);
	EXPECT_NEAR(27.941, corner.y, .01);
	EXPECT_TRUE(same(Transform{{1.5, 0, 10, 0, 2, 20, 0, 0, 1}}, Projection{{10, 20}, {50, 60}, 0, 0, 0, 1.5, 2}.ToTransform(312.5, -20)));

	// Tags which aren't the same can have the same effect
	for (double top : {0., -40.}) {
		for (double x : {-70., 0., 35., 120.}) {
			for (double y : {-50., 0., 10.}) {
				for (double z : {-160., 0., 45.}) {
					Projection original{{300, 200}, {280, 230}, x, y, z, 1.3, .7, .2, .1};
					auto transform = original.ToTransform(312.5, top);
					auto found = Projection::FromTransform(transform, 312.5, top);
					ASSERT_TRUE(found);
					EXPECT_EQ(0, found->shear_y);
					EXPECT_LE(std::abs(found->rotation_x), 90);
					EXPECT_TRUE(same(transform, found->ToTransform(312.5, top))) << x << ' ' << y << ' ' << z;
				}
			}
		}
	}

	auto flat = Projection::FromTransform(Transform::Similarity(2, .5, {40, 50}), 312.5, -30);
	ASSERT_TRUE(flat);
	EXPECT_NEAR(40, flat->position.x, 1e-9);
	EXPECT_NEAR(0, flat->rotation_x, 1e-9);
	EXPECT_NEAR(0, flat->rotation_y, 1e-9);
	EXPECT_NEAR(-.5 * 180 / std::numbers::pi, flat->rotation_z, 1e-9);
	EXPECT_NEAR(2, flat->scale_x, 1e-9);
	EXPECT_NEAR(0, flat->shear_x, 1e-9);
}
