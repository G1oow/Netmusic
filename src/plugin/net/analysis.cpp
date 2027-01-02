// Local BPM / key estimation: Beat This! (BPM) and MusicalKeyCNN (key) models first, with the DSP
// estimator below as the fallback when the models are unavailable.
#include "analysis.h"

#include "audio.h"
#include "beatmodel.h"
#include "keymodel.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace Netmusic::Analysis {

namespace {

constexpr int kSampleRate = 44100; // decode rate: MusicalKeyCNN CQT input
constexpr int kBeatRate = 22050;   // Beat This! log-mel and the DSP fallback (anti-aliased 2:1 decimation)
constexpr int kFftSize = 1024;     // onset envelope (spectral flux) resolution
constexpr int kHop = 256;
constexpr int kChromaSize = 4096;  // longer window so low notes resolve to one semitone
constexpr double kPi = 3.14159265358979323846;
constexpr double kMinBpm = 50.0;
constexpr double kMaxBpm = 200.0;
// Tempo prior (librosa defaults): log-normal around 120 BPM resolves the half/double ambiguity.
constexpr double kPriorCenterBpm = 120.0;
constexpr double kPriorOctaves = 1.0;
// The DSP fallback looks at the same first 240 s as the models. Both estimators fold into
// 85-185 BPM, so 20-300 BPM is a generous plausibility window for cached/displayed results.
constexpr double kDspMaxSeconds = 240.0;
constexpr double kMinPlausibleBpm = 20.0;
constexpr double kMaxPlausibleBpm = 300.0;
// Silence guards: a zero / near-zero signal must fail instead of yielding a confident-looking BPM.
// -60 dBFS RMS (-60 dB) rejects dither / near-silence that still has a non-zero peak; the onset
// and chroma thresholds are per-frame averages so they stay duration-independent.
constexpr float kSilencePeak = 1e-5f;
constexpr double kMinSignalRms = 1e-3;
constexpr double kMinOnsetEnergyPerFrame = 0.01;
constexpr double kMinChromaPeakPerFrame = 0.01;
// v7: integer BPM (rounded for display/copy) + drone-v2 key model; v5 added the anti-aliased 2:1
// decimation into the beat-rate signal + autocorrelation/phase-fit BPM, v6 was an intermediate
// cache layout never shipped, so older sidecars (3/4/5/6) are all rejected.
constexpr int kCacheVersion = 7;
// Identity of the model pair that produced a cached result. Bump whenever the bundled models (or
// their front-end contracts) change so old sidecars can never be served for a different model.
constexpr const char* kModelFingerprint = "beat-this-small0+drone-v2";

const wchar_t* const kTonicNames[12] = {L"C",  L"C#", L"D",  L"D#", L"E",  L"F",
                                        L"F#", L"G",  L"G#", L"A",  L"A#", L"B"};

// Krumhansl-Kessler key profiles (index 0 = tonic).
const double kMajorProfile[12] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
const double kMinorProfile[12] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};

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

struct Estimate
{
    double bpm = 0.0;
    int tonic = 0;
    bool minor = false;
};

std::vector<float> HannWindow (int size)
{
    std::vector<float> w (static_cast<size_t> (size));
    for (int i = 0; i < size; ++i)
        w[static_cast<size_t> (i)] = 0.5f * (1.f - static_cast<float> (std::cos (2.0 * kPi * i / (size - 1))));
    return w;
}

// Beat This! and the DSP fallback run at 22050 Hz while the decoder produces 44100 Hz PCM. Taking
// every second sample directly aliases content above the new 11.025 kHz Nyquist back into the
// band (hi-hats/cymbals fold into the beat range and create spurious onsets), so a 65-tap
// linear-phase Blackman-windowed sinc low-pass (cutoff 0.235 of the 44.1 kHz rate, ~10.36 kHz;
// its transition band rolls off through ~10-11 kHz rather than leaving it flat) is applied before
// decimating 2:1. The kernel is a read-only table and all state stays local, so concurrent analyses
// stay deterministic.
struct DecimationKernel
{
    static constexpr int kTaps = 65;
    static constexpr int kHalf = kTaps / 2;
    static constexpr double kCutoff = 0.235;
    float h[kTaps];
    DecimationKernel ()
    {
        double coeff[kTaps];
        double sum = 0.0;
        for (int n = 0; n < kTaps; ++n)
        {
            const int m = n - kHalf;
            const double base = m == 0 ? 2.0 * kCutoff : std::sin (2.0 * kPi * kCutoff * m) / (kPi * m);
            const double w = 0.42 - 0.5 * std::cos (2.0 * kPi * n / (kTaps - 1)) +
                             0.08 * std::cos (4.0 * kPi * n / (kTaps - 1));
            coeff[n] = base * w;
            sum += coeff[n];
        }
        for (int n = 0; n < kTaps; ++n)
            h[n] = static_cast<float> (coeff[n] / sum);
    }
};

std::vector<float> DownsampleToBeatRate (const std::vector<float>& mono,
                                         const std::atomic<bool>* cancel = nullptr)
{
    static const DecimationKernel kernel;
    const size_t inCount = mono.size ();
    const size_t outCount = (inCount + 1) / 2;
    std::vector<float> out (outCount);
    for (size_t k = 0; k < outCount; ++k)
    {
        if (cancel && (k & 0xFF) == 0 && cancel->load ())
            return {};
        const size_t center = k * 2;
        double acc = 0.0;
        if (center >= static_cast<size_t> (DecimationKernel::kHalf) &&
            center + static_cast<size_t> (DecimationKernel::kHalf) < inCount)
        {
            const float* src = mono.data () + (center - DecimationKernel::kHalf);
            for (int n = 0; n < DecimationKernel::kTaps; ++n)
                acc += static_cast<double> (kernel.h[n]) * static_cast<double> (src[n]);
        }
        else
        {
            for (int n = 0; n < DecimationKernel::kTaps; ++n)
            {
                const long long idx = static_cast<long long> (center) + (n - DecimationKernel::kHalf);
                if (idx >= 0 && idx < static_cast<long long> (inCount))
                    acc += static_cast<double> (kernel.h[n]) * static_cast<double> (mono[static_cast<size_t> (idx)]);
            }
        }
        out[k] = static_cast<float> (acc);
    }
    return out;
}

// Chroma vector from spectral peaks: a long window keeps low notes in one pitch class, and peak
// picking (with parabolic frequency interpolation) ignores broadband noise such as hi-hats.
bool AccumulateChroma (const std::vector<float>& mono, int rate, double chroma[12],
                       const std::atomic<bool>* cancel)
{
    const int total = static_cast<int> (std::min<size_t> (
        mono.size (), static_cast<size_t> (static_cast<double> (rate) * kDspMaxSeconds)));
    const int frames = (total - kChromaSize) / (kHop * 2) + 1;
    if (frames <= 0)
        return true;
    const std::vector<float> window = HannWindow (kChromaSize);
    Fft fft (kChromaSize);
    std::vector<float> re (kChromaSize), im (kChromaSize);
    std::vector<float> mag (kChromaSize / 2 + 2, 0.f);
    const float binHz = static_cast<float> (rate) / static_cast<float> (kChromaSize);
    const int kMin = std::max (2, static_cast<int> (std::ceil (80.f / binHz)));
    const int kMax = std::min (kChromaSize / 2 - 1, static_cast<int> (std::floor (2500.f / binHz)));

    for (int f = 0; f < frames; ++f)
    {
        if (cancel && (f & 7) == 0 && cancel->load ())
            return false;
        const int start = f * kHop * 2;
        for (int i = 0; i < kChromaSize; ++i)
        {
            re[static_cast<size_t> (i)] = mono[static_cast<size_t> (start + i)] * window[static_cast<size_t> (i)];
            im[static_cast<size_t> (i)] = 0.f;
        }
        fft.Forward (re.data (), im.data ());
        float frameMax = 0.f;
        for (int k = 0; k <= kMax + 1; ++k)
        {
            const float m = std::sqrt (re[static_cast<size_t> (k)] * re[static_cast<size_t> (k)] +
                                       im[static_cast<size_t> (k)] * im[static_cast<size_t> (k)]);
            mag[static_cast<size_t> (k)] = m;
            if (k >= kMin && k <= kMax && m > frameMax)
                frameMax = m;
        }
        if (frameMax <= 0.f)
            continue;
        const float threshold = 0.05f * frameMax;
        for (int k = kMin; k <= kMax; ++k)
        {
            const float b = mag[static_cast<size_t> (k)];
            if (b <= threshold || b <= mag[static_cast<size_t> (k - 1)] || b < mag[static_cast<size_t> (k + 1)])
                continue;
            const float a = mag[static_cast<size_t> (k - 1)];
            const float c = mag[static_cast<size_t> (k + 1)];
            const float denom = a - 2.f * b + c;
            float delta = std::abs (denom) > 1e-9f ? 0.5f * (a - c) / denom : 0.f;
            delta = std::clamp (delta, -0.5f, 0.5f);
            const float freq = (static_cast<float> (k) + delta) * binHz;
            // Pitch class relative to C (A4 = 440 Hz is pitch class 9).
            const float pc = 12.f * std::log2 (freq / 440.f) + 9.f;
            const float fl = std::floor (pc);
            const int p0 = ((static_cast<int> (fl) % 12) + 12) % 12;
            const float frac = pc - fl;
            chroma[p0] += b * (1.f - frac);
            chroma[(p0 + 1) % 12] += b * frac;
        }
    }
    return true;
}

// Onset-envelope autocorrelation for tempo, chroma + Krumhansl profiles for key.
bool EstimateTrack (const std::vector<float>& mono, int rate, Estimate& out, const std::atomic<bool>* cancel)
{
    const int total = static_cast<int> (std::min<size_t> (
        mono.size (), static_cast<size_t> (static_cast<double> (rate) * kDspMaxSeconds)));
    if (total < rate)
        return false;
    const int frames = (total - kFftSize) / kHop + 1;
    if (frames < 16)
        return false;

    // Loudness guard: RMS below -60 dBFS is silence / dither, not a track the DSP estimator can
    // estimate a trustworthy tempo or key from.
    double sumSq = 0.0;
    for (int i = 0; i < total; ++i)
    {
        if (cancel && (i & 0xFFFF) == 0 && cancel->load ())
            return false;
        const double v = mono[static_cast<size_t> (i)];
        sumSq += v * v;
    }
    if (std::sqrt (sumSq / static_cast<double> (total)) < kMinSignalRms)
        return false;

    const std::vector<float> window = HannWindow (kFftSize);
    Fft fft (kFftSize);
    std::vector<float> re (kFftSize), im (kFftSize);
    std::vector<float> prevLog (kFftSize / 2 + 1, 0.f);
    std::vector<float> curLog (kFftSize / 2 + 1, 0.f);
    std::vector<float> onset (static_cast<size_t> (frames), 0.f);
    double onsetSum = 0.0;

    for (int f = 0; f < frames; ++f)
    {
        if (cancel && (f & 31) == 0 && cancel->load ())
            return false;
        const int start = f * kHop;
        for (int i = 0; i < kFftSize; ++i)
        {
            re[static_cast<size_t> (i)] = mono[static_cast<size_t> (start + i)] * window[static_cast<size_t> (i)];
            im[static_cast<size_t> (i)] = 0.f;
        }
        fft.Forward (re.data (), im.data ());
        float flux = 0.f;
        for (int k = 1; k <= kFftSize / 2; ++k)
        {
            const float mag = std::sqrt (re[static_cast<size_t> (k)] * re[static_cast<size_t> (k)] +
                                         im[static_cast<size_t> (k)] * im[static_cast<size_t> (k)]);
            const float lm = std::log1p (mag);
            curLog[static_cast<size_t> (k)] = lm;
            const float diff = lm - prevLog[static_cast<size_t> (k)];
            if (diff > 0.f)
                flux += diff;
        }
        onset[static_cast<size_t> (f)] = flux;
        onsetSum += flux;
        std::swap (prevLog, curLog);
    }
    // Silence / near-silence has (almost) no spectral flux: reject it before the autocorrelation
    // so it cannot settle on a meaningless lag.
    if (! (onsetSum > kMinOnsetEnergyPerFrame * static_cast<double> (frames)))
        return false;

    // Tempo: remove the local mean from the onset envelope, autocorrelate, pick the best lag
    // weighted by a log-normal prior.
    const double fps = static_cast<double> (rate) / static_cast<double> (kHop);
    std::vector<double> env (static_cast<size_t> (frames), 0.0);
    {
        std::vector<double> prefix (static_cast<size_t> (frames) + 1, 0.0);
        for (int i = 0; i < frames; ++i)
            prefix[static_cast<size_t> (i) + 1] = prefix[static_cast<size_t> (i)] + onset[static_cast<size_t> (i)];
        const int half = std::max (1, static_cast<int> (fps * 0.5));
        for (int i = 0; i < frames; ++i)
        {
            const int a = std::max (0, i - half);
            const int b = std::min (frames, i + half + 1);
            const double mean = (prefix[static_cast<size_t> (b)] - prefix[static_cast<size_t> (a)]) /
                                static_cast<double> (b - a);
            env[static_cast<size_t> (i)] = std::max (0.0, onset[static_cast<size_t> (i)] - mean);
        }
    }
    const int minLag = std::max (1, static_cast<int> (std::floor (60.0 * fps / kMaxBpm)));
    const int maxLag = std::min (frames - 1, static_cast<int> (std::ceil (60.0 * fps / kMinBpm)));
    if (maxLag <= minLag)
        return false;
    std::vector<double> acf (static_cast<size_t> (maxLag) + 2, 0.0);
    for (int lag = 0; lag <= maxLag + 1; ++lag)
    {
        if (cancel && (lag & 15) == 0 && cancel->load ())
            return false;
        double sum = 0.0;
        const int count = frames - lag;
        for (int i = 0; i < count; ++i)
            sum += env[static_cast<size_t> (i)] * env[static_cast<size_t> (i + lag)];
        acf[static_cast<size_t> (lag)] = count > 0 ? sum / static_cast<double> (count) : 0.0;
    }
    int bestLag = minLag;
    double bestScore = -1.0;
    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        const double bpm = 60.0 * fps / static_cast<double> (lag);
        const double z = std::log2 (bpm / kPriorCenterBpm) / kPriorOctaves;
        const double prior = std::exp (-0.5 * z * z);
        const double score = acf[static_cast<size_t> (lag)] * (0.1 + 0.9 * prior);
        if (score > bestScore)
        {
            bestScore = score;
            bestLag = lag;
        }
    }
    double delta = 0.0;
    {
        const double a = acf[static_cast<size_t> (bestLag - 1)];
        const double b = acf[static_cast<size_t> (bestLag)];
        const double c = acf[static_cast<size_t> (bestLag + 1)];
        const double denom = a - 2.0 * b + c;
        if (std::abs (denom) > 1e-12)
            delta = std::clamp (0.5 * (a - c) / denom, -0.5, 0.5);
    }
    const double refinedLag = static_cast<double> (bestLag) + delta;
    if (refinedLag <= 0.0)
        return false;
    out.bpm = 60.0 * fps / refinedLag;
    // Fold into the 85-185 BPM window so half/double octave picks stay in a usable FL range.
    while (out.bpm > 0.0 && out.bpm < 85.0)
        out.bpm *= 2.0;
    while (out.bpm > 185.0)
        out.bpm *= 0.5;

    // Key: Pearson correlation of the chroma vector with each rotated key profile.
    double chroma[12] = {};
    if (! AccumulateChroma (mono, rate, chroma, cancel))
        return false;
    double chromaPeak = 0.0;
    double chromaMean = 0.0;
    for (double v : chroma)
    {
        chromaPeak = std::max (chromaPeak, v);
        chromaMean += v;
    }
    chromaMean /= 12.0;
    const int chromaFrames = (total - kChromaSize) / (kHop * 2) + 1;
    if (chromaFrames <= 0 || ! (chromaPeak > kMinChromaPeakPerFrame * static_cast<double> (chromaFrames)))
        return false;
    double bestCorr = -2.0;
    for (int tonic = 0; tonic < 12; ++tonic)
    {
        for (int mode = 0; mode < 2; ++mode)
        {
            const double* profile = mode == 0 ? kMajorProfile : kMinorProfile;
            double profileMean = 0.0;
            for (int i = 0; i < 12; ++i)
                profileMean += profile[i];
            profileMean /= 12.0;
            double num = 0.0, dc = 0.0, dp = 0.0;
            for (int i = 0; i < 12; ++i)
            {
                const double c = chroma[(tonic + i) % 12] - chromaMean;
                const double p = profile[i] - profileMean;
                num += c * p;
                dc += c * c;
                dp += p * p;
            }
            const double corr = (dc > 0.0 && dp > 0.0) ? num / std::sqrt (dc * dp) : 0.0;
            if (corr > bestCorr)
            {
                bestCorr = corr;
                out.tonic = tonic;
                out.minor = mode == 1;
            }
        }
    }
    return true;
}

//--- sidecar cache (<audio file name>.analysis.txt next to the audio) --------------------------

bool ReadAllText (const std::filesystem::path& p, std::string& out)
{
    // A valid sidecar is ~120 bytes: cap the read so a corrupt / runaway file cannot allocate
    // unbounded memory or block an analysis join on the UI thread.
    constexpr uint64_t kMaxCacheBytes = 4096;
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size (p, ec);
    if (ec || size == 0 || size > kMaxCacheBytes)
        return false;
    std::ifstream in (p, std::ios::binary);
    if (! in)
        return false;
    std::ostringstream ss;
    ss << in.rdbuf ();
    out = ss.str ();
    return ! out.empty () && static_cast<uint64_t> (out.size ()) == size;
}

bool WriteAllAtomic (const std::filesystem::path& p, const std::string& data)
{
    std::error_code ec;
    if (p.has_parent_path ())
        std::filesystem::create_directories (p.parent_path (), ec);
    std::filesystem::path tmp = p;
    tmp += L".tmp";
    {
        std::ofstream out (tmp, std::ios::binary | std::ios::trunc);
        if (! out)
            return false;
        out.write (data.data (), static_cast<std::streamsize> (data.size ()));
        if (! out)
            return false;
    }
    return MoveFileExW (tmp.c_str (), p.c_str (), MOVEFILE_REPLACE_EXISTING) != 0;
}

std::filesystem::path CachePath (const std::wstring& audioPath)
{
    const std::filesystem::path audio (audioPath);
    return audio.parent_path () / (audio.filename ().wstring () + L".analysis.txt");
}

// Strict field parsers: a corrupted / hand-edited sidecar is rejected as a whole instead of
// silently parsing as 0 / NaN. Full-string consumption plus isfinite checks reject "nan", "inf",
// overflowing values and trailing garbage.
bool ParseDoubleStrict (const std::string& s, double& out)
{
    if (s.empty () || s.find ('\0') != std::string::npos)
        return false;
    errno = 0;
    char* end = nullptr;
    const double value = std::strtod (s.c_str (), &end);
    // Compare against the full string length (not *end == 0) so embedded NULs cannot hide junk.
    if (end != s.c_str () + s.size () || errno == ERANGE)
        return false;
    out = value;
    return true;
}

bool ParseIntStrict (const std::string& s, long long& out)
{
    if (s.empty () || s.find ('\0') != std::string::npos)
        return false;
    errno = 0;
    char* end = nullptr;
    const long long value = std::strtoll (s.c_str (), &end, 10);
    if (end != s.c_str () + s.size () || errno == ERANGE)
        return false;
    out = value;
    return true;
}

bool ParseSizeStrict (const std::string& s, uint64_t& out)
{
    if (s.empty () || s.find ('\0') != std::string::npos || s[0] < '0' || s[0] > '9')
        return false;
    errno = 0;
    char* end = nullptr;
    const unsigned long long value = std::strtoull (s.c_str (), &end, 10);
    if (end != s.c_str () + s.size () || errno == ERANGE)
        return false;
    out = static_cast<uint64_t> (value);
    return true;
}

bool LoadCache (const std::wstring& audioPath, Result& out)
{
    std::string raw;
    if (! ReadAllText (CachePath (audioPath), raw))
        return false;
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size (audioPath, ec);
    if (ec)
        return false;

    // Every required field must be present with a valid value: version / source / models pin the
    // sidecar to the model-only current format (v5) of the current model pair, the rest must be plausible
    // estimates.
    bool seenVersion = false, seenSource = false, seenModels = false, seenSize = false;
    bool seenBpm = false, seenBpmInt = false, seenTonic = false, seenMinor = false;
    bool validVersion = false, validSource = false, validModels = false, validSize = false;
    bool validBpm = false, validBpmInt = false, validTonic = false, validMinor = false;
    bool duplicate = false;
    double bpm = 0.0;
    long long bpmInt = 0, tonic = 0, minor = 0;
    std::istringstream in (raw);
    std::string line;
    while (std::getline (in, line))
    {
        if (! line.empty () && line.back () == '\r')
            line.pop_back ();
        const size_t eq = line.find ('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = line.substr (0, eq);
        const std::string value = line.substr (eq + 1);
        if (key == "version")
        {
            long long v = 0;
            duplicate = duplicate || seenVersion;
            seenVersion = true;
            validVersion = ParseIntStrict (value, v) && v == kCacheVersion;
        }
        else if (key == "source")
        {
            duplicate = duplicate || seenSource;
            seenSource = true;
            validSource = value == "model";
        }
        else if (key == "models")
        {
            duplicate = duplicate || seenModels;
            seenModels = true;
            validModels = value == kModelFingerprint;
        }
        else if (key == "size")
        {
            duplicate = duplicate || seenSize;
            seenSize = true;
            uint64_t v = 0;
            validSize = ParseSizeStrict (value, v) && v == size;
        }
        else if (key == "bpm")
        {
            duplicate = duplicate || seenBpm;
            seenBpm = true;
            double v = 0.0;
            validBpm = ParseDoubleStrict (value, v) && std::isfinite (v) && v >= kMinPlausibleBpm &&
                       v <= kMaxPlausibleBpm;
            bpm = v;
        }
        else if (key == "bpmInt")
        {
            duplicate = duplicate || seenBpmInt;
            seenBpmInt = true;
            long long v = 0;
            validBpmInt = ParseIntStrict (value, v) && v >= static_cast<long long> (kMinPlausibleBpm) &&
                          v <= static_cast<long long> (kMaxPlausibleBpm);
            bpmInt = v;
        }
        else if (key == "tonic")
        {
            duplicate = duplicate || seenTonic;
            seenTonic = true;
            long long v = 0;
            validTonic = ParseIntStrict (value, v) && v >= 0 && v <= 11;
            tonic = v;
        }
        else if (key == "minor")
        {
            duplicate = duplicate || seenMinor;
            seenMinor = true;
            long long v = 0;
            validMinor = ParseIntStrict (value, v) && (v == 0 || v == 1);
            minor = v;
        }
    }
    if (duplicate || ! seenVersion || ! seenSource || ! seenModels || ! seenSize || ! seenBpm || ! seenBpmInt ||
        ! seenTonic || ! seenMinor)
        return false;
    if (! validVersion || ! validSource || ! validModels || ! validSize || ! validBpm || ! validBpmInt ||
        ! validTonic || ! validMinor)
        return false;
    if (std::llabs (bpmInt - static_cast<long long> (std::llround (bpm))) > 1)
        return false;
    out.ok = true;
    out.bpm = bpm;
    out.bpmInt = static_cast<int> (bpmInt);
    out.tonic = static_cast<int> (tonic);
    out.minor = minor != 0;
    out.keyName = KeyName (out.tonic, out.minor);
    out.cached = true;
    out.bpmFromModel = true;
    out.keyFromModel = true;
    return true;
}

void SaveCache (const std::wstring& audioPath, const Result& r)
{
    // Only full model results are cached: a DSP fallback must never occupy the model cache (it
    // would otherwise come back as cached=true on a later run where the models are available).
    if (! r.bpmFromModel || ! r.keyFromModel)
        return;
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size (audioPath, ec);
    if (ec)
        return;
    char buf[256];
    std::string body;
    std::snprintf (buf, sizeof buf, "version=%d\nsource=model\nmodels=%s\nsize=%llu\n", kCacheVersion,
                   kModelFingerprint, static_cast<unsigned long long> (size));
    body += buf;
    std::snprintf (buf, sizeof buf, "bpm=%.2f\nbpmInt=%d\ntonic=%d\nminor=%d\n", r.bpm, r.bpmInt, r.tonic,
                   r.minor ? 1 : 0);
    body += buf;
    WriteAllAtomic (CachePath (audioPath), body);
}

} // namespace

std::wstring KeyName (int tonic, bool minor)
{
    if (tonic < 0 || tonic > 11)
        return {};
    return std::wstring (kTonicNames[tonic]) + (minor ? L" 小调" : L" 大调");
}

Result AnalyzeFile (const std::wstring& audioPath, bool force, const std::atomic<bool>* cancel)
{
    Result result;
    if (audioPath.empty ())
    {
        result.error = L"尚未解析曲目";
        return result;
    }
    if (cancel && cancel->load ())
    {
        result.error = L"已取消";
        return result;
    }
    if (! force && LoadCache (audioPath, result))
        return result;

    Audio::Pcm pcm;
    std::wstring decodeError;
    if (! Audio::DecodeMono (audioPath, kSampleRate, pcm, decodeError, cancel))
    {
        result.ok = false;
        result.cached = false;
        result.error = decodeError.empty () ? std::wstring (L"音频解码失败") : decodeError;
        return result;
    }
    if (cancel && cancel->load ())
    {
        result.error = L"已取消";
        return result;
    }

    // Silence is a failure on every path: a model can still emit a confident-looking beat grid for
    // a zero signal, and dither just above the peak floor is still inaudible. Both the peak and the
    // -60 dBFS RMS watermark are checked over the same 240 s window the estimators analyze.
    {
        const size_t n = std::min<size_t> (
            pcm.mono.size (), static_cast<size_t> (static_cast<double> (kSampleRate) * kDspMaxSeconds));
        float peak = 0.f;
        double sumSq = 0.0;
        for (size_t i = 0; i < n; ++i)
        {
            const double v = pcm.mono[i];
            peak = std::max (peak, std::fabs (pcm.mono[i]));
            sumSq += v * v;
        }
        const double rms = n > 0 ? std::sqrt (sumSq / static_cast<double> (n)) : 0.0;
        if (n == 0 || peak <= kSilencePeak || rms < kMinSignalRms)
        {
            result.error = L"音频过短或过于安静，无法估计 BPM 与调性";
            return result;
        }
    }

    // Beat This!, drone-v2 (22050 Hz CQT) and the DSP fallback all consume the anti-aliased 2:1
    // decimated beat-rate PCM.
    const std::vector<float> monoBeat = DownsampleToBeatRate (pcm.mono, cancel);
    if (cancel && cancel->load ())
    {
        result.error = L"已取消";
        return result;
    }

    // Models first (Beat This! for tempo, drone-v2 for key); the DSP estimator fills in whatever
    // the models cannot provide (missing runtime/model files, very short audio, ...).
    double modelBpm = 0.0;
    int modelTonic = -1;
    bool modelMinor = false;
    std::wstring modelError;
    bool haveBpm = false;
    bool haveKey = false;
    // A model failure (including thread/resource errors) must degrade to the DSP fallback instead
    // of turning into a UI worker exception.
    try
    {
        haveBpm = BeatModel::EstimateBpm (monoBeat, kBeatRate, modelBpm, modelError, cancel);
    }
    catch (const std::exception&)
    {
        modelBpm = 0.0;
        haveBpm = false;
    }
    if (cancel && cancel->load ())
    {
        result.error = L"已取消";
        return result;
    }
    try
    {
        haveKey = KeyModel::EstimateKey (monoBeat, kBeatRate, modelTonic, modelMinor, modelError, cancel);
    }
    catch (const std::exception&)
    {
        modelTonic = -1;
        modelMinor = false;
        haveKey = false;
    }
    if (cancel && cancel->load ())
    {
        result.error = L"已取消";
        return result;
    }

    Estimate est;
    if (! haveBpm || ! haveKey)
    {
        if (! EstimateTrack (monoBeat, kBeatRate, est, cancel))
        {
            result.error = (cancel && cancel->load ())
                               ? std::wstring (L"已取消")
                               : std::wstring (L"音频过短或过于安静，无法估计 BPM 与调性");
            return result;
        }
        if (cancel && cancel->load ())
        {
            result.error = L"已取消";
            return result;
        }
    }

    const double bpm = haveBpm ? modelBpm : est.bpm;
    const int tonic = haveKey ? modelTonic : est.tonic;
    if (! std::isfinite (bpm) || bpm <= 0.0)
    {
        result.error = L"BPM 估计失败";
        return result;
    }
    if (tonic < 0 || tonic > 11)
    {
        result.error = L"调性估计失败";
        return result;
    }
    // BPM is reported and copied as a rounded integer (92.64 -> 93); the sidecar stores the same
    // rounded value so a cached run and a recomputed run report exactly the same number.
    const double rounded = std::round (bpm);
    result.ok = true;
    result.bpm = rounded;
    result.bpmInt = std::max (1, static_cast<int> (std::lround (rounded)));
    result.tonic = tonic;
    result.minor = haveKey ? modelMinor : est.minor;
    result.keyName = KeyName (result.tonic, result.minor);
    result.cached = false;
    result.bpmFromModel = haveBpm;
    result.keyFromModel = haveKey;
    // A DSP fallback in either dimension keeps the sidecar unwritten so the next run recomputes.
    if (result.bpmFromModel && result.keyFromModel)
        SaveCache (audioPath, result);
    return result;
}

} // namespace Netmusic::Analysis
