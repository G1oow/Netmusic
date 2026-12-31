// Versioned VST3 project state (track cache metadata + beat analysis, never cookies).
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <mutex>
#include <string>

#include "pluginterfaces/base/fplatform.h"
#include "pluginterfaces/base/ibstream.h"

namespace Netmusic {

inline constexpr uint32_t kProjectStateVersion = 1;
// Message posted to the registered NativeUi HWND after setState replaces the shared state.
// Carries only the generation in lParam (no heap payload, no lifetime coupling).
inline constexpr UINT kMsgProjectState = WM_APP + 0x7C;
// Test-mode only observability hook (gated by Runtime::TestMode()).
inline constexpr UINT kMsgProjectStateInfo = WM_APP + 0x7D;

struct ProjectState
{
    bool hasTrack = false;
    int64_t songId = 0;
    std::wstring cacheRelPath; // path relative to Runtime::CacheDir(), '/' separators
    std::wstring title;
    std::wstring artists;
    std::wstring album;
    std::wstring ext;
    int32_t br = 0; // delivered bitrate (下发音质值)
    std::wstring qualityTag;
    int64_t durationMs = 0;
    uint64_t fileSize = 0;
    std::wstring qualityNote;
    bool downgraded = false;

    bool analysisDone = false;
    double bpm = 0.0; // raw BPM estimate
    int32_t tonic = -1; // 0 = C ... 11 = B, -1 when unknown
    bool minor = false;
    bool bpmFromModel = false;
    bool keyFromModel = false;
};

// Validates semantic ranges, string lengths and relative cache path safety.
bool IsValidProjectState (const ProjectState& s);
bool IsSafeCacheRelPath (const std::wstring& rel);
// Resolves a relative cache path under Runtime::CacheDir(); rejects traversal/absolute paths.
bool ResolveProjectCachePath (const std::wstring& cacheRelPath, std::wstring& fullPath);

// Writes/reads the full versioned record; returns kResultOk only on complete success, otherwise
// kResultFalse (stream/IO/format/version/semantic failure) or kInvalidArgument (null stream).
// ReadProjectState never modifies |out| on failure.
Steinberg::tresult WriteProjectState (Steinberg::IBStream* stream, const ProjectState& s);
Steinberg::tresult ReadProjectState (Steinberg::IBStream* stream, ProjectState& out);

// Shared between the Plugin component/controller and its NativeUi instance(s).
// Never used on the audio processing thread.
class ProjectStateStore
{
public:
    ProjectState Snapshot () const;
    bool HasData () const;
    uint64_t StoreFromUi (const ProjectState& s); // updates without posting back to UI
    void ReplaceFromHost (const ProjectState& s); // updates and posts kMsgProjectState to UI
    void RegisterUi (HWND hwnd);
    void UnregisterUi (HWND hwnd);

private:
    mutable std::mutex mutex_;
    ProjectState state_;
    bool hasData_ = false;
    uint64_t revision_ = 0;
    HWND uiHwnd_ = nullptr;
};

} // namespace Netmusic
