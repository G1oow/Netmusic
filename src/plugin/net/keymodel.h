// Local key estimation with the MusicalKeyCNN model (keynet.onnx, MIT code and weights), run
// through ONNX Runtime. The 105-bin log-magnitude CQT front end matches librosa's
// cqt(sr=44100, hop_length=8820, n_bins=105, bins_per_octave=24, fmin=65) as used by the official
// reference; it is a native port of the MIT-licensed rosa CQT transform used by
// musical-key-cnn-rs (see Contents/Resources/licenses/).
#pragma once

#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

namespace Netmusic::KeyModel {

// MusicalKeyCNN expects 44100 Hz mono float PCM. tonic is 0 = C .. 11 = B. Returns false when the
// model cannot be used (callers fall back to the DSP key estimator).
bool EstimateKey (const std::vector<float>& mono, int sampleRate, int& tonic, bool& minor,
                  std::wstring& error, const std::atomic<bool>* cancel = nullptr);

// Log-magnitude CQT front end of the model (105 bins x frames, row-major bin * frames + frame) —
// exposed for tests and reference parity checks. Returns an empty vector with frames = 0 when the
// input is too short or cancel flips while the transform is running.
std::vector<float> ComputeLogCqt (const float* mono, size_t sampleCount, int& frames,
                                  const std::atomic<bool>* cancel = nullptr);

} // namespace Netmusic::KeyModel
