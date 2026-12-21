// Offline DSP experiments. Interleaved PCM. The waveform control is unprotected.
#pragma once
#include <vector>

namespace ve {
using Audio = std::vector<float>;
enum class Method { waveform, spectral };
// Apply after all processing. Returns attenuation in dB, shared across channels.
double protect(Audio &x, int channels);
// Keep formants applies only to independent spectral pitch changes.
// The raw diagnostic tap returns samples before output headroom.
Audio renderRaw(const Audio &input, int channels, int rate, double pitch, double speed,
                Method method, bool keepFormants=false);
Audio render(const Audio &input, int channels, int rate, double pitch, double speed,
                Method method, bool keepFormants=false);
}
