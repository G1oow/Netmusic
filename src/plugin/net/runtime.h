// Runtime data location: repo-standard dist build keeps the repo's .runtime, every other
// installation (copied into a VST3 folder, extracted release, custom scan path) always uses
// %LOCALAPPDATA%\NetmusicVST regardless of stray AGENTS.md files in parent directories, and
// config storage. NETMUSIC_DATA_DIR overrides DataDir() for isolated tests.
#pragma once

#include <filesystem>
#include <string>

namespace Netmusic {

using Path = std::filesystem::path;

namespace Runtime {
Path ModuleDir ();
// Repo root only when |moduleDir| is inside <root>/dist/Netmusic.vst3/ (root has AGENTS.md).
// An AGENTS.md in some unrelated parent of an installed/extracted copy is never treated as a repo.
Path RepoRootForModuleDir (const Path& moduleDir);
Path RepoRoot ();
Path LocalAppDataDir (); // %LOCALAPPDATA%\NetmusicVST
Path DefaultDataDirForModuleDir (const Path& moduleDir);
Path DefaultDataDir (); // real data dir for this module, ignores NETMUSIC_DATA_DIR
Path DataDir ();
bool IsFallback (); // true when the module is not a repo dist build (installed/extracted copy)
// True when the active DataDir can be created and written to (login state, cache, logs).
bool DataDirWritable ();
Path CacheDir ();
Path ConfigPath ();

struct CacheClearResult
{
    bool ok = false;
    int removedFiles = 0;
    std::wstring error;
};
// Removes <DataDir>/cache only; reports the real success/failure and the number of files removed.
CacheClearResult ClearCache ();

// Win32 environment variable value (empty when unset).
std::wstring EnvString (const wchar_t* name);
// NETMUSIC_EDITOR_TEST=1: enables test-only window messages and test seams (API base override).
bool TestMode ();
} // namespace Runtime

// Field mask for Config::SaveFields (T04): only the listed fields are taken from the in-memory
// config and merged into the latest on-disk config; all other on-disk fields are preserved.
enum ConfigField : unsigned
{
    kCfgCookie = 1u << 0,
    kCfgQuality = 1u << 1,
    kCfgFont = 1u << 2,
    kCfgZoom = 1u << 3,
    kCfgAll = kCfgCookie | kCfgQuality | kCfgFont | kCfgZoom,
};

struct Config
{
    std::wstring cookie;              // "MUSIC_U=...; __csrf=..." (normalised)
    std::wstring quality = L"lossless"; // lossless | exhigh | standard
    std::wstring font;                // font family; empty = system default
    int zoom = 100;                   // UI zoom percent (kZoomMin..kZoomMax, step kZoomStep)

    // Load() diagnostics: config.json existed but was not a valid JSON object. The damaged file is
    // backed up (config.json.corrupt-<timestamp>) and |loadNote| carries a readable warning.
    bool corrupt = false;
    std::wstring loadNote;
    std::wstring corruptBackup;

    static Config Load ();

    // Inter-process mutex -> reload latest valid config -> merge only |fields| from this object ->
    // write a unique temp file (pid + sequence) -> atomic replace. |merged| receives the config
    // that is now on disk. A corrupt on-disk file is backed up and salvaged first; an unrecoverable
    // login state is never silently replaced by an empty cookie.
    bool SaveFields (unsigned fields, std::wstring* error = nullptr, Config* merged = nullptr) const;
};

inline constexpr int kZoomMin = 80;
inline constexpr int kZoomMax = 150;
inline constexpr int kZoomStep = 10;

} // namespace Netmusic
