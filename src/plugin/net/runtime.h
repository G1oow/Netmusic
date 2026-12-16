// Runtime data location (.runtime in repo, or %LOCALAPPDATA%\NetmusicVST fallback) and config.
#pragma once

#include <filesystem>
#include <string>

namespace Netmusic {

using Path = std::filesystem::path;

namespace Runtime {
Path ModuleDir ();
Path RepoRoot ();
Path DataDir ();
bool IsFallback ();
Path CacheDir ();
Path ConfigPath ();
int ClearCache (); // removes cache/, returns number of files removed
} // namespace Runtime

struct Config
{
    std::wstring cookie;              // "MUSIC_U=...; __csrf=..." (normalised)
    std::wstring quality = L"lossless"; // lossless | exhigh | standard
    std::wstring font;                // font family; empty = system default

    static Config Load ();
    bool Save (std::wstring* error = nullptr) const;
};

} // namespace Netmusic
