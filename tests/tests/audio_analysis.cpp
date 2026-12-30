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

#include <libaegisub/audio/analysis.h>

#include <cmath>
#include <numbers>

using namespace agi;

namespace {
std::vector<float> Sine(double frequency, double amplitude, int rate, size_t count) {
	std::vector<float> samples(count);
	for (size_t i = 0; i < count; ++i)
		samples[i] = static_cast<float>(amplitude * std::sin(2 * std::numbers::pi * frequency * i / rate));
	return samples;
}
}

TEST(lagi_audio_analysis, levels) {
	auto samples = Sine(440, 1, 44100, 44100);
	std::fill(samples.begin() + 22050, samples.end(), 0.f);
	auto levels = AudioLevels(samples, 4);
	EXPECT_NEAR(-3.01, levels[0], .1);
	EXPECT_NEAR(-3.01, levels[1], .1);
	EXPECT_EQ(SilenceLevel, levels[2]);

	EXPECT_NEAR(-23.01, AudioLevels(Sine(440, .1, 44100, 44100), 1)[0], .1);
	EXPECT_EQ((std::vector<float>(5, SilenceLevel)), AudioLevels({}, 5));
	EXPECT_EQ(10u, AudioLevels(std::vector<float>(3, .5f), 10).size());
}

TEST(lagi_audio_analysis, waveform) {
	auto image = DrawWaveform(Sine(100, .5, 8000, 8000), 100, 101);
	Rgb background{20, 20, 20};
	EXPECT_EQ(background, image.At(50, 20));
	EXPECT_NE(background, image.At(50, 27));
	EXPECT_NE(background, image.At(50, 73));
	EXPECT_EQ(background, image.At(50, 80));
	DrawWaveform({}, 10, 10);
}

TEST(lagi_audio_analysis, spectrum) {
	for (double frequency : {200., 1000., 5000.}) {
		auto image = DrawSpectrum(Sine(frequency, .5, 44100, 44100), 44100, 50, 200, 8000);
		int brightest = 0;
		for (int y = 0; y < 200; ++y) {
			if (image.At(25, y).r + image.At(25, y).g > image.At(25, brightest).r + image.At(25, brightest).g) brightest = y;
		}
		EXPECT_NEAR(SpectrumRow(frequency, 200, 8000), brightest, 4) << frequency;
	}
	DrawSpectrum({}, 8000, 10, 10, 4000);
}
