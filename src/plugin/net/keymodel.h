// Local key estimation with the S-KEY model (Deezer; the inference code is MIT, but the exported
// model weights are licensed for non-commercial research use only), run through ONNX Runtime.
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
