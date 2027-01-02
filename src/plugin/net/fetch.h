// High level pipeline: share text -> track -> playable URL -> cached audio file.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

#include "netease.h"
#include "runtime.h"

namespace Netmusic::Fetch {

struct Callbacks
{
    std::function<void (const std::wstring& stage)> onStage; // parse / detail / url / download
    std::function<void (uint64_t got, uint64_t total)> onProgress;
    Http::CancelToken* cancel = nullptr;
};

struct Result
{
    bool ok = false;
    std::wstring errorKind;     // parse | vip | api | network | download | cancel
    // Secret-free diagnostics written to the failure log: category is one of parse | vip-trial |
    // vip-110 | api-code | api-empty | http | timeout | network | empty | md5 | size | io | move |
    // interrupted | incomplete | download | cancel; detail is a short summary such as
    // "code=-462", "http=404", "md5=<expected>/<actual>", "stage=url". Never contains cookie values.
    std::wstring errorCategory;
    std::wstring errorDetail;
    std::wstring message;       // user facing (Chinese)
    Netease::Track track;
    Netease::UrlInfo url;
    std::wstring filePath;
    uint64_t fileSize = 0;
    bool cached = false;
    bool downgraded = false;
    std::wstring qualityTag;    // cache quality tier: lossless | 320k | 128k | <N>k | mp3 | ...
    std::wstring qualityNote;
};

int QualityToBr (const std::wstring& quality);
std::wstring QualityKind (const std::wstring& quality); // lossless / exhigh / standard

// Quality tier tag used in cache file names and companion metadata: "lossless" for FLAC,
// "320k" for MP3 at >= 300000 bps, "128k" for 128000 bps, "<N>k" for other MP3 bitrates and
// "<ext>[-<N>k]" for other containers.
std::wstring QualityTag (const std::wstring& ext, int br);
// User-facing label for the delivered audio (never claims 320k for a 128k stream).
std::wstring QualityLabel (const std::wstring& ext, int br);

Result Run (const std::wstring& shareText, const Config& config, const Callbacks& cb = {});

} // namespace Netmusic::Fetch
