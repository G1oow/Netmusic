#include "projectstate.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

#include "net/runtime.h"

namespace Netmusic {

using Steinberg::IBStream;
using Steinberg::int32;
using Steinberg::kInvalidArgument;
using Steinberg::kResultFalse;
using Steinberg::kResultOk;
using Steinberg::tresult;

namespace {

constexpr uint32_t kMagic = 0x4A504D4Eu; // bytes 4E 4D 50 4A ("NMPJ")
constexpr uint32_t kKnownFlagMask = 0x3Fu; // hasTrack, downgraded, analysisDone, minor, bpmFromModel, keyFromModel
constexpr uint32_t kMaxStringChars = 4096;

static_assert (sizeof (wchar_t) == 2, "project state strings are UTF-16LE");

bool WriteBytes (IBStream* stream, const void* data, uint32_t bytes)
{
    if (bytes == 0)
        return true;
    int32 written = 0;
    const tresult r = stream->write (const_cast<void*> (data), static_cast<int32> (bytes), &written);
    return r == kResultOk && written == static_cast<int32> (bytes);
}

bool ReadBytes (IBStream* stream, void* data, uint32_t bytes)
{
    if (bytes == 0)
        return true;
    int32 readCount = 0;
    const tresult r = stream->read (data, static_cast<int32> (bytes), &readCount);
    return r == kResultOk && readCount == static_cast<int32> (bytes);
}

bool WriteU32 (IBStream* stream, uint32_t v)
{
    const uint8_t b[4] = {static_cast<uint8_t> (v & 0xFFu), static_cast<uint8_t> ((v >> 8) & 0xFFu),
                          static_cast<uint8_t> ((v >> 16) & 0xFFu), static_cast<uint8_t> ((v >> 24) & 0xFFu)};
    return WriteBytes (stream, b, 4);
}

bool ReadU32 (IBStream* stream, uint32_t& out)
{
    uint8_t b[4] {};
    if (! ReadBytes (stream, b, 4))
        return false;
    out = static_cast<uint32_t> (b[0]) | (static_cast<uint32_t> (b[1]) << 8) |
          (static_cast<uint32_t> (b[2]) << 16) | (static_cast<uint32_t> (b[3]) << 24);
    return true;
}

bool WriteU64 (IBStream* stream, uint64_t v)
{
    uint8_t b[8];
    for (int i = 0; i < 8; ++i)
        b[i] = static_cast<uint8_t> ((v >> (i * 8)) & 0xFFu);
    return WriteBytes (stream, b, 8);
}

bool ReadU64 (IBStream* stream, uint64_t& out)
{
    uint8_t b[8] {};
    if (! ReadBytes (stream, b, 8))
        return false;
    out = 0;
    for (int i = 0; i < 8; ++i)
        out |= static_cast<uint64_t> (b[i]) << (i * 8);
    return true;
}

bool WriteDouble (IBStream* stream, double v)
{
    uint64_t bits = 0;
    std::memcpy (&bits, &v, sizeof (bits));
    return WriteU64 (stream, bits);
}

bool ReadDouble (IBStream* stream, double& v)
{
    uint64_t bits = 0;
    if (! ReadU64 (stream, bits))
        return false;
    std::memcpy (&v, &bits, sizeof (v));
    return true;
}

bool WriteString (IBStream* stream, const std::wstring& s)
{
    if (s.size () > kMaxStringChars || s.find (L'\0') != std::wstring::npos)
        return false;
    if (! WriteU32 (stream, static_cast<uint32_t> (s.size ())))
        return false;
    return WriteBytes (stream, s.data (), static_cast<uint32_t> (s.size () * 2));
}

bool ReadString (IBStream* stream, std::wstring& out)
{
    uint32_t chars = 0;
    if (! ReadU32 (stream, chars) || chars > kMaxStringChars)
        return false;
    std::wstring tmp (chars, L'\0');
    if (! ReadBytes (stream, tmp.empty () ? nullptr : &tmp[0], chars * 2))
        return false;
    if (tmp.find (L'\0') != std::wstring::npos)
        return false;
    out = std::move (tmp);
    return true;
}

} // namespace

bool IsSafeCacheRelPath (const std::wstring& rel)
{
    if (rel.empty () || rel[0] == L'/' || rel[0] == L'\\' || rel.find (L':') != std::wstring::npos ||
        rel.find (L'\0') != std::wstring::npos)
        return false;
    std::wstring segment;
    auto checkSegment = [&] () {
        if (segment.empty () || segment == L".." || segment == L".")
            return false;
        for (wchar_t c : segment)
            if (c < 0x20)
                return false;
        return true;
    };
    for (size_t i = 0; i <= rel.size (); ++i)
    {
        const wchar_t c = i < rel.size () ? rel[i] : L'/';
        if (c == L'/' || c == L'\\')
        {
            if (! checkSegment ())
                return false;
            segment.clear ();
        }
        else
            segment.push_back (c);
    }
    return true;
}

bool ResolveProjectCachePath (const std::wstring& cacheRelPath, std::wstring& fullPath)
{
    fullPath.clear ();
    if (! IsSafeCacheRelPath (cacheRelPath))
        return false;
    namespace fs = std::filesystem;
    const fs::path base = fs::path (Runtime::CacheDir ()).lexically_normal ();
    const fs::path resolved = (base / fs::path (cacheRelPath)).lexically_normal ();
    auto baseIt = base.begin ();
    auto resIt = resolved.begin ();
    for (; baseIt != base.end (); ++baseIt, ++resIt)
    {
        if (resIt == resolved.end ())
            return false;
        const std::wstring a = *baseIt;
        const std::wstring b = *resIt;
        auto lowerEq = [] (wchar_t x, wchar_t y) { return towlower (x) == towlower (y); };
        if (a.size () != b.size () || ! std::equal (a.begin (), a.end (), b.begin (), lowerEq))
            return false;
    }
    fullPath = resolved.wstring ();
    return true;
}

bool IsValidProjectState (const ProjectState& s)
{
    if (s.songId < 0 || s.br < 0 || s.br > 10000000 || s.durationMs < 0)
        return false;
    if (s.title.size () > kMaxStringChars || s.artists.size () > kMaxStringChars ||
        s.album.size () > kMaxStringChars || s.ext.size () > kMaxStringChars ||
        s.qualityTag.size () > kMaxStringChars || s.qualityNote.size () > kMaxStringChars ||
        s.cacheRelPath.size () > kMaxStringChars)
        return false;
    const std::wstring* strings[] = {&s.title, &s.artists, &s.album, &s.ext, &s.qualityTag, &s.qualityNote,
                                     &s.cacheRelPath};
    for (const std::wstring* str : strings)
        if (str->find (L'\0') != std::wstring::npos)
            return false;
    if (! s.cacheRelPath.empty () && ! IsSafeCacheRelPath (s.cacheRelPath))
        return false;
    if (! std::isfinite (s.bpm) || s.bpm < 0.0 || s.bpm >= 1000.0)
        return false;
    if (s.tonic < -1 || s.tonic > 11)
        return false;
    if (s.analysisDone && (! s.hasTrack || s.bpm <= 0.0 || s.tonic < 0))
        return false;
    return true;
}

tresult WriteProjectState (IBStream* stream, const ProjectState& s)
{
    if (! stream)
        return kInvalidArgument;
    if (! IsValidProjectState (s))
        return kResultFalse;

    uint32_t flags = 0;
    if (s.hasTrack)
        flags |= 1u << 0;
    if (s.downgraded)
        flags |= 1u << 1;
    if (s.analysisDone)
        flags |= 1u << 2;
    if (s.minor)
        flags |= 1u << 3;
    if (s.bpmFromModel)
        flags |= 1u << 4;
    if (s.keyFromModel)
        flags |= 1u << 5;

    const bool ok =
        WriteU32 (stream, kMagic) && WriteU32 (stream, kProjectStateVersion) && WriteU32 (stream, flags) &&
        WriteU64 (stream, static_cast<uint64_t> (s.songId)) &&
        WriteU64 (stream, static_cast<uint64_t> (s.durationMs)) && WriteU64 (stream, s.fileSize) &&
        WriteU32 (stream, static_cast<uint32_t> (s.br)) && WriteU32 (stream, static_cast<uint32_t> (s.tonic)) &&
        WriteDouble (stream, s.bpm) && WriteString (stream, s.cacheRelPath) &&
        WriteString (stream, s.title) && WriteString (stream, s.artists) && WriteString (stream, s.album) &&
        WriteString (stream, s.ext) && WriteString (stream, s.qualityTag) &&
        WriteString (stream, s.qualityNote);
    return ok ? kResultOk : kResultFalse;
}

tresult ReadProjectState (IBStream* stream, ProjectState& out)
{
    if (! stream)
        return kInvalidArgument;

    uint32_t magic = 0, version = 0, flags = 0;
    uint64_t songId = 0, durationMs = 0, fileSize = 0;
    uint32_t brBits = 0, tonicBits = 0;
    double bpm = 0.0;
    if (! ReadU32 (stream, magic) || ! ReadU32 (stream, version) || magic != kMagic ||
        version != kProjectStateVersion || ! ReadU32 (stream, flags) || (flags & ~kKnownFlagMask) != 0)
        return kResultFalse;

    ProjectState tmp;
    if (! ReadU64 (stream, songId) || ! ReadU64 (stream, durationMs) || ! ReadU64 (stream, fileSize) ||
        ! ReadU32 (stream, brBits) || ! ReadU32 (stream, tonicBits) || ! ReadDouble (stream, bpm))
        return kResultFalse;
    tmp.hasTrack = (flags & (1u << 0)) != 0;
    tmp.downgraded = (flags & (1u << 1)) != 0;
    tmp.analysisDone = (flags & (1u << 2)) != 0;
    tmp.minor = (flags & (1u << 3)) != 0;
    tmp.bpmFromModel = (flags & (1u << 4)) != 0;
    tmp.keyFromModel = (flags & (1u << 5)) != 0;
    tmp.songId = static_cast<int64_t> (songId);
    tmp.durationMs = static_cast<int64_t> (durationMs);
    tmp.fileSize = fileSize;
    tmp.br = static_cast<int32_t> (brBits);
    tmp.tonic = static_cast<int32_t> (tonicBits);
    tmp.bpm = bpm;

    if (! ReadString (stream, tmp.cacheRelPath) || ! ReadString (stream, tmp.title) ||
        ! ReadString (stream, tmp.artists) || ! ReadString (stream, tmp.album) ||
        ! ReadString (stream, tmp.ext) || ! ReadString (stream, tmp.qualityTag) ||
        ! ReadString (stream, tmp.qualityNote))
        return kResultFalse;

    if (! IsValidProjectState (tmp))
        return kResultFalse;
    out = std::move (tmp);
    return kResultOk;
}

ProjectState ProjectStateStore::Snapshot () const
{
    std::lock_guard<std::mutex> lk (mutex_);
    return state_;
}

bool ProjectStateStore::HasData () const
{
    std::lock_guard<std::mutex> lk (mutex_);
    return hasData_;
}

uint64_t ProjectStateStore::HostRevision () const
{
    std::lock_guard<std::mutex> lk (mutex_);
    return hostRev_;
}

uint64_t ProjectStateStore::StoreFromUi (const ProjectState& s)
{
    std::lock_guard<std::mutex> lk (mutex_);
    // Only updates the getState snapshot; never clobbers hostState_/hostRev_ (a host restore already
    // queued on the UI thread must still apply and re-assert its own snapshot when it runs).
    state_ = s;
    hasData_ = true;
    return ++revision_;
}

void ProjectStateStore::ReplaceFromHost (const ProjectState& s)
{
    std::vector<HWND> targets;
    uint64_t postedRev = 0;
    {
        std::lock_guard<std::mutex> lk (mutex_);
        state_ = s;
        hasData_ = true;
        hostState_ = s;
        postedRev = ++revision_;
        hostRev_ = postedRev;
        targets = uiHwnds_; // snapshot HWND list; PostMessage outside the lock
    }
    for (HWND target : targets)
    {
        if (! target)
            continue;
        // If PostMessageW fails (e.g. queue full), the 100 ms kTimerSync check on each view applies
        // hostState_ via TakeHostStateIfNewer within 100 ms regardless.
        PostMessageW (target, kMsgProjectState, 0, static_cast<LPARAM> (postedRev));
    }
}

bool ProjectStateStore::TakeHostStateIfNewer (uint64_t lastSeenRev, ProjectState& out, uint64_t& outRev)
{
    std::lock_guard<std::mutex> lk (mutex_);
    if (hostRev_ == 0 || hostRev_ == lastSeenRev)
        return false;
    out = hostState_;
    outRev = hostRev_;
    state_ = hostState_; // re-assert snapshot against any older worker StoreFromUi before this message
    hasData_ = true;
    return true;
}

void ProjectStateStore::RegisterUi (HWND hwnd)
{
    if (! hwnd)
        return;
    std::lock_guard<std::mutex> lk (mutex_);
    if (std::find (uiHwnds_.begin (), uiHwnds_.end (), hwnd) == uiHwnds_.end ())
        uiHwnds_.push_back (hwnd);
}

void ProjectStateStore::UnregisterUi (HWND hwnd)
{
    std::lock_guard<std::mutex> lk (mutex_);
    uiHwnds_.erase (std::remove (uiHwnds_.begin (), uiHwnds_.end (), hwnd), uiHwnds_.end ());
}

} // namespace Netmusic
