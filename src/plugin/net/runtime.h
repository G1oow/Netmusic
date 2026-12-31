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

// Win32 environment variable value (empty when unset).
std::wstring EnvString (const wchar_t* name);
// NETMUSIC_EDITOR_TEST=1: enables test-only window messages and test seams (API base override).
bool TestMode ();
} // namespace Runtime

struct Config
{
    std::wstring cookie;              // "MUSIC_U=...; __csrf=..." (normalised)
    std::wstring quality = L"lossless"; // lossless | exhigh | standard
    std::wstring font;                // font family; empty = system default
    int zoom = 100;                   // UI zoom percent (kZoomMin..kZoomMax, step kZoomStep)

    static Config Load ();
    bool Save (std::wstring* error = nullptr) const;
};

inline constexpr int kZoomMin = 80;
inline constexpr int kZoomMax = 150;
inline constexpr int kZoomStep = 10;

} // namespace Netmusic
