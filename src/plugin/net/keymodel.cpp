#include "keymodel.h"

#include "onnxrt.h"

#include <algorithm>
#include <cmath>

namespace Netmusic::KeyModel {

namespace {

constexpr int kRate = 22050;
constexpr double kMaxSeconds = 240.0;
// The S-KEY graph runs a VQT whose strided convolutions fail (shape mismatch) on inputs that are
// too short. 3 s is the measured lower bound where the graph runs cleanly; shorter audio skips the
// model quietly and falls back to the DSP key estimator.
constexpr double kMinSeconds = 3.0;

// Class order of the S-KEY export: 12 major keys starting at A, then 12 minor keys starting at
// B ("A Major", "Bb Major", ..., "Bb minor"). Values are pitch classes (0 = C).
constexpr int kKeyTonic[24] = {9, 10, 11, 0, 1, 2, 3, 4, 5, 6, 7, 8, 11, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
constexpr bool kKeyMinor[24] = {false, false, false, false, false, false, false, false,
                                false, false, false, false, true,  true,  true,  true,
                                true,  true,  true,  true,  true,  true,  true,  true};

} // namespace

bool EstimateKey (const std::vector<float>& mono, int sampleRate, int& tonic, bool& minor,
                  std::wstring& error, const std::atomic<bool>* cancel)
{
    if (sampleRate != kRate)
    {
        error = L"仅支持 22050 Hz 单声道";
        return false;
    }
    if (mono.size () < static_cast<size_t> (static_cast<double> (kRate) * kMinSeconds))
    {
        error = L"音频过短";
        return false;
    }
    const size_t n = std::min (mono.size (), static_cast<size_t> (kMaxSeconds * kRate));
    float peak = 0.f;
    for (size_t i = 0; i < n; ++i)
        peak = std::max (peak, std::fabs (mono[i]));
    if (peak <= 1e-6f)
    {
        error = L"音频过于安静";
        return false;
    }

    // The exported graph expects peak-normalized audio.
    std::vector<float> input (n);
    const float scale = 1.f / peak;
    for (size_t i = 0; i < n; ++i)
        input[i] = mono[i] * scale;

    const std::wstring modelPath = Onnx::FindModel (L"skey.onnx");
    if (modelPath.empty ())
    {
        error = L"skey.onnx 未找到";
        return false;
    }
    Onnx::Session session;
    if (! session.Load (modelPath, error))
        return false;
    if (cancel && cancel->load ())
    {
        error = L"已取消";
        return false;
    }

    const int64_t shape[2] = {1, static_cast<int64_t> (n)};
    const std::vector<std::vector<int64_t>> expected = {{24}};
    std::vector<std::vector<float>> outputs;
    std::vector<std::vector<int64_t>> shapes;
    if (! session.Run ("audio", input.data (), shape, 2, expected, outputs, shapes, error, cancel))
        return false;
    if (outputs.empty () || outputs[0].size () != 24)
    {
        error = L"S-KEY 输出尺寸异常";
        return false;
    }

    size_t best = 0;
    for (size_t i = 1; i < outputs[0].size (); ++i)
    {
        if (outputs[0][i] > outputs[0][best])
            best = i;
    }
    tonic = kKeyTonic[best];
    minor = kKeyMinor[best];
    return true;
}

} // namespace Netmusic::KeyModel
