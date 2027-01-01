#include "keymodel.h"

#include "onnxrt.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace Netmusic::KeyModel {

namespace {

constexpr int kRate = 44100;
constexpr int kHop = 8820; // 0.2 s -> 5 frames per second
constexpr int kBins = 105;
constexpr int kBinsPerOctave = 24;
constexpr double kMinFreq = 65.0;
constexpr double kMaxSeconds = 240.0;
// The model needs at least 8 CQT frames (1.4 s); 3 s is the user-facing floor below which the DSP
// key estimator takes over (same gate as the previous key model).
constexpr double kMinSeconds = 3.0;
constexpr int kMinFrames = 8;
constexpr double kPi = 3.14159265358979323846;
constexpr double kTau = 2.0 * kPi;

// MusicalKeyCNN class order is the Camelot wheel: 1A..12A (minor, classes 0..11) then 1B..12B
// (major, classes 12..23), mapped through the training code's CAMELOT_MAPPING to tonic pitch
// classes (0 = C): class 0 = G#/Ab minor, class 12 = B major.
constexpr int kKeyTonic[24] = {8, 3, 10, 5, 0, 7, 2, 9, 4, 11, 6, 1,
                               11, 6, 1, 8, 3, 10, 5, 0, 7, 2, 9, 4};
constexpr bool kKeyMinor[24] = {true,  true,  true,  true,  true,  true,  true,  true,
                                true,  true,  true,  true,  false, false, false, false,
                                false, false, false, false, false, false, false, false};

// Radix-2 complex FFT in double precision (forward, unnormalized DFT), matching the realfft
// convention used by the reference CQT.
class DoubleFft
{
public:
    explicit DoubleFft (int n) : n_ (n), rev_ (n), cos_ (n / 2), sin_ (n / 2)
    {
        int bits = 0;
        while ((1 << bits) < n)
            ++bits;
        for (int i = 0; i < n; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                if (i & (1 << b))
                    r |= 1 << (bits - 1 - b);
            rev_[static_cast<size_t> (i)] = r;
        }
        for (int i = 0; i < n / 2; ++i)
        {
            const double a = -kTau * static_cast<double> (i) / static_cast<double> (n);
            cos_[static_cast<size_t> (i)] = std::cos (a);
            sin_[static_cast<size_t> (i)] = std::sin (a);
        }
    }

    void Forward (double* re, double* im) const
    {
        for (int i = 0; i < n_; ++i)
        {
            const int j = rev_[static_cast<size_t> (i)];
            if (j > i)
            {
                std::swap (re[i], re[j]);
                std::swap (im[i], im[j]);
            }
        }
        for (int len = 2; len <= n_; len <<= 1)
        {
            const int half = len >> 1;
            const int step = n_ / len;
            for (int i = 0; i < n_; i += len)
            {
                for (int k = 0; k < half; ++k)
                {
                    const double wr = cos_[static_cast<size_t> (k * step)];
                    const double wi = sin_[static_cast<size_t> (k * step)];
                    const int a = i + k;
                    const int b = a + half;
                    const double tr = re[b] * wr - im[b] * wi;
                    const double ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr;
                    im[b] = im[a] - ti;
                    re[a] += tr;
                    im[a] += ti;
                }
            }
        }
    }

private:
    int n_;
    std::vector<int> rev_;
    std::vector<double> cos_;
    std::vector<double> sin_;
};

// Hann window with the periodic-extended formula of the reference CQT (extended length n + 1,
// then truncated to n samples).
std::vector<double> HannWindow (size_t length)
{
    std::vector<double> window (length);
    if (length == 1)
    {
        window[0] = 1.0;
        return window;
    }
    if (length > 1)
    {
        const double denom = static_cast<double> (length);
        for (size_t i = 0; i < length; ++i)
            window[i] = 0.5 - 0.5 * std::cos (kTau * static_cast<double> (i) / denom);
    }
    return window;
}

double Sinc (double x)
{
    return x == 0.0 ? 1.0 : std::sin (kPi * x) / (kPi * x);
}

// Decimates by two with a centered 127-tap Blackman-Harris windowed sinc (cutoff at the new
// Nyquist, passband flat over every CQT band). The reference uses an FFT resampler; magnitude is
// preserved the same way, and the octave loop applies its own sqrt(2) energy scaling.
std::vector<float> DownsampleHalf (const float* in, size_t count)
{
    constexpr int kTaps = 127;
    constexpr int kCenter = kTaps / 2;
    double h[kTaps];
    double sum = 0.0;
    for (int i = 0; i < kTaps; ++i)
    {
        const double k = static_cast<double> (i - kCenter);
        const double x = static_cast<double> (i) / static_cast<double> (kTaps - 1);
        const double window = 0.35875 - 0.48829 * std::cos (kTau * x) + 0.14128 * std::cos (2.0 * kTau * x) -
                              0.01168 * std::cos (3.0 * kTau * x);
        h[i] = 0.5 * Sinc (0.5 * k) * window;
        sum += h[i];
    }
    for (int i = 0; i < kTaps; ++i)
        h[i] /= sum;

    const size_t outCount = (count + 1) / 2;
    std::vector<float> out (outCount);
    const int64_t n = static_cast<int64_t> (count);
    for (size_t m = 0; m < outCount; ++m)
    {
        const int64_t center = static_cast<int64_t> (2 * m);
        double acc = 0.0;
        for (int i = 0; i < kTaps; ++i)
        {
            const int64_t idx = center + (i - kCenter);
            if (idx >= 0 && idx < n)
                acc += h[i] * static_cast<double> (in[static_cast<size_t> (idx)]);
        }
        out[m] = static_cast<float> (acc);
    }
    return out;
}

struct Basis
{
    int rows = 0;
    int fftSize = 0;
    int spectrumBins = 0;
    std::vector<double> real; // rows * spectrumBins
    std::vector<double> imag; // rows * spectrumBins
};

// Keeps the coefficients that carry 99 % of the L1 magnitude (the reference's sparsity = 0.01).
void Sparsify (double* real, double* imag, int bins)
{
    std::vector<double> magnitudes (static_cast<size_t> (bins));
    double total = 0.0;
    for (int k = 0; k < bins; ++k)
    {
        magnitudes[static_cast<size_t> (k)] = std::hypot (real[k], imag[k]);
        total += magnitudes[static_cast<size_t> (k)];
    }
    if (! (total > std::numeric_limits<double>::min ()))
        return;
    std::sort (magnitudes.begin (), magnitudes.end ());
    const double target = total * 0.01;
    double cumulative = 0.0;
    double threshold = 0.0;
    bool found = false;
    for (double m : magnitudes)
    {
        cumulative += m;
        if (cumulative >= target)
        {
            threshold = m;
            found = true;
            break;
        }
    }
    if (! found)
        return;
    for (int k = 0; k < bins; ++k)
    {
        if (std::hypot (real[k], imag[k]) < threshold)
        {
            real[k] = 0.0;
            imag[k] = 0.0;
        }
    }
}

Basis BuildBasis (double sampleRate, const std::vector<double>& frequencies)
{
    const double ratio = std::pow (2.0, 1.0 / static_cast<double> (kBinsPerOctave));
    const double relativeBandwidth = (ratio * ratio - 1.0) / (ratio * ratio + 1.0);
    const double quality = 1.0 / relativeBandwidth;
    const size_t rowCount = frequencies.size ();

    std::vector<std::vector<double>> realFilters (rowCount);
    std::vector<std::vector<double>> imagFilters (rowCount);
    std::vector<double> lengths (rowCount);
    size_t longest = 0;
    for (size_t row = 0; row < rowCount; ++row)
    {
        const double length = quality * sampleRate / frequencies[row];
        const int64_t start = static_cast<int64_t> (std::floor (-length / 2.0));
        const int64_t end = static_cast<int64_t> (std::floor (length / 2.0));
        const size_t filterLength = static_cast<size_t> (std::max<int64_t> (0, end - start));
        lengths[row] = length;
        longest = std::max (longest, filterLength);
        const std::vector<double> window = HannWindow (filterLength);
        std::vector<double>& re = realFilters[row];
        std::vector<double>& im = imagFilters[row];
        re.resize (filterLength);
        im.resize (filterLength);
        double norm = 0.0;
        for (size_t i = 0; i < filterLength; ++i)
        {
            const double time = static_cast<double> (start + static_cast<int64_t> (i));
            const double phase = kTau * frequencies[row] * time / sampleRate;
            re[i] = std::cos (phase) * window[i];
            im[i] = std::sin (phase) * window[i];
            norm += std::hypot (re[i], im[i]);
        }
        if (! (norm > std::numeric_limits<double>::min ()))
            return {};
        for (size_t i = 0; i < filterLength; ++i)
        {
            re[i] /= norm;
            im[i] /= norm;
        }
    }

    int fftSize = 1;
    while (fftSize < static_cast<int> (longest))
        fftSize <<= 1;
    if (fftSize < 2)
        return {};
    const int spectrumBins = fftSize / 2 + 1;
    Basis basis;
    basis.rows = static_cast<int> (rowCount);
    basis.fftSize = fftSize;
    basis.spectrumBins = spectrumBins;
    basis.real.assign (rowCount * static_cast<size_t> (spectrumBins), 0.0);
    basis.imag.assign (rowCount * static_cast<size_t> (spectrumBins), 0.0);

    DoubleFft fft (fftSize);
    std::vector<double> input (static_cast<size_t> (fftSize));
    std::vector<double> re (static_cast<size_t> (fftSize));
    std::vector<double> im (static_cast<size_t> (fftSize));
    std::vector<double> realRe (static_cast<size_t> (spectrumBins));
    std::vector<double> realIm (static_cast<size_t> (spectrumBins));
    std::vector<double> imagRe (static_cast<size_t> (spectrumBins));
    std::vector<double> imagIm (static_cast<size_t> (spectrumBins));
    for (size_t row = 0; row < rowCount; ++row)
    {
        const size_t len = realFilters[row].size ();
        const size_t pad = (static_cast<size_t> (fftSize) - len) / 2;
        const double scale = lengths[row] / static_cast<double> (fftSize);

        std::fill (input.begin (), input.end (), 0.0);
        for (size_t i = 0; i < len; ++i)
            input[pad + i] = realFilters[row][i] * scale;
        std::copy (input.begin (), input.end (), re.begin ());
        std::fill (im.begin (), im.end (), 0.0);
        fft.Forward (re.data (), im.data ());
        for (int k = 0; k < spectrumBins; ++k)
        {
            realRe[static_cast<size_t> (k)] = re[static_cast<size_t> (k)];
            realIm[static_cast<size_t> (k)] = im[static_cast<size_t> (k)];
        }

        std::fill (input.begin (), input.end (), 0.0);
        for (size_t i = 0; i < len; ++i)
            input[pad + i] = imagFilters[row][i] * scale;
        std::copy (input.begin (), input.end (), re.begin ());
        std::fill (im.begin (), im.end (), 0.0);
        fft.Forward (re.data (), im.data ());
        for (int k = 0; k < spectrumBins; ++k)
        {
            imagRe[static_cast<size_t> (k)] = re[static_cast<size_t> (k)];
            imagIm[static_cast<size_t> (k)] = im[static_cast<size_t> (k)];
        }

        double* br = &basis.real[row * static_cast<size_t> (spectrumBins)];
        double* bi = &basis.imag[row * static_cast<size_t> (spectrumBins)];
        for (int k = 0; k < spectrumBins; ++k)
        {
            br[k] = realRe[static_cast<size_t> (k)] - imagIm[static_cast<size_t> (k)];
            bi[k] = realIm[static_cast<size_t> (k)] + imagRe[static_cast<size_t> (k)];
        }
        Sparsify (br, bi, spectrumBins);
    }
    return basis;
}

// Applies the filter basis to every hop-aligned frame of samples (zero-padded by half an FFT on
// both sides), returning rows * frames magnitudes. Empty with frames = 0 on cancellation.
std::vector<double> MagnitudeResponse (const float* samples, size_t sampleCount, int hop, const Basis& basis,
                                       int& frames, const std::atomic<bool>* cancel)
{
    frames = static_cast<int> (sampleCount / static_cast<size_t> (hop)) + 1;
    std::vector<double> out (static_cast<size_t> (basis.rows) * static_cast<size_t> (frames), 0.0);
    DoubleFft fft (basis.fftSize);
    std::vector<double> re (static_cast<size_t> (basis.fftSize));
    std::vector<double> im (static_cast<size_t> (basis.fftSize));
    const int padding = basis.fftSize / 2;
    const int64_t n = static_cast<int64_t> (sampleCount);
    for (int f = 0; f < frames; ++f)
    {
        if (cancel && (f & 7) == 0 && cancel->load ())
        {
            frames = 0;
            return {};
        }
        const int64_t frameStart = static_cast<int64_t> (f) * static_cast<int64_t> (hop);
        for (int offset = 0; offset < basis.fftSize; ++offset)
        {
            const int64_t idx = frameStart + offset - padding;
            re[static_cast<size_t> (offset)] =
                (idx >= 0 && idx < n) ? static_cast<double> (samples[static_cast<size_t> (idx)]) : 0.0;
            im[static_cast<size_t> (offset)] = 0.0;
        }
        fft.Forward (re.data (), im.data ());
        for (int row = 0; row < basis.rows; ++row)
        {
            const double* br = &basis.real[static_cast<size_t> (row) * static_cast<size_t> (basis.spectrumBins)];
            const double* bi = &basis.imag[static_cast<size_t> (row) * static_cast<size_t> (basis.spectrumBins)];
            double sr = 0.0;
            double si = 0.0;
            for (int k = 0; k < basis.spectrumBins; ++k)
            {
                sr += br[k] * re[static_cast<size_t> (k)] - bi[k] * im[static_cast<size_t> (k)];
                si += br[k] * im[static_cast<size_t> (k)] + bi[k] * re[static_cast<size_t> (k)];
            }
            out[static_cast<size_t> (row) * static_cast<size_t> (frames) + static_cast<size_t> (f)] =
                std::hypot (sr, si);
        }
    }
    return out;
}

// Multi-rate CQT matching librosa.cqt(sr=44100, hop_length=8820, n_bins=105,
// bins_per_octave=24, fmin=65): high octaves at the full rate, each lower octave after a 2x
// decimation with half the hop.
bool ComputeCqtMagnitude (const float* mono, size_t sampleCount, std::vector<double>& magnitude, int& frames,
                          const std::atomic<bool>* cancel)
{
    frames = 0;
    std::vector<double> frequencies (static_cast<size_t> (kBins));
    for (int bin = 0; bin < kBins; ++bin)
        frequencies[static_cast<size_t> (bin)] =
            kMinFreq * std::pow (2.0, static_cast<double> (bin) / static_cast<double> (kBinsPerOctave));

    const double ratio = std::pow (2.0, 1.0 / static_cast<double> (kBinsPerOctave));
    const double relativeBandwidth = (ratio * ratio - 1.0) / (ratio * ratio + 1.0);
    const double quality = 1.0 / relativeBandwidth;
    std::vector<double> lengthsFull (static_cast<size_t> (kBins));
    for (int bin = 0; bin < kBins; ++bin)
        lengthsFull[static_cast<size_t> (bin)] =
            quality * static_cast<double> (kRate) / frequencies[static_cast<size_t> (bin)];

    // With these constants the highest filter cutoff stays below 1/16 of the 22.05 kHz Nyquist, so
    // the reference's initial downsample_count is 0 and the octave loop starts at the full rate.
    const int octaveCount = (kBins + kBinsPerOctave - 1) / kBinsPerOctave;
    std::vector<std::vector<double>> responses;
    std::vector<int> responseBins;
    std::vector<int> responseFrames;
    responses.reserve (static_cast<size_t> (octaveCount));
    responseBins.reserve (static_cast<size_t> (octaveCount));
    responseFrames.reserve (static_cast<size_t> (octaveCount));

    const float* signal = mono;
    size_t signalCount = sampleCount;
    double currentRate = static_cast<double> (kRate);
    int hop = kHop;
    std::vector<float> downsampled;
    for (int octave = 0; octave < octaveCount; ++octave)
    {
        if (cancel && cancel->load ())
            return false;
        const int binStart = std::max (0, kBins - (octave + 1) * kBinsPerOctave);
        const int binEnd = std::max (0, kBins - octave * kBinsPerOctave);
        const int octaveBins = binEnd - binStart;
        if (octaveBins <= 0)
            continue;
        const std::vector<double> octaveFrequencies (frequencies.begin () + binStart, frequencies.begin () + binEnd);
        Basis basis = BuildBasis (currentRate, octaveFrequencies);
        if (basis.rows != octaveBins || basis.fftSize < 2)
            return false;
        const double rateScale = std::sqrt (static_cast<double> (kRate) / currentRate);
        for (double& value : basis.real)
            value *= rateScale;
        for (double& value : basis.imag)
            value *= rateScale;

        int responseFrameCount = 0;
        std::vector<double> response = MagnitudeResponse (signal, signalCount, hop, basis, responseFrameCount, cancel);
        if (response.empty ())
        {
            if (cancel && cancel->load ())
                return false;
            return false;
        }
        responses.push_back (std::move (response));
        responseBins.push_back (octaveBins);
        responseFrames.push_back (responseFrameCount);

        if (octave < octaveCount - 1 && (hop % 2) == 0)
        {
            downsampled = DownsampleHalf (signal, signalCount);
            const double energyScale = std::sqrt (2.0);
            for (float& sample : downsampled)
                sample = static_cast<float> (static_cast<double> (sample) * energyScale);
            signal = downsampled.data ();
            signalCount = downsampled.size ();
            currentRate /= 2.0;
            hop /= 2;
        }
    }
    if (responses.empty ())
        return false;

    int frameCount = responseFrames[0];
    for (int count : responseFrames)
        frameCount = std::min (frameCount, count);
    if (frameCount <= 0)
        return false;

    // Stack octaves lowest frequency first (responses were produced high frequency first).
    std::vector<double> stacked (static_cast<size_t> (kBins) * static_cast<size_t> (frameCount), 0.0);
    int rowOffset = 0;
    for (int i = static_cast<int> (responses.size ()) - 1; i >= 0; --i)
    {
        const int rows = responseBins[static_cast<size_t> (i)];
        const int cols = responseFrames[static_cast<size_t> (i)];
        const int copyBins = std::min (rows, kBins - rowOffset);
        for (int row = 0; row < copyBins; ++row)
        {
            for (int t = 0; t < frameCount; ++t)
            {
                stacked[static_cast<size_t> (rowOffset + row) * static_cast<size_t> (frameCount) +
                        static_cast<size_t> (t)] =
                    responses[static_cast<size_t> (i)][static_cast<size_t> (row) * static_cast<size_t> (cols) +
                                                        static_cast<size_t> (t)];
            }
        }
        rowOffset += copyBins;
    }
    if (rowOffset != kBins)
        return false;

    for (int bin = 0; bin < kBins; ++bin)
    {
        const double scale = 1.0 / std::sqrt (lengthsFull[static_cast<size_t> (bin)]);
        for (int t = 0; t < frameCount; ++t)
        {
            stacked[static_cast<size_t> (bin) * static_cast<size_t> (frameCount) + static_cast<size_t> (t)] *= scale;
        }
    }
    magnitude = std::move (stacked);
    frames = frameCount;
    return true;
}

} // namespace

std::vector<float> ComputeLogCqt (const float* mono, size_t sampleCount, int& frames,
                                  const std::atomic<bool>* cancel)
{
    frames = 0;
    if (! mono || sampleCount == 0)
        return {};
    const size_t n = std::min (sampleCount, static_cast<size_t> (kMaxSeconds * kRate));
    std::vector<double> magnitude;
    int cqtFrames = 0;
    if (! ComputeCqtMagnitude (mono, n, magnitude, cqtFrames, cancel))
        return {};
    if (cqtFrames < kMinFrames)
        return {};
    std::vector<float> out (magnitude.size ());
    for (size_t i = 0; i < magnitude.size (); ++i)
        out[i] = static_cast<float> (std::log1p (magnitude[i]));
    frames = cqtFrames;
    return out;
}

bool EstimateKey (const std::vector<float>& mono, int sampleRate, int& tonic, bool& minor,
                  std::wstring& error, const std::atomic<bool>* cancel)
{
    if (sampleRate != kRate)
    {
        error = L"仅支持 44100 Hz 单声道";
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

    int frames = 0;
    const std::vector<float> cqt = ComputeLogCqt (mono.data (), mono.size (), frames, cancel);
    if (cancel && cancel->load ())
    {
        error = L"已取消";
        return false;
    }
    if (cqt.empty () || frames < kMinFrames)
    {
        error = L"音频过短";
        return false;
    }

    const std::wstring modelPath = Onnx::FindModel (L"keynet.onnx");
    if (modelPath.empty ())
    {
        error = L"keynet.onnx 未找到";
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

    const int64_t shape[4] = {1, 1, kBins, static_cast<int64_t> (frames)};
    const std::vector<std::vector<int64_t>> expected = {{1, 24}};
    std::vector<std::vector<float>> outputs;
    std::vector<std::vector<int64_t>> shapes;
    if (! session.Run ("spectrogram", cqt.data (), shape, 4, expected, outputs, shapes, error, cancel))
        return false;
    if (outputs.size () != 1 || outputs[0].size () != 24)
    {
        error = L"MusicalKeyCNN 输出尺寸异常";
        return false;
    }
    for (size_t i = 0; i < 24; ++i)
    {
        if (! std::isfinite (outputs[0][i]))
        {
            error = L"MusicalKeyCNN 输出包含非有限值";
            return false;
        }
    }
    size_t best = 0;
    for (size_t i = 1; i < 24; ++i)
    {
        if (outputs[0][i] > outputs[0][best])
            best = i;
    }
    tonic = kKeyTonic[best];
    minor = kKeyMinor[best];
    return true;
}

} // namespace Netmusic::KeyModel
