// Local key estimation with the drone-v2 model (MIT code and weights), run through ONNX Runtime.
// The front end is a native port of drone's single-rate CQT: 208 log-spaced filters (24 bins per
// octave from fmin = 16.351597933828117 * 2^(8/12) Hz), n_fft 32768, hop 4096, constant padding and
// centred frames, L1-normalised wavelets with 1 % L1 sparsity; the model consumes log1p(|CQT|) rows
// 8..199 (192 bins) at 22050 Hz and emits 24 logits (class = tonic * 2 + minor).
#pragma once

#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

namespace Netmusic::KeyModel {

// drone-v2 expects 22050 Hz mono float PCM (44100 Hz input is decimated by two internally). tonic is
// 0 = C .. 11 = B. Returns false when the model cannot be used (callers fall back to the DSP key
// estimator).
bool EstimateKey (const std::vector<float>& mono, int sampleRate, int& tonic, bool& minor,
                  std::wstring& error, const std::atomic<bool>* cancel = nullptr);

// Log-magnitude CQT front end of the model (192 bins x frames, row-major bin * frames + frame) —
// exposed for tests and reference parity checks. Returns an empty vector with frames = 0 when the
// input is too short or cancel flips while the transform is running.
std::vector<float> ComputeLogCqt (const float* mono, size_t sampleCount, int sampleRate, int& frames,
                                  const std::atomic<bool>* cancel = nullptr);

} // namespace Netmusic::KeyModel
