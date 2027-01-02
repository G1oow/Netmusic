// Deterministic synthetic audio for beat/key tests: 4-on-the-floor kick, snare on 2 & 4,
// eighth-note hats and a sustained triad of the requested key. Shared by nettest and editortest.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace TestWav {

inline double MidiToFreq (double semitonesFromC3)
{
    return 130.81278265 * std::pow (2.0, semitonesFromC3 / 12.0);
}

// Writes the stereo / 44.1 kHz / 16-bit PCM payload with a canonical RIFF header.
inline bool WritePcm (const std::filesystem::path& path, const std::vector<int16_t>& pcm)
{
    constexpr int kRate = 44100;
    constexpr int kChannels = 2;
    const uint32_t dataBytes = static_cast<uint32_t> (pcm.size () * sizeof (int16_t));
    std::ofstream out (path, std::ios::binary | std::ios::trunc);
    if (! out)
        return false;
    auto u32 = [&out] (uint32_t v) {
        const char b[4] = {static_cast<char> (v & 0xFF), static_cast<char> ((v >> 8) & 0xFF),
                           static_cast<char> ((v >> 16) & 0xFF), static_cast<char> ((v >> 24) & 0xFF)};
        out.write (b, 4);
    };
    auto u16 = [&out] (uint16_t v) {
        const char b[2] = {static_cast<char> (v & 0xFF), static_cast<char> ((v >> 8) & 0xFF)};
        out.write (b, 2);
    };
    out.write ("RIFF", 4);
    u32 (36 + dataBytes);
    out.write ("WAVE", 4);
    out.write ("fmt ", 4);
    u32 (16);
    u16 (1); // PCM
    u16 (kChannels);
    u32 (kRate);
    u32 (kRate * kChannels * 2);
    u16 (kChannels * 2);
    u16 (16);
    out.write ("data", 4);
    u32 (dataBytes);
    if (dataBytes > 0)
        out.write (reinterpret_cast<const char*> (pcm.data ()), static_cast<std::streamsize> (dataBytes));
    return static_cast<bool> (out);
}

inline bool Write (const std::filesystem::path& path, double bpm, int tonic, bool minor, double seconds = 24.0)
{
    constexpr int kRate = 44100;
    constexpr int kChannels = 2;
    if (bpm < 30.0 || bpm > 300.0 || tonic < 0 || tonic > 11 || seconds < 2.0)
        return false;
    std::error_code ec;
    if (path.has_parent_path ())
        std::filesystem::create_directories (path.parent_path (), ec);

    const size_t frames = static_cast<size_t> (kRate * seconds);
    std::vector<int16_t> pcm (frames * kChannels, 0);

    const double beatSec = 60.0 / bpm;
    const double third = minor ? 3.0 : 4.0;
    const double chordHz[3] = {MidiToFreq (static_cast<double> (tonic)), MidiToFreq (tonic + third),
                               MidiToFreq (tonic + 7.0)};
    uint32_t rng = 0x12345678u;
    auto noise = [&rng] () {
        rng = rng * 1664525u + 1013904223u;
        return (static_cast<double> ((rng >> 8) & 0xFFFF) / 32767.5) - 1.0;
    };

    for (size_t i = 0; i < frames; ++i)
    {
        const double t = static_cast<double> (i) / kRate;
        const double beatPos = t / beatSec;
        const int beatIndex = static_cast<int> (std::floor (beatPos));
        const double sinceBeat = (beatPos - static_cast<double> (beatIndex)) * beatSec;
        const double halfPos = beatPos * 2.0;
        const double sinceHalf = (halfPos - std::floor (halfPos)) * (beatSec * 0.5);

        double v = 0.0;
        // Kick on every beat.
        if (sinceBeat < 0.25)
            v += 0.55 * std::exp (-sinceBeat / 0.07) * std::sin (2.0 * 3.14159265358979 * 55.0 * sinceBeat);
        // Snare on beats 2 and 4.
        if ((beatIndex % 4 == 1 || beatIndex % 4 == 3) && sinceBeat < 0.2)
            v += 0.32 * std::exp (-sinceBeat / 0.045) * noise ();
        // Eighth-note hats (high-passed noise).
        if (sinceHalf < 0.08)
        {
            const double n1 = noise ();
            const double n2 = noise ();
            v += 0.10 * std::exp (-sinceHalf / 0.012) * (n1 - n2);
        }
        // Sustained triad + octave root.
        for (double hz : chordHz)
            v += 0.09 * std::sin (2.0 * 3.14159265358979 * hz * t);
        v += 0.05 * std::sin (2.0 * 3.14159265358979 * chordHz[0] * 2.0 * t);

        // Soft clip and write the same sample to both channels.
        const double clipped = std::tanh (v);
        const int16_t s = static_cast<int16_t> (std::lround (clipped * 30000.0));
        pcm[i * kChannels] = s;
        pcm[i * kChannels + 1] = s;
    }

    return WritePcm (path, pcm);
}

// Shared frame-count / output-directory setup for the synthetic edge-case WAVs below.
inline bool PrepareEdgeWav (const std::filesystem::path& path, double seconds, size_t& frames)
{
    constexpr int kRate = 44100;
    if (seconds < 1.0 || seconds > 600.0)
        return false;
    std::error_code ec;
    if (path.has_parent_path ())
        std::filesystem::create_directories (path.parent_path (), ec);
    frames = static_cast<size_t> (kRate * seconds);
    return true;
}

// Pure digital silence with the same WAV layout (silence must be rejected, not estimated).
inline bool WriteSilence (const std::filesystem::path& path, double seconds = 10.0)
{
    constexpr int kChannels = 2;
    size_t frames = 0;
    if (! PrepareEdgeWav (path, seconds, frames))
        return false;
    std::vector<int16_t> pcm (frames * kChannels, 0);
    return WritePcm (path, pcm);
}

// Constant DC offset: non-zero RMS but no tonal or transient content in the analysis band.
inline bool WriteConstant (const std::filesystem::path& path, double seconds, int16_t level)
{
    constexpr int kChannels = 2;
    size_t frames = 0;
    if (! PrepareEdgeWav (path, seconds, frames))
        return false;
    std::vector<int16_t> pcm (frames * kChannels, level);
    return WritePcm (path, pcm);
}

// Alternating +/- 1 LSB dither: non-zero peak (~-90 dBFS) but near-silent RMS; the loudness guard
// must reject it and no model may produce a result for it.
inline bool WriteDither (const std::filesystem::path& path, double seconds = 10.0)
{
    constexpr int kChannels = 2;
    size_t frames = 0;
    if (! PrepareEdgeWav (path, seconds, frames))
        return false;
    std::vector<int16_t> pcm (frames * kChannels, 0);
    for (size_t i = 0; i < pcm.size (); ++i)
        pcm[i] = (i & 1) ? 1 : -1;
    return WritePcm (path, pcm);
}

} // namespace TestWav
