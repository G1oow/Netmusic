#include "keymodel.h"

#include "onnxrt.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace Netmusic::KeyModel {

namespace {

constexpr int kRate = 22050;       // drone-v2 input rate (44100 Hz input is decimated by two)
constexpr int kInputRate = 44100;
constexpr int kFftSize = 32768;
constexpr int kHop = 4096;
constexpr int kBins = 208;         // full CQT row count
constexpr int kOutBins = 192;      // model consumes rows 8..199
constexpr int kRowStart = 8;
constexpr int kBinsPerOctave = 24;
constexpr int kClasses = 24;
constexpr double kMinFreqBase = 16.351597933828117;
constexpr double kMaxSeconds = 240.0;
// drone-v2 needs at least 8 CQT frames; 3 s is the user-facing floor below which the DSP key
// estimator takes over (same gate as the previous key model).
constexpr double kMinSeconds = 3.0;
constexpr int kMinFrames = 8;
constexpr double kPi = 3.14159265358979323846;
constexpr double kTau = 2.0 * kPi;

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

double Sinc (double x)
{
    return x == 0.0 ? 1.0 : std::sin (kPi * x) / (kPi * x);
}

// Decimates by two with a centered 127-tap Blackman-Harris windowed sinc (cutoff at the new
// Nyquist), used to turn decoded 44100 Hz PCM into the 22050 Hz model input.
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

// Sparse spectral basis of the drone-v2 CQT: one row per output bin (rows 8..199 of the 208-bin
// transform), each holding only the FFT bins that survive the 1 % L1 quantile sparsity.
struct SparseRow
{
    std::vector<int> k;
    std::vector<double> re;
    std::vector<double> im;
};

struct SparseBasis
{
    std::vector<SparseRow> rows;
    int fftSize = 0;
    int spectrumBins = 0;
};

// Matches the reference wavelet construction: analytic Morlet-like filter of length
// ilen = (1/alpha) * sr / f with a Hann window, L1-normalised, centred in the FFT frame, scaled by
// ilen / n_fft, then sparsified to the coefficients that carry 99 % of the L1 magnitude and scaled
// by 1 / sqrt(ilen).
SparseBasis BuildBasis ()
{
    SparseBasis basis;
    basis.fftSize = kFftSize;
    basis.spectrumBins = kFftSize / 2 + 1;
    const int spectrumBins = basis.spectrumBins;

    const double ratio = std::pow (2.0, 1.0 / static_cast<double> (kBinsPerOctave));
    const double relativeBandwidth = (ratio * ratio - 1.0) / (ratio * ratio + 1.0);
    const double quality = 1.0 / relativeBandwidth;
    const double minFreq = kMinFreqBase * std::pow (2.0, 8.0 / 12.0);

    basis.rows.resize (kOutBins);
    DoubleFft fft (kFftSize);
    std::vector<double> input (static_cast<size_t> (kFftSize));
    std::vector<double> re (static_cast<size_t> (kFftSize));
    std::vector<double> im (static_cast<size_t> (kFftSize));
    std::vector<double> mags (static_cast<size_t> (spectrumBins));
    std::vector<double> sortedMags (static_cast<size_t> (spectrumBins));

    for (int outRow = 0; outRow < kOutBins; ++outRow)
    {
        const int bin = outRow + kRowStart;
        const double freq = minFreq * std::pow (2.0, static_cast<double> (bin) / static_cast<double> (kBinsPerOctave));
        const double ilen = quality * static_cast<double> (kRate) / freq;
        const double startF = std::floor (-ilen / 2.0);
        const double stopF = std::floor (ilen / 2.0);
        const int filterLen = static_cast<int> (std::lround (stopF - startF));
        if (filterLen <= 0 || filterLen > kFftSize)
            return {};

        std::vector<double> win (static_cast<size_t> (filterLen));
        std::vector<double> fr (static_cast<size_t> (filterLen));
        std::vector<double> fi (static_cast<size_t> (filterLen));
        double l1 = 0.0;
        for (int i = 0; i < filterLen; ++i)
        {
            const double n = static_cast<double> (i);
            const double time = startF + n;
            const double theta = kTau * freq * time / static_cast<double> (kRate);
            const double w = 0.5 - 0.5 * std::cos (kTau * n / static_cast<double> (filterLen));
            win[static_cast<size_t> (i)] = w;
            fr[static_cast<size_t> (i)] = std::cos (theta) * w;
            fi[static_cast<size_t> (i)] = std::sin (theta) * w;
            l1 += std::hypot (fr[static_cast<size_t> (i)], fi[static_cast<size_t> (i)]);
        }
        if (! (l1 > std::numeric_limits<double>::min ()))
            return {};

        std::fill (input.begin (), input.end (), 0.0);
        const int lpad = (kFftSize - filterLen) / 2;
        const double scale = ilen / static_cast<double> (kFftSize) / l1;
        for (int i = 0; i < filterLen; ++i)
            input[static_cast<size_t> (lpad + i)] = fr[static_cast<size_t> (i)] * scale;
        std::copy (input.begin (), input.end (), re.begin ());
        std::fill (im.begin (), im.end (), 0.0);
        fft.Forward (re.data (), im.data ());
        std::vector<double> specRe (re.begin (), re.begin () + spectrumBins);
        std::vector<double> specIm (im.begin (), im.begin () + spectrumBins);

        std::fill (input.begin (), input.end (), 0.0);
        for (int i = 0; i < filterLen; ++i)
            input[static_cast<size_t> (lpad + i)] = fi[static_cast<size_t> (i)] * scale;
        std::copy (input.begin (), input.end (), re.begin ());
        std::fill (im.begin (), im.end (), 0.0);
        fft.Forward (re.data (), im.data ());
        // The complex wavelet is (real filter) + i (imag filter): its spectrum is the sum of the two
        // transforms weighted by 1 and i.
        for (int k = 0; k < spectrumBins; ++k)
        {
            const double rr = specRe[static_cast<size_t> (k)];
            const double ri = specIm[static_cast<size_t> (k)];
            const double ir = re[static_cast<size_t> (k)];
            const double ii = im[static_cast<size_t> (k)];
            specRe[static_cast<size_t> (k)] = rr - ii;
            specIm[static_cast<size_t> (k)] = ri + ir;
        }

        double total = 0.0;
        for (int k = 0; k < spectrumBins; ++k)
        {
            const double m = std::hypot (specRe[static_cast<size_t> (k)], specIm[static_cast<size_t> (k)]);
            mags[static_cast<size_t> (k)] = m;
            total += m;
        }
        if (! (total > std::numeric_limits<double>::min ()))
            return {};
        sortedMags = mags;
        std::sort (sortedMags.begin (), sortedMags.end ());
        const double target = total * 0.01;
        double cumulative = 0.0;
        double threshold = 0.0;
        bool found = false;
        for (double m : sortedMags)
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
            return {};
        const double postScale = 1.0 / std::sqrt (ilen);
        SparseRow& row = basis.rows[static_cast<size_t> (outRow)];
        for (int k = 0; k < spectrumBins; ++k)
        {
            if (mags[static_cast<size_t> (k)] < threshold)
                continue;
            row.k.push_back (k);
            row.re.push_back (specRe[static_cast<size_t> (k)] * postScale);
            row.im.push_back (specIm[static_cast<size_t> (k)] * postScale);
        }
        if (row.k.empty ())
            return {};
    }
    return basis;
}

const SparseBasis& Basis ()
{
    static const SparseBasis basis = BuildBasis ();
    return basis;
}

// Single-rate CQT of 22050 Hz PCM: centred 32768-sample frames every 4096 samples (constant
// padding), sparse filter bank projection, log1p magnitude of rows 8..199 -> 192 x T (row-major).
std::vector<float> ComputeLogCqtAtRate (const float* mono, size_t sampleCount, int& frames,
                                        const std::atomic<bool>* cancel)
{
    frames = 0;
    if (! mono || sampleCount == 0)
        return {};
    const size_t n = std::min (sampleCount, static_cast<size_t> (kMaxSeconds * kRate));
    const int frameCount = static_cast<int> (n / static_cast<size_t> (kHop)) + 1;
    if (frameCount < kMinFrames)
        return {};
    const SparseBasis& basis = Basis ();
    if (static_cast<int> (basis.rows.size ()) != kOutBins || basis.fftSize != kFftSize)
        return {};

    const int spectrumBins = basis.spectrumBins;
    DoubleFft fft (kFftSize);
    std::vector<double> re (static_cast<size_t> (kFftSize));
    std::vector<double> im (static_cast<size_t> (kFftSize));
    std::vector<float> out (static_cast<size_t> (kOutBins) * static_cast<size_t> (frameCount));
    const int64_t total = static_cast<int64_t> (n);
    const int padding = kFftSize / 2;

    for (int t = 0; t < frameCount; ++t)
    {
        if (cancel && (t & 7) == 0 && cancel->load ())
        {
            frames = 0;
            return {};
        }
        const int64_t start = static_cast<int64_t> (t) * static_cast<int64_t> (kHop) - padding;
        std::fill (re.begin (), re.end (), 0.0);
        std::fill (im.begin (), im.end (), 0.0);
        const int64_t lo = std::max<int64_t> (0, start);
        const int64_t hi = std::min<int64_t> (total, start + kFftSize);
        for (int64_t idx = lo; idx < hi; ++idx)
            re[static_cast<size_t> (idx - start)] = static_cast<double> (mono[static_cast<size_t> (idx)]);
        fft.Forward (re.data (), im.data ());

        for (int outRow = 0; outRow < kOutBins; ++outRow)
        {
            const SparseRow& row = basis.rows[static_cast<size_t> (outRow)];
            const size_t count = row.k.size ();
            const int* ks = row.k.data ();
            const double* br = row.re.data ();
            const double* bi = row.im.data ();
            double sr = 0.0;
            double si = 0.0;
            for (size_t e = 0; e < count; ++e)
            {
                const int k = ks[e];
                const double dr = re[static_cast<size_t> (k)];
                const double di = im[static_cast<size_t> (k)];
                sr += br[e] * dr - bi[e] * di;
                si += br[e] * di + bi[e] * dr;
            }
            out[static_cast<size_t> (outRow) * static_cast<size_t> (frameCount) + static_cast<size_t> (t)] =
                static_cast<float> (std::log1p (std::hypot (sr, si)));
        }
    }
    (void) spectrumBins;
    frames = frameCount;
    return out;
}

} // namespace

std::vector<float> ComputeLogCqt (const float* mono, size_t sampleCount, int sampleRate, int& frames,
                                  const std::atomic<bool>* cancel)
{
    frames = 0;
    if (! mono || sampleCount == 0)
        return {};
    if (sampleRate == kRate)
        return ComputeLogCqtAtRate (mono, sampleCount, frames, cancel);
    if (sampleRate == kInputRate)
    {
        const size_t n = std::min (sampleCount, static_cast<size_t> (kMaxSeconds * kRate * 2));
        std::vector<float> half = DownsampleHalf (mono, n);
        return ComputeLogCqtAtRate (half.data (), half.size (), frames, cancel);
    }
    return {};
}

bool EstimateKey (const std::vector<float>& mono, int sampleRate, int& tonic, bool& minor,
                  std::wstring& error, const std::atomic<bool>* cancel)
{
    if (sampleRate != kRate && sampleRate != kInputRate)
    {
        error = L"仅支持 22050/44100 Hz 单声道";
        return false;
    }
    const size_t minInput = static_cast<size_t> (static_cast<double> (sampleRate) * kMinSeconds);
    if (mono.size () < minInput)
    {
        error = L"音频过短";
        return false;
    }
    const size_t maxInput = static_cast<size_t> (static_cast<double> (sampleRate) * kMaxSeconds);
    const size_t n = std::min (mono.size (), maxInput);
    float peak = 0.f;
    for (size_t i = 0; i < n; ++i)
        peak = std::max (peak, std::fabs (mono[i]));
    if (peak <= 1e-6f)
    {
        error = L"音频过于安静";
        return false;
    }

    int frames = 0;
    const std::vector<float> cqt = ComputeLogCqt (mono.data (), n, sampleRate, frames, cancel);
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

    const std::wstring modelPath = Onnx::FindModel (L"drone-v2.onnx");
    if (modelPath.empty ())
    {
        error = L"drone-v2.onnx 未找到";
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

    const int64_t shape[3] = {1, kOutBins, static_cast<int64_t> (frames)};
    const std::vector<std::vector<int64_t>> expected = {{1, kClasses}};
    std::vector<std::vector<float>> outputs;
    std::vector<std::vector<int64_t>> shapes;
    if (! session.Run ("features", cqt.data (), shape, 3, expected, outputs, shapes, error, cancel))
        return false;
    if (outputs.size () != 1 || outputs[0].size () != kClasses)
    {
        error = L"drone-v2 输出尺寸异常";
        return false;
    }
    for (size_t i = 0; i < kClasses; ++i)
    {
        if (! std::isfinite (outputs[0][i]))
        {
            error = L"drone-v2 输出包含非有限值";
            return false;
        }
    }
    size_t best = 0;
    for (size_t i = 1; i < kClasses; ++i)
    {
        if (outputs[0][i] > outputs[0][best])
            best = i;
    }
    // drone class order: class = tonic * 2 + minor (C major, C minor, C# major, ...).
    tonic = static_cast<int> (best / 2);
    minor = (best % 2) == 1;
    return true;
}

} // namespace Netmusic::KeyModel
