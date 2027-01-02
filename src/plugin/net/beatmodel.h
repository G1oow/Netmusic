// Local beat/tempo estimation with the Beat This! transformer (ISMIR 2024, MIT weights),
// run through ONNX Runtime. Falls back to the DSP estimator when the model is unavailable.
#pragma once

#include <atomic>
#include <string>
#include <vector>

namespace Netmusic::BeatModel {

// mono must be 22050 Hz mono float PCM. Returns false when the model cannot be used.
bool EstimateBpm (const std::vector<float>& mono, int sampleRate, double& bpm, std::wstring& error,
                  const std::atomic<bool>* cancel = nullptr);

// Log-mel front end of the model (128 bands, 50 fps) — exposed for tests. Returns an empty
// vector with frames = 0 when cancel flips while the front end is running.
std::vector<float> ComputeLogMel (const float* mono, size_t sampleCount, int& frames,
                                  const std::atomic<bool>* cancel = nullptr);

} // namespace Netmusic::BeatModel
