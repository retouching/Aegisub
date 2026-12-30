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

#include "libaegisub/audio/analysis.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace agi {
namespace {
/// Linear up to 1 kHz, then logarithmic, close to how pitch is perceived
double Mel(double frequency) { return std::log2(1 + frequency / 1000); }

/// Fourier transform, whose size must be a power of two
void Transform(std::vector<std::complex<float>>& data) {
	size_t size = data.size();
	for (size_t i = 1, j = 0; i < size; ++i) {
		size_t bit = size / 2;
		for (; j & bit; bit /= 2) j ^= bit;
		j ^= bit;
		if (i < j) std::swap(data[i], data[j]);
	}
	for (size_t length = 2; length <= size; length *= 2) {
		auto step = std::polar(1., -2 * std::numbers::pi / length);
		std::vector<std::complex<float>> factors(length / 2);
		std::complex<double> factor = 1;
		for (auto& f : factors) {
			f = factor;
			factor *= step;
		}
		for (size_t start = 0; start < size; start += length) {
			for (size_t i = 0; i < length / 2; ++i) {
				auto even = data[start + i], odd = data[start + i + length / 2] * factors[i];
				data[start + i] = even + odd;
				data[start + i + length / 2] = even - odd;
			}
		}
	}
}

/// Color of a level from 0 to 1
Rgb Heat(double level) {
	constexpr Rgb colors[] = {{0, 0, 0}, {60, 15, 110}, {180, 45, 90}, {250, 140, 20}, {255, 255, 200}};
	double position = std::clamp(level, 0., 1.) * (std::size(colors) - 1);
	auto i = std::min<size_t>(static_cast<size_t>(position), std::size(colors) - 2);
	auto mix = [&](uint8_t from, uint8_t to) { return static_cast<uint8_t>(std::lround(from + (to - from) * (position - i))); };
	return {mix(colors[i].r, colors[i + 1].r), mix(colors[i].g, colors[i + 1].g), mix(colors[i].b, colors[i + 1].b)};
}
}

std::vector<float> AudioLevels(std::span<const float> samples, size_t count) {
	std::vector<float> levels(count, SilenceLevel);
	for (size_t i = 0; i < count; ++i) {
		size_t begin = samples.size() * i / count, end = samples.size() * (i + 1) / count;
		if (begin == end) continue;
		double sum = 0;
		for (float sample : samples.subspan(begin, end - begin)) sum += static_cast<double>(sample) * sample;
		levels[i] = std::max(SilenceLevel, static_cast<float>(10 * std::log10(sum / (end - begin))));
	}
	return levels;
}

Image DrawWaveform(std::span<const float> samples, int width, int height) {
	Image image(width, height, {20, 20, 20});
	image.Fill({0, height / 2, width, 1}, {90, 90, 90});
	for (int x = 0; x < width; ++x) {
		size_t begin = samples.size() * x / width, end = samples.size() * (x + 1) / width;
		if (begin == end) continue;
		auto [min, max] = std::ranges::minmax(samples.subspan(begin, end - begin));
		auto row = [&](float value) { return static_cast<int>(std::lround((1 - std::clamp(value, -1.f, 1.f)) / 2 * (height - 1))); };
		image.Fill({x, row(max), 1, row(min) - row(max) + 1}, {90, 200, 120});
	}
	return image;
}

double SpectrumRow(double frequency, int height, double max_frequency) {
	return (1 - Mel(frequency) / Mel(max_frequency)) * height;
}

Image DrawSpectrum(std::span<const float> samples, int sample_rate, int width, int height, double max_frequency) {
	// Around 40 ms: enough to tell frequencies apart without blurring syllables
	size_t size = 256;
	while (size < static_cast<size_t>(sample_rate / 25)) size *= 2;

	std::vector<float> window(size);
	for (size_t i = 0; i < size; ++i)
		window[i] = static_cast<float>(.5 - .5 * std::cos(2 * std::numbers::pi * i / size));

	// The frequencies of each row
	std::vector<std::pair<size_t, size_t>> bins(height);
	for (int y = 0; y < height; ++y) {
		auto bin = [&](double row) {
			double frequency = (std::exp2((1 - row / height) * Mel(max_frequency)) - 1) * 1000;
			return static_cast<size_t>(std::clamp(frequency * size / sample_rate, 0., size / 2. - 1));
		};
		bins[y] = {bin(y + 1), std::max(bin(y), bin(y + 1)) + 1};
	}

	Image image(width, height);
	std::vector<std::complex<float>> data(size);
	for (int x = 0; x < width; ++x) {
		auto center = static_cast<int64_t>((x + .5) * samples.size() / width);
		for (size_t i = 0; i < size; ++i) {
			int64_t position = center + static_cast<int64_t>(i) - static_cast<int64_t>(size / 2);
			bool inside = position >= 0 && position < static_cast<int64_t>(samples.size());
			data[i] = inside ? samples[position] * window[i] : 0.f;
		}
		Transform(data);
		for (int y = 0; y < height; ++y) {
			float power = 0;
			for (size_t bin = bins[y].first; bin < bins[y].second; ++bin)
				power = std::max(power, std::norm(data[bin]));
			// A full scale sine has a magnitude of a quarter of the size with this window
			double level = 10 * std::log10(power / (size * size / 16.) + 1e-12);
			image.At(x, y) = Heat((level + 90) / 80);
		}
	}
	return image;
}

}
