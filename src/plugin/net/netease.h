// Netease Cloud Music API: share-link parsing, track detail and playable URL lookup.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "runtime.h"

namespace Netmusic::Netease {

struct Track
{
    int64_t id = 0;
    std::wstring title;
    std::vector<std::wstring> artists;
    std::wstring album;
    std::wstring coverUrl;
    int64_t durationMs = 0;
    int64_t fee = 0;

    std::wstring ArtistsText () const; // "Artist A & Artist B"
};

struct UrlInfo
{
    bool hasUrl = false;
    std::wstring url;
    int br = 0;
    std::wstring type; // "flac" / "mp3"
    int64_t size = 0;
    std::wstring md5;
    int code = 0;
};

struct ParseResult
{
    bool ok = false;
    int64_t songId = 0;
    std::wstring error;
};

// Extracts a single-song id from a share text / URL / short link (follows 163cn.tv redirects).
ParseResult ParseShareText (const std::wstring& text);

std::wstring ApiHeaders (const Config& config);

bool FetchTrack (int64_t songId, const Config& config, Track& out, std::wstring& error);
bool FetchUrl (int64_t songId, const Config& config, int br, UrlInfo& out, std::wstring& error);

} // namespace Netmusic::Netease
