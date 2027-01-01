// Local key estimation with the S-KEY model (Deezer), run through ONNX Runtime.
// The exported skey.onnx weights are licensed for NON-COMMERCIAL RESEARCH USE ONLY (the upstream
// MIT license does not cover the model weights). Commercial builds omit the model
// (node scripts/build.mjs --commercial); the DSP key estimator takes over when it is missing.
#pragma once

#include <atomic>
#include <string>
#include <vector>

namespace Netmusic::KeyModel {

// mono must be 22050 Hz mono float PCM. tonic is 0 = C .. 11 = B. Returns false when the
// model cannot be used (callers fall back to the DSP key estimator).
bool EstimateKey (const std::vector<float>& mono, int sampleRate, int& tonic, bool& minor,
                  std::wstring& error, const std::atomic<bool>* cancel = nullptr);

} // namespace Netmusic::KeyModel
