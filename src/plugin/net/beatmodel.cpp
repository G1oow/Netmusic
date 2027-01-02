#include "beatmodel.h"

#include "onnxrt.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace Netmusic::BeatModel {

namespace {

constexpr int kRate = 22050;
constexpr int kFftSize = 1024;
constexpr int kHop = 441;
constexpr int kMels = 128;
constexpr double kFmin = 30.0;
constexpr double kFmax = 11000.0;
constexpr int kFps = kRate / kHop; // 50 frames per second
constexpr int kChunk = 1500;       // frames per model call (30 s)
constexpr int kBorder = 6;         // frames discarded on both sides of each chunk
constexpr double kLogMultiplier = 1000.0;
constexpr double kPi = 3.14159265358979323846;
constexpr double kMaxSeconds = 240.0; // a representative excerpt is enough for tempo
constexpr int kMinFrames = 50;

// In-place radix-2 FFT with precomputed bit-reversal and twiddles.
class Fft
{
public:
    explicit Fft (int n) : n_ (n), rev_ (n), cos_ (n / 2), sin_ (n / 2)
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
            rev_[i] = r;
        }
        for (int i = 0; i < n / 2; ++i)
        {
            const double a = -2.0 * kPi * i / n;
            cos_[i] = static_cast<float> (std::cos (a));
            sin_[i] = static_cast<float> (std::sin (a));
        }
    }

    void Forward (float* re, float* im) const
    {
        for (int i = 0; i < n_; ++i)
        {
            const int j = rev_[i];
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
                    const float wr = cos_[k * step];
                    const float wi = sin_[k * step];
                    const int a = i + k;
                    const int b = a + half;
                    const float tr = re[b] * wr - im[b] * wi;
                    const float ti = re[b] * wi + im[b] * wr;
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
    std::vector<float> cos_;
    std::vector<float> sin_;
};

// Slaney mel scale, matching torchaudio's default for Beat This!.
double HzToMel (double hz)
{
    const double fSp = 200.0 / 3.0;
    const double minLogHz = 1000.0;
    const double minLogMel = minLogHz / fSp;
    const double logStep = std::log (6.4) / 27.0;
    if (hz >= minLogHz)
        return minLogMel + std::log (hz / minLogHz) / logStep;
    return hz / fSp;
}

double MelToHz (double mel)
{
    const double fSp = 200.0 / 3.0;
    const double minLogHz = 1000.0;
    const double minLogMel = minLogHz / fSp;
    const double logStep = std::log (6.4) / 27.0;
    if (mel >= minLogMel)
        return minLogHz * std::exp (logStep * (mel - minLogMel));
    return fSp * mel;
}

// (kFftSize / 2 + 1) x kMels triangular filters, row-major by bin. torchaudio's MelSpectrogram
// defaults to norm=None (no Slaney area normalization), which is what Beat This! was trained on.
std::vector<float> BuildMelFilters ()
{
    const int bins = kFftSize / 2 + 1;
    std::vector<double> freqs (static_cast<size_t> (bins));
    for (int i = 0; i < bins; ++i)
        freqs[static_cast<size_t> (i)] = 0.5 * kRate * i / (bins - 1);

    const double melMin = HzToMel (kFmin);
    const double melMax = HzToMel (kFmax);
    std::vector<double> points (kMels + 2);
    for (int i = 0; i < kMels + 2; ++i)
        points[static_cast<size_t> (i)] = MelToHz (melMin + (melMax - melMin) * i / (kMels + 1));

    std::vector<float> filters (static_cast<size_t> (bins) * kMels, 0.f);
    for (int k = 0; k < bins; ++k)
    {
        const double f = freqs[static_cast<size_t> (k)];
        for (int m = 0; m < kMels; ++m)
        {
            const double left = points[static_cast<size_t> (m)];
            const double center = points[static_cast<size_t> (m) + 1];
            const double right = points[static_cast<size_t> (m) + 2];
            double weight = 0.0;
            if (f > left && f <= center)
                weight = (f - left) / (center - left);
            else if (f > center && f < right)
                weight = (right - f) / (right - center);
            filters[static_cast<size_t> (k) * kMels + m] = static_cast<float> (weight);
        }
    }
    return filters;
}

const std::vector<float>& MelFilters ()
{
    static const std::vector<float> filters = BuildMelFilters ();
    return filters;
}

// Minimal peak picking of the Beat This! postprocessor: local maxima over +/-3 frames with a
// positive logit, then adjacent peaks merged by their running mean.
std::vector<double> PickPeaks (const std::vector<float>& logits)
{
    const int n = static_cast<int> (logits.size ());
    std::vector<int> peaks;
    for (int i = 0; i < n; ++i)
    {
        const float value = logits[static_cast<size_t> (i)];
        if (! (value > 0.f))
            continue;
        float localMax = value;
        for (int k = std::max (0, i - 3); k <= std::min (n - 1, i + 3); ++k)
            localMax = std::max (localMax, logits[static_cast<size_t> (k)]);
        if (localMax == value)
            peaks.push_back (i);
    }

    std::vector<double> merged;
    if (peaks.empty ())
        return merged;
    double current = static_cast<double> (peaks[0]);
    int count = 1;
    for (size_t i = 1; i < peaks.size (); ++i)
    {
        const double next = static_cast<double> (peaks[i]);
        if (next - current <= 1.0)
        {
            ++count;
            current += (next - current) / count;
        }
        else
        {
            merged.push_back (current);
            current = next;
            count = 1;
        }
    }
    merged.push_back (current);
    return merged;
}

// Normalized autocorrelation of the positive beat activation at a fractional lag; the shifted
// signal is linearly interpolated between frames. Returns 0 when either energy is zero.
double ActivationCorr (const std::vector<double>& act, double lag)
{
    const int n = static_cast<int> (act.size ());
    const int li = static_cast<int> (std::floor (lag));
    const double fr = lag - static_cast<double> (li);
    const int m = n - li - 1;
    if (m <= 0)
        return 0.0;
    const double* a = act.data ();
    double dot = 0.0, e1 = 0.0, e2 = 0.0;
    for (int t = 0; t < m; ++t)
    {
        const double x = a[t];
        const double y = a[t + li] * (1.0 - fr) + a[t + li + 1] * fr;
        dot += x * y;
        e1 += x * x;
        e2 += y * y;
    }
    if (e1 <= 0.0 || e2 <= 0.0)
        return 0.0;
    return dot / std::sqrt (e1 * e2);
}

// Period score: the 2x-lag term keeps the search on the beat period instead of a half-beat.
double PeriodScore (const std::vector<double>& act, double lag)
{
    return ActivationCorr (act, lag) + 0.25 * ActivationCorr (act, 2.0 * lag);
}

// Robust beat period estimation, replacing the global OLS as the primary estimate. The global OLS
// treats every picked peak as the next whole beat, so passages where the model emits extra
// half-beat peaks (dense hi-hats, syncopation) corrupt the beat index and shrink the fitted
// period (92 BPM music was reported as 105.4 BPM). Instead:
//   1. the autocorrelation of the positive beat activation gives a coarse period p0 (coarse lag
//      sweep followed by a fine sweep around the winner, both with a 2x-lag term);
//   2. every picked peak votes for a beat phase: the candidate phase with the most peaks within
//      2.2 frames of the grid wins (ties broken by the smaller inlier residual sum);
//   3. four rounds of inner-point least squares on (beat index, frame) with a fixed 2.2-frame
//      tolerance refine phase and period while ignoring the off-grid half-beat peaks.
// Returns 0 when no valid period could be fitted, so the caller falls back to the global OLS.
double RefineBeatPeriod (const std::vector<float>& beatLogits, const std::vector<double>& peaks,
                         const std::atomic<bool>* cancel)
{
    constexpr double kActivationThreshold = 0.3;
    constexpr double kCoarseMin = 14.0;
    constexpr double kCoarseMax = 46.0;
    constexpr double kCoarseStep = 0.25;
    constexpr double kFineRadius = 0.3;
    constexpr double kFineStep = 0.01;
    constexpr double kTolerance = 2.2;
    constexpr int kIterations = 4;

    if (peaks.size () < 4 || beatLogits.empty ())
        return 0.0;
    std::vector<double> act (beatLogits.size ());
    double actEnergy = 0.0;
    for (size_t i = 0; i < beatLogits.size (); ++i)
    {
        act[i] = std::max (static_cast<double> (beatLogits[i]) - kActivationThreshold, 0.0);
        actEnergy += act[i];
    }
    if (! (actEnergy > 0.0) || ! std::isfinite (actEnergy))
        return 0.0;

    double center = kCoarseMin;
    double bestScore = -1e300;
    const int coarseCount = static_cast<int> ((kCoarseMax - kCoarseMin) / kCoarseStep + 0.5) + 1;
    for (int i = 0; i < coarseCount; ++i)
    {
        if (cancel && (i & 15) == 0 && cancel->load ())
            return 0.0;
        const double lag = kCoarseMin + kCoarseStep * i;
        const double score = PeriodScore (act, lag);
        if (score > bestScore)
        {
            bestScore = score;
            center = lag;
        }
    }

    if (! (bestScore > 0.0) || ! std::isfinite (bestScore))
        return 0.0;

    double p0 = center;
    bestScore = -1e300;
    const double fineStart = std::max (10.0, center - kFineRadius);
    const double fineStop = center + kFineRadius;
    const int fineCount = static_cast<int> (std::floor ((fineStop - fineStart) / kFineStep + 1e-9)) + 1;
    for (int i = 0; i < fineCount; ++i)
    {
        if (cancel && (i & 15) == 0 && cancel->load ())
            return 0.0;
        const double lag = fineStart + kFineStep * i;
        const double score = PeriodScore (act, lag);
        if (score > bestScore)
        {
            bestScore = score;
            p0 = lag;
        }
    }
    if (! (p0 > 0.0) || ! std::isfinite (p0))
        return 0.0;

    long long bestCount = -1;
    double bestResidualSum = 1e30;
    double phi = 0.0;
    for (size_t i = 0; i < peaks.size (); ++i)
    {
        const double cand = std::fmod (peaks[i], p0);
        long long cnt = 0;
        double rs = 0.0;
        for (size_t j = 0; j < peaks.size (); ++j)
        {
            const double k = std::floor ((peaks[j] - cand) / p0 + 0.5);
            const double res = std::fabs (peaks[j] - (cand + k * p0));
            if (res <= kTolerance)
            {
                ++cnt;
                rs += res;
            }
        }
        if (cnt == 0)
            rs = 1e30;
        if (cnt > bestCount || (cnt == bestCount && rs < bestResidualSum))
        {
            bestCount = cnt;
            phi = cand;
            bestResidualSum = rs;
        }
    }

    double slope = p0;
    bool fitted = false;
    std::vector<double> kIn;
    std::vector<double> yIn;
    for (int iter = 0; iter < kIterations; ++iter)
    {
        if (cancel && cancel->load ())
            return 0.0;
        kIn.clear ();
        yIn.clear ();
        for (size_t j = 0; j < peaks.size (); ++j)
        {
            const double y = peaks[j];
            const double k = std::floor ((y - phi) / slope + 0.5);
            if (std::fabs (y - (phi + k * slope)) <= kTolerance)
            {
                kIn.push_back (k);
                yIn.push_back (y);
            }
        }
        if (kIn.size () < 4)
            break;
        double sumK = 0.0, sumY = 0.0;
        for (size_t i = 0; i < kIn.size (); ++i)
        {
            sumK += kIn[i];
            sumY += yIn[i];
        }
        const double km = sumK / static_cast<double> (kIn.size ());
        const double ym = sumY / static_cast<double> (kIn.size ());
        double den = 0.0, num = 0.0;
        for (size_t i = 0; i < kIn.size (); ++i)
        {
            const double dk = kIn[i] - km;
            den += dk * dk;
            num += dk * (yIn[i] - ym);
        }
        if (den <= 0.0)
            break;
        const double newSlope = num / den;
        const double newPhi = ym - newSlope * km;
        if (! (newSlope > 0.0) || ! std::isfinite (newSlope) || ! std::isfinite (newPhi))
            break;
        phi = newPhi;
        slope = newSlope;
        fitted = true;
    }
    if (! fitted || ! (slope > 0.0) || ! std::isfinite (slope))
        return 0.0;
    return slope;
}
bool RunModel (const std::vector<float>& mel, int frames, std::vector<float>& beatLogits,
               std::vector<float>& downLogits, std::wstring& error, const std::atomic<bool>* cancel)
{
    const std::wstring modelPath = Onnx::FindModel (L"beat_this_small0.onnx");
    if (modelPath.empty ())
    {
        error = L"beat_this_small0.onnx 未找到";
        return false;
    }
    Onnx::Session session;
    if (! session.Load (modelPath, error))
        return false;

    beatLogits.assign (static_cast<size_t> (frames), -1000.f);
    downLogits.assign (static_cast<size_t> (frames), -1000.f);

    // Same chunking as the reference implementation: 1500-frame chunks, 6-frame border,
    // first/last chunk padded so every call sees a full window.
    std::vector<int> starts;
    for (int s = -kBorder; s < frames - kBorder; s += kChunk - 2 * kBorder)
        starts.push_back (s);
    if (starts.empty ())
        starts.push_back (-kBorder);
    if (frames > kChunk - 2 * kBorder)
        starts.back () = frames - (kChunk - kBorder);

    std::vector<float> chunk;
    std::vector<std::vector<float>> outputs;
    std::vector<std::vector<int64_t>> shapes;
    std::vector<std::vector<int64_t>> expected (2);
    for (int si = static_cast<int> (starts.size ()) - 1; si >= 0; --si)
    {
        if (cancel && cancel->load ())
        {
            error = L"已取消";
            return false;
        }
        const int start = starts[static_cast<size_t> (si)];
        const int lo = std::max (start, 0);
        const int hi = std::min (start + kChunk, frames);
        const int left = std::max (0, -start);
        const int right = std::max (0, std::min (kBorder, start + kChunk - frames));
        const int chunkFrames = left + std::max (0, hi - lo) + right;
        chunk.assign (static_cast<size_t> (chunkFrames) * kMels, 0.f);
        if (hi > lo)
            std::memcpy (&chunk[static_cast<size_t> (left) * kMels], &mel[static_cast<size_t> (lo) * kMels],
                         static_cast<size_t> (hi - lo) * kMels * sizeof (float));

        const int64_t shape[3] = {1, chunkFrames, kMels};
        expected[0] = {1, static_cast<int64_t> (chunkFrames)};
        expected[1] = {1, static_cast<int64_t> (chunkFrames)};
        if (! session.Run ("mel", chunk.data (), shape, 3, expected, outputs, shapes, error, cancel))
            return false;
        if (outputs.size () < 2 || outputs[0].size () != static_cast<size_t> (chunkFrames) ||
            outputs[1].size () != static_cast<size_t> (chunkFrames))
        {
            error = L"Beat This 输出尺寸异常";
            return false;
        }
        for (int i = kBorder; i < chunkFrames - kBorder; ++i)
        {
            const int index = start + i;
            if (index >= 0 && index < frames)
            {
                beatLogits[static_cast<size_t> (index)] = outputs[0][static_cast<size_t> (i)];
                downLogits[static_cast<size_t> (index)] = outputs[1][static_cast<size_t> (i)];
            }
        }
    }
    return true;
}

} // namespace

std::vector<float> ComputeLogMel (const float* mono, size_t sampleCount, int& frames,
                                  const std::atomic<bool>* cancel)
{
    frames = 0;
    const int pad = kFftSize / 2;
    if (! mono || sampleCount <= static_cast<size_t> (pad))
        return {};
    const size_t n = std::min (sampleCount, static_cast<size_t> (kMaxSeconds * kRate));

    // torchaudio pads with mode='reflect' on both sides before the centered STFT.
    std::vector<float> padded (n + 2 * static_cast<size_t> (pad));
    for (int i = 0; i < pad; ++i)
        padded[static_cast<size_t> (i)] = mono[static_cast<size_t> (pad - i)];
    std::memcpy (&padded[static_cast<size_t> (pad)], mono, n * sizeof (float));
    for (int i = 0; i < pad; ++i)
        padded[static_cast<size_t> (pad) + n + static_cast<size_t> (i)] = mono[n - 2 - static_cast<size_t> (i)];

    frames = static_cast<int> (n / kHop) + 1;
    std::vector<float> window (kFftSize);
    for (int i = 0; i < kFftSize; ++i)
        window[static_cast<size_t> (i)] = 0.5f * (1.f - static_cast<float> (std::cos (2.0 * kPi * i / kFftSize)));

    const std::vector<float>& filters = MelFilters ();
    const float inverseNorm = 1.f / std::sqrt (static_cast<float> (kFftSize));
    Fft fft (kFftSize);
    std::vector<float> re (kFftSize), im (kFftSize);
    std::vector<float> magnitude (kFftSize / 2 + 1);
    std::vector<float> mel (kMels);
    std::vector<float> out (static_cast<size_t> (frames) * kMels);

    for (int f = 0; f < frames; ++f)
    {
        if (cancel && (f & 63) == 0 && cancel->load ())
        {
            frames = 0;
            return {};
        }
        const size_t start = static_cast<size_t> (f) * kHop;
        for (int i = 0; i < kFftSize; ++i)
        {
            re[static_cast<size_t> (i)] = padded[start + static_cast<size_t> (i)] * window[static_cast<size_t> (i)];
            im[static_cast<size_t> (i)] = 0.f;
        }
        fft.Forward (re.data (), im.data ());
        for (int k = 0; k < kFftSize / 2 + 1; ++k)
        {
            const float r = re[static_cast<size_t> (k)];
            const float i = im[static_cast<size_t> (k)];
            magnitude[static_cast<size_t> (k)] = std::sqrt (r * r + i * i) * inverseNorm;
        }
        std::fill (mel.begin (), mel.end (), 0.f);
        for (int k = 0; k < kFftSize / 2 + 1; ++k)
        {
            const float m = magnitude[static_cast<size_t> (k)];
            const float* row = &filters[static_cast<size_t> (k) * kMels];
            for (int j = 0; j < kMels; ++j)
                mel[static_cast<size_t> (j)] += row[j] * m;
        }
        float* dst = &out[static_cast<size_t> (f) * kMels];
        for (int j = 0; j < kMels; ++j)
            dst[j] = std::log1p (static_cast<float> (kLogMultiplier) * mel[static_cast<size_t> (j)]);
    }
    return out;
}

bool EstimateBpm (const std::vector<float>& mono, int sampleRate, double& bpm, std::wstring& error,
                  const std::atomic<bool>* cancel)
{
    if (sampleRate != kRate)
    {
        error = L"仅支持 22050 Hz 单声道";
        return false;
    }
    if (mono.size () < static_cast<size_t> (kRate))
    {
        error = L"音频过短";
        return false;
    }
    int frames = 0;
    const std::vector<float> mel = ComputeLogMel (mono.data (), mono.size (), frames, cancel);
    if (cancel && cancel->load ())
    {
        error = L"已取消";
        return false;
    }
    if (frames < kMinFrames)
    {
        error = L"音频过短";
        return false;
    }

    std::vector<float> beatLogits;
    std::vector<float> downLogits;
    if (! RunModel (mel, frames, beatLogits, downLogits, error, cancel))
        return false;

    const std::vector<double> beatFrames = PickPeaks (beatLogits);
    if (beatFrames.size () < 4)
    {
        error = L"未检测到足够的节拍";
        return false;
    }

    // Global least-squares fit of beat index -> beat frame (the original estimator): kept as the
    // fallback when the robust period refinement below cannot converge.
    const size_t count = beatFrames.size ();
    double sumX = 0.0, sumY = 0.0, sumXX = 0.0, sumXY = 0.0;
    for (size_t i = 0; i < count; ++i)
    {
        const double x = static_cast<double> (i);
        const double y = beatFrames[i];
        sumX += x;
        sumY += y;
        sumXX += x * x;
        sumXY += x * y;
    }
    const double denom = static_cast<double> (count) * sumXX - sumX * sumX;
    const double olsSlope =
        denom > 0.0 ? (static_cast<double> (count) * sumXY - sumX * sumY) / denom : 0.0;

    // Robust period refinement (see RefineBeatPeriod), falling back to the global OLS if 0.
    const double refined = RefineBeatPeriod (beatLogits, beatFrames, cancel);
    if (cancel && cancel->load ())
    {
        error = L"已取消";
        return false;
    }
    const double slope = refined > 0.0 ? refined : olsSlope;
    if (! (slope > 0.0) || ! std::isfinite (slope))
    {
        error = L"节拍间隔异常";
        return false;
    }

    double value = 60.0 * kFps / slope;
    // Same 85-185 fold as the DSP estimator so half/double picks stay in a usable FL range.
    while (value > 0.0 && value < 85.0)
        value *= 2.0;
    while (value > 185.0)
        value *= 0.5;
    bpm = value;
    return true;
}

} // namespace Netmusic::BeatModel
