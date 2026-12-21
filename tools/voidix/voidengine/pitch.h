// Offline DSP experiments. Samples are interleaved and may exceed full scale.
#pragma once
#include <vector>

namespace ve {
using Audio = std::vector<float>;
enum class Method { waveform, spectral };
Audio render(const Audio &input, int channels, int rate, double pitch, double speed, Method method);
}
