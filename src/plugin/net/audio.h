// Audio decode for local analysis: FLAC / MP3 / WAV -> mono float PCM via Media Foundation.
#pragma once

#include <atomic>
#include <string>
#include <vector>

namespace Netmusic::Audio {

struct Pcm
{
    std::vector<float> mono; // downmixed, resampled to sampleRate
    int sampleRate = 0;
};

// Decodes path with the Windows Media Foundation source reader (no third-party codec),
// downmixes to mono and resamples to targetRate. Analysis only needs the first minutes, so
// decoding stops after 12 minutes of audio.
bool DecodeMono (const std::wstring& path, int targetRate, Pcm& out, std::wstring& error,
                 const std::atomic<bool>* cancel = nullptr);

} // namespace Netmusic::Audio
