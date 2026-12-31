// Versioned VST3 project state (track cache metadata + beat analysis, never cookies).
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "pluginterfaces/base/fplatform.h"
#include "pluginterfaces/base/ibstream.h"

namespace Netmusic {

inline constexpr uint32_t kProjectStateVersion = 1;
// Message posted to registered NativeUi HWNDs after setState replaces the host state.
// Carries the host revision in lParam (no heap payload, no lifetime coupling).
inline constexpr UINT kMsgProjectState = WM_APP + 0x7C;
// Test-mode only hooks (gated by Runtime::TestMode()).
inline constexpr UINT kMsgProjectStateInfo = WM_APP + 0x7D;
inline constexpr UINT kMsgQueueBeatResultTest = WM_APP + 0x7E;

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

bool IsValidProjectState (const ProjectState& s);
bool IsSafeCacheRelPath (const std::wstring& rel);
// Resolves a relative cache path under Runtime::CacheDir(); rejects traversal/absolute paths.
bool ResolveProjectCachePath (const std::wstring& cacheRelPath, std::wstring& fullPath);

// Writes/reads the full versioned record; returns kResultOk only on complete success, otherwise
// kResultFalse (stream/IO/format/version/semantic failure) or kInvalidArgument (null stream).
// ReadProjectState never modifies |out| on failure.
Steinberg::tresult WriteProjectState (Steinberg::IBStream* stream, const ProjectState& s);
Steinberg::tresult ReadProjectState (Steinberg::IBStream* stream, ProjectState& out);

// Shared between the Plugin component/controller and its NativeUi view(s).
// Never used on the audio processing thread. Keeps host-originated target state (hostState_/hostRev_)
// separate from UI worker-originated snapshot updates (StoreFromUi) so a worker result queued ahead
// of kMsgProjectState cannot overwrite a host setState restore.
class ProjectStateStore
{
public:
    ProjectState Snapshot () const;
    bool HasData () const;
    uint64_t HostRevision () const;
    uint64_t StoreFromUi (const ProjectState& s); // UI-originated update of Snapshot() state only
    void ReplaceFromHost (const ProjectState& s); // updates host+snapshot state, notifies all views
    // Returns true (and latches host target into snapshot state_) iff hostRev_ differs from lastSeenRev.
    bool TakeHostStateIfNewer (uint64_t lastSeenRev, ProjectState& out, uint64_t& outRev);
    void RegisterUi (HWND hwnd);
    void UnregisterUi (HWND hwnd);

private:
    mutable std::mutex mutex_;
    ProjectState state_;      // snapshot exported by getState
    bool hasData_ = false;
    ProjectState hostState_;  // last target state supplied by host setState
    uint64_t hostRev_ = 0;    // revision of hostState_ (0 = host never supplied state)
    uint64_t revision_ = 0;   // monotonic revision counter
    std::vector<HWND> uiHwnds_;
};

} // namespace Netmusic
