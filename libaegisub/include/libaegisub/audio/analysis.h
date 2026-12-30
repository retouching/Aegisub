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

/// @file analysis.h
/// @brief Measures and pictures of audio
/// @ingroup libaegisub audio

#pragma once

#include <libaegisub/image.h>

#include <span>
#include <vector>

namespace agi {

/// Level of silence, in dB
constexpr float SilenceLevel = -96.f;

/// Get the loudness of consecutive parts of the audio
/// @param samples Mono samples from -1 to 1
/// @param count Number of parts
/// @return RMS levels in dB, where 0 is the loudest possible square wave
std::vector<float> AudioLevels(std::span<const float> samples, size_t count);

/// Draw the peaks of the audio
Image DrawWaveform(std::span<const float> samples, int width, int height);

/// Draw how loud each frequency is over time. High frequencies are at the top.
/// @param max_frequency Frequency at the top in Hz. The scale is logarithmic above 1 kHz.
Image DrawSpectrum(std::span<const float> samples, int sample_rate, int width, int height, double max_frequency);

/// Get the row of a frequency in the result of DrawSpectrum
double SpectrumRow(double frequency, int height, double max_frequency);

}
