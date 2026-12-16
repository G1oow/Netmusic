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
    const std::atomic<bool>* cancel = nullptr;
};

struct Result
{
    bool ok = false;
    std::wstring errorKind; // parse | vip | api | network | download | cancel
    std::wstring message;   // user facing (Chinese)
    Netease::Track track;
    Netease::UrlInfo url;
    std::wstring filePath;
    uint64_t fileSize = 0;
    bool cached = false;
    bool downgraded = false;
    std::wstring qualityNote;
};

int QualityToBr (const std::wstring& quality);
std::wstring QualityKind (const std::wstring& quality); // lossless / exhigh / standard

Result Run (const std::wstring& shareText, const Config& config, const Callbacks& cb = {});

} // namespace Netmusic::Fetch
