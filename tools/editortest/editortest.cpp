// Editor host test: loads the plugin bundle, creates the editor view, attaches it to a
// real HWND, verifies the native UI renders and lays out (logs + snapshot), checks the
// native EDIT / ComboBox controls, enumerates installed fonts and tests the CF_HDROP
// drag data object.
#include "pluginterfaces/base/fplatform.h"
#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/vsttypes.h"

#include "drag.h"
#include "fonts.h"
#include "../testhttp/testhttp.h"
#include "../testwav/testwav.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <imm.h>
#include <wincodec.h>
#include <cstdint>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

int gFailures = 0;
constexpr UINT kMsgWorker = WM_APP + 0x40;
constexpr UINT kMsgOpenSettings = WM_APP + 0x60;
constexpr UINT kMsgSnapshot = WM_APP + 0x62;
constexpr UINT kMsgZoom = WM_APP + 0x64;
constexpr UINT kMsgPage = WM_APP + 0x66;
constexpr UINT kMsgLinkEnter = WM_APP + 0x65;
constexpr UINT kMsgQr = WM_APP + 0x68;
constexpr UINT kMsgFaultTest = WM_APP + 0x6A;
constexpr UINT kMsgMsgStats = WM_APP + 0x6C;
constexpr UINT kMsgDragDeferBegin = WM_APP + 0x6D;
constexpr UINT kMsgDragDeferFinish = WM_APP + 0x6E;
constexpr UINT kMsgPostFailTest = WM_APP + 0x6F;
constexpr UINT kMsgCoverTest = WM_APP + 0x70;
constexpr UINT kMsgCancelTest = WM_APP + 0x71;
constexpr UINT kMsgZoomPersist = WM_APP + 0x72; // test hook: persisted zoom step through the UI path (T04)
constexpr UINT kMsgLayoutMetrics = WM_APP + 0x73; // test hook: log measured layout metrics (T05)
constexpr UINT kMsgFontTest = WM_APP + 0x74;      // test hook: switch the UI font family (T05)
constexpr UINT kMsgLayoutRects = WM_APP + 0x75;   // test hook: log layout rectangles + beat hint (T10)
constexpr UINT kMsgDropAnimStats = WM_APP + 0x76; // test hook: drop-stripe timer frame counter (T10)
constexpr UINT kMsgLinkPlaceholderTest = WM_APP + 0x77; // test hook: link placeholder memory-DC render (T11)
constexpr UINT kMsgHookKeyTest = WM_APP + 0x78;     // test hook: run thread WH_KEYBOARD decision (T11)
constexpr UINT kMsgMainFrameTest = WM_APP + 0x79;     // test hook: main-window render-target frame (T12)
constexpr UINT kMsgMainCoverSampleTest = WM_APP + 0x7A; // test hook: main-target cover pixel readback (T12)
constexpr UINT kMsgRenderFailTest = WM_APP + 0x7B;     // test hook: EndDraw failure recovery path (T12)
constexpr UINT kMsgProjectStateInfo = WM_APP + 0x7D; // test hook: log project/UI restore state (T13)
constexpr UINT kMsgQueueBeatResultTest = WM_APP + 0x7E; // test hook: queue valid-token Analysis msg (T13 P1)
// Removed backdoor message IDs (WM_APP+0x63 / 0x67 / 0x69 / 0x6B): sent only in negative tests
// proving they no longer trigger any handler in the plugin.
constexpr UINT kRemovedMsgPreviewTrack = WM_APP + 0x63;
constexpr UINT kRemovedMsgBeatTest = WM_APP + 0x67;
constexpr UINT kRemovedMsgQrTest = WM_APP + 0x69;
constexpr UINT kRemovedMsgQrStart = WM_APP + 0x6B;
constexpr UINT kHostCtrlACommand = 0x7001;
constexpr UINT kHostBackCommand = 0x7002;
constexpr UINT kHostDeleteCommand = 0x7003;
constexpr UINT kHostEnterCommand = 0x7004;
HWND gHostWnd = nullptr;
HACCEL gHostAccel = nullptr; // FL-like host accelerator table that would steal Ctrl+A
int gAccelHits = 0;
void check (bool ok, const char* what)
{
    if (! ok)
    {
        ++gFailures;
        std::printf ("  FAIL  %s\n", what);
    }
    else
    {
        std::printf ("  ok    %s\n", what);
    }
}

bool OwnWindowShown (HWND w)
{
    // Own WS_VISIBLE flag set by ShowWindow (IsWindowVisible also checks ancestor visibility,
    // which on a non-active hidden test desktop makes all children report invisible).
    return w && (GetWindowLongPtrW (w, GWL_STYLE) & WS_VISIBLE) != 0;
}

std::string WideToUtf8 (const std::wstring& w)
{
    if (w.empty ())
        return {};
    const int n = WideCharToMultiByte (CP_UTF8, 0, w.data (), static_cast<int> (w.size ()), nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return {};
    std::string out (static_cast<size_t> (n), '\0');
    WideCharToMultiByte (CP_UTF8, 0, w.data (), static_cast<int> (w.size ()), out.data (), n, nullptr, nullptr);
    return out;
}

std::string ReadFileBytes (const std::filesystem::path& path)
{
    std::ifstream in (path, std::ios::binary);
    if (! in)
        return {};
    return std::string ((std::istreambuf_iterator<char> (in)), std::istreambuf_iterator<char> ());
}

bool WriteTextFile (const std::filesystem::path& path, const std::string& content)
{
    std::error_code ec;
    if (path.has_parent_path ())
        std::filesystem::create_directories (path.parent_path (), ec);
    std::ofstream out (path, std::ios::binary | std::ios::trunc);
    if (! out)
        return false;
    out.write (content.data (), static_cast<std::streamsize> (content.size ()));
    return static_cast<bool> (out);
}

std::string WideHex (const std::wstring& w)
{
    if (w.empty ())
        return "-";
    const std::string u8 = WideToUtf8 (w);
    static const char kDigits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve (u8.size () * 2);
    for (unsigned char c : u8)
    {
        hex.push_back (kDigits[c >> 4]);
        hex.push_back (kDigits[c & 0xF]);
    }
    return hex;
}

bool BytesContainWide (const std::string& hay, const wchar_t* needle)
{
    std::string pat;
    for (const wchar_t* p = needle; *p; ++p)
    {
        const unsigned short u = static_cast<unsigned short> (*p);
        pat.push_back (static_cast<char> (u & 0xFF));
        pat.push_back (static_cast<char> ((u >> 8) & 0xFF));
    }
    return ! pat.empty () && hay.find (pat) != std::string::npos;
}

struct TestProjectTrackSpec
{
    bool hasTrack = false;
    int64_t songId = 0;
    std::wstring cacheRelPath;
    std::wstring title = L"Local Track";
    std::wstring artists = L"Local Artist";
    std::wstring album = L"Local Album";
    std::wstring ext = L"wav";
    int32_t br = 320000;
    std::wstring qualityTag = L"wav";
    int64_t durationMs = 180000;
    uint64_t fileSize = 0;
    std::wstring qualityNote;
    bool downgraded = false;
    bool analysisDone = false;
    double bpm = 0.0;
    int32_t tonic = -1;
    bool minor = false;
    bool bpmFromModel = false;
    bool keyFromModel = false;
};

// Serializes the exact LE wire format of WriteProjectState so tests can drive the real VST3
// IComponent::setState restore path instead of test-only track injection messages.
std::vector<uint8_t> BuildProjectStateBytes (const TestProjectTrackSpec& s)
{
    std::vector<uint8_t> out;
    auto u32 = [&] (uint32_t v) {
        for (int i = 0; i < 4; ++i)
            out.push_back (static_cast<uint8_t> ((v >> (i * 8)) & 0xFFu));
    };
    auto u64 = [&] (uint64_t v) {
        for (int i = 0; i < 8; ++i)
            out.push_back (static_cast<uint8_t> ((v >> (i * 8)) & 0xFFu));
    };
    auto str = [&] (const std::wstring& w) {
        u32 (static_cast<uint32_t> (w.size ()));
        for (wchar_t c : w)
        {
            out.push_back (static_cast<uint8_t> (static_cast<unsigned short> (c) & 0xFFu));
            out.push_back (static_cast<uint8_t> ((static_cast<unsigned short> (c) >> 8) & 0xFFu));
        }
    };
    uint32_t flags = 0;
    if (s.hasTrack) flags |= 1u << 0;
    if (s.downgraded) flags |= 1u << 1;
    if (s.analysisDone) flags |= 1u << 2;
    if (s.minor) flags |= 1u << 3;
    if (s.bpmFromModel) flags |= 1u << 4;
    if (s.keyFromModel) flags |= 1u << 5;
    u32 (0x4A504D4Eu);
    u32 (1u);
    u32 (flags);
    u64 (static_cast<uint64_t> (s.songId));
    u64 (static_cast<uint64_t> (s.durationMs));
    u64 (s.fileSize);
    u32 (static_cast<uint32_t> (s.br));
    u32 (static_cast<uint32_t> (s.tonic));
    uint64_t bits = 0;
    std::memcpy (&bits, &s.bpm, sizeof (bits));
    u64 (bits);
    str (s.cacheRelPath);
    str (s.title);
    str (s.artists);
    str (s.album);
    str (s.ext);
    str (s.qualityTag);
    str (s.qualityNote);
    return out;
}

// Real native-child HWND pixel capture (distinct from offscreen D2D layer snapshots via kMsgSnapshot):
// uses PrintWindow first, falling back to sending WM_PRINTCLIENT into the child's window DC when the
// non-composited hidden test desktop has no DWM surface for PrintWindow. Untouched pixels keep the
// magenta sentinel so partial draws never masquerade as background.
struct NativeChildPixelCapture
{
    bool ok = false;
    bool usedPrintWindow = false;
    int w = 0, h = 0, painted = 0, sentinel = 0, nonBg = 0, contrast = 0, bg = 0, bright = 0;
    COLORREF modeColor = 0;
};

NativeChildPixelCapture CaptureNativeChildPixels (HWND child)
{
    NativeChildPixelCapture out;
    if (! child || ! IsWindow (child))
        return out;
    RECT rc {};
    GetClientRect (child, &rc);
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0)
        return out;
    HDC winDc = GetDC (child);
    if (! winDc)
        return out;
    HDC mem = CreateCompatibleDC (winDc);
    HBITMAP bmp = CreateCompatibleBitmap (winDc, w, h);
    ReleaseDC (child, winDc);
    if (! mem || ! bmp)
    {
        if (bmp)
            DeleteObject (bmp);
        if (mem)
            DeleteDC (mem);
        return out;
    }
    HGDIOBJ oldBmp = SelectObject (mem, bmp);
    const COLORREF sentinel = RGB (255, 0, 255);
    HBRUSH fill = CreateSolidBrush (sentinel);
    RECT full {0, 0, w, h};
    FillRect (mem, &full, fill);
    if (PrintWindow (child, mem, PW_CLIENTONLY | PW_RENDERFULLCONTENT))
        out.usedPrintWindow = true;
    else
    {
        FillRect (mem, &full, fill);
        SendMessageW (child, WM_PRINTCLIENT, reinterpret_cast<WPARAM> (mem),
                      static_cast<LPARAM> (PRF_CLIENT | PRF_ERASEBKGND));
    }
    DeleteObject (fill);
    out.w = w;
    out.h = h;
    std::vector<uint32_t> colors;
    colors.reserve (static_cast<size_t> (w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const COLORREF c = GetPixel (mem, x, y);
            if (c != sentinel)
                colors.push_back (static_cast<uint32_t> (c));
        }
    out.painted = static_cast<int> (colors.size ());
    out.sentinel = w * h - out.painted;
    if (! colors.empty ())
    {
        std::vector<uint32_t> sorted = colors;
        std::sort (sorted.begin (), sorted.end ());
        size_t bestStart = 0, bestLen = 1, curStart = 0;
        for (size_t i = 1; i <= sorted.size (); ++i)
        {
            if (i < sorted.size () && sorted[i] == sorted[curStart])
                continue;
            if (i - curStart > bestLen)
            {
                bestStart = curStart;
                bestLen = i - curStart;
            }
            curStart = i;
        }
        out.modeColor = static_cast<COLORREF> (sorted[bestStart]);
        out.bg = static_cast<int> (bestLen);
        for (size_t i = 0; i < colors.size (); ++i)
        {
            const COLORREF c = static_cast<COLORREF> (colors[i]);
            if (c == out.modeColor)
                continue;
            ++out.nonBg;
            const int dr = std::abs (static_cast<int> (GetRValue (c)) - static_cast<int> (GetRValue (out.modeColor)));
            const int dg = std::abs (static_cast<int> (GetGValue (c)) - static_cast<int> (GetGValue (out.modeColor)));
            const int db = std::abs (static_cast<int> (GetBValue (c)) - static_cast<int> (GetBValue (out.modeColor)));
            if (std::max (dr, std::max (dg, db)) >= 30)
                ++out.contrast;
            if (GetRValue (c) > 180 && GetGValue (c) > 180 && GetBValue (c) > 180)
                ++out.bright;
        }
    }
    SelectObject (mem, oldBmp);
    DeleteObject (bmp);
    DeleteDC (mem);
    out.ok = out.painted > 0;
    return out;
}

// 100x200 (1:2 tall) 32bpp BMP with five horizontal colour bands. Center square crop is y in [50, 150):
// target v=0.04/0.12 -> Green (vertical stretch would be Red), v=0.50 -> Yellow, v=0.88..0.96 -> Blue
// (vertical stretch would be Magenta). Rows are uniform horizontally so u (right side) avoids the badge.
std::string MakeBandedPortraitBmp ()
{
    constexpr int W = 100, H = 200;
    const uint32_t dataBytes = static_cast<uint32_t> (W * H * 4);
    std::vector<unsigned char> b (54 + dataBytes, 0);
    b[0] = 'B';
    b[1] = 'M';
    auto put32 = [&] (size_t off, uint32_t v) { std::memcpy (b.data () + off, &v, 4); };
    auto put16 = [&] (size_t off, uint16_t v) { std::memcpy (b.data () + off, &v, 2); };
    put32 (2, static_cast<uint32_t> (b.size ()));
    put32 (10, 54);
    put32 (14, 40);
    put32 (18, static_cast<uint32_t> (W));
    put32 (22, static_cast<uint32_t> (H));
    put16 (26, 1);
    put16 (28, 32);
    put32 (34, dataBytes);
    for (int fileRow = 0; fileRow < H; ++fileRow)
        for (int x = 0; x < W; ++x)
        {
            const int y = H - 1 - fileRow; // positive BMP height stores the bottom image row first
            unsigned r = 255, g = 0, bl = 0;
            if (y >= 30 && y < 80)
            { r = 0; g = 220; bl = 0; }
            else if (y >= 80 && y < 120)
            { r = 240; g = 220; bl = 0; }
            else if (y >= 120 && y < 170)
            { r = 0; g = 120; bl = 255; }
            else if (y >= 170)
            { r = 255; g = 0; bl = 255; }
            unsigned char* p = b.data () + 54 + (static_cast<size_t> (fileRow) * W + x) * 4;
            p[0] = static_cast<unsigned char> (bl);
            p[1] = static_cast<unsigned char> (g);
            p[2] = static_cast<unsigned char> (r);
            p[3] = 255;
        }
    return std::string (reinterpret_cast<const char*> (b.data ()), b.size ());
}

// 200x100 (2:1 wide) 32bpp BMP with five vertical colour bands. Center square crop is x in [50, 150):
// target u=0.04/0.12 -> Green (stretch would be Red), u=0.50 -> Yellow, u=0.88/0.96 -> Blue
// (stretch would be Magenta). Columns are uniform vertically so vertical position does not matter.
std::string MakeBandedWideBmp ()
{
    constexpr int W = 200, H = 100;
    const uint32_t dataBytes = static_cast<uint32_t> (W * H * 4);
    std::vector<unsigned char> b (54 + dataBytes, 0);
    b[0] = 'B';
    b[1] = 'M';
    auto put32 = [&] (size_t off, uint32_t v) { std::memcpy (b.data () + off, &v, 4); };
    auto put16 = [&] (size_t off, uint16_t v) { std::memcpy (b.data () + off, &v, 2); };
    put32 (2, static_cast<uint32_t> (b.size ()));
    put32 (10, 54);
    put32 (14, 40);
    put32 (18, static_cast<uint32_t> (W));
    put32 (22, static_cast<uint32_t> (H));
    put16 (26, 1);
    put16 (28, 32);
    put32 (34, dataBytes);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
        {
            unsigned r = 255, g = 0, bl = 0;
            if (x >= 30 && x < 80)
            { r = 0; g = 220; bl = 0; }
            else if (x >= 80 && x < 120)
            { r = 240; g = 220; bl = 0; }
            else if (x >= 120 && x < 170)
            { r = 0; g = 120; bl = 255; }
            else if (x >= 170)
            { r = 255; g = 0; bl = 255; }
            unsigned char* p = b.data () + 54 + (static_cast<size_t> (y) * W + x) * 4;
            p[0] = static_cast<unsigned char> (bl);
            p[1] = static_cast<unsigned char> (g);
            p[2] = static_cast<unsigned char> (r);
            p[3] = 255;
        }
    return std::string (reinterpret_cast<const char*> (b.data ()), b.size ());
}

bool DecodePngBgra (const std::filesystem::path& path, std::vector<uint32_t>& pixels, int& outW, int& outH)
{
    pixels.clear ();
    outW = outH = 0;
    const HRESULT coHr = CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* wic = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    bool ok = false;
    do
    {
        if (FAILED (CoCreateInstance (CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      __uuidof (IWICImagingFactory), reinterpret_cast<void**> (&wic))) || ! wic)
            break;
        const std::wstring p = path.wstring ();
        if (FAILED (wic->CreateDecoderFromFilename (p.c_str (), nullptr, GENERIC_READ,
                                                    WICDecodeMetadataCacheOnLoad, &dec)) || ! dec)
            break;
        if (FAILED (dec->GetFrame (0, &frame)) || ! frame)
            break;
        if (FAILED (wic->CreateFormatConverter (&conv)) || ! conv)
            break;
        if (FAILED (conv->Initialize (frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                      nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            break;
        UINT w = 0, h = 0;
        if (FAILED (conv->GetSize (&w, &h)) || w == 0 || h == 0)
            break;
        pixels.resize (static_cast<size_t> (w) * h);
        if (FAILED (conv->CopyPixels (nullptr, w * 4, static_cast<UINT> (pixels.size () * 4),
                                      reinterpret_cast<BYTE*> (pixels.data ()))))
        {
            pixels.clear ();
            break;
        }
        outW = static_cast<int> (w);
        outH = static_cast<int> (h);
        ok = true;
    } while (false);
    if (conv) conv->Release ();
    if (frame) frame->Release ();
    if (dec) dec->Release ();
    if (wic) wic->Release ();
    if (coHr == S_OK)
        CoUninitialize ();
    return ok;
}

bool RgbNear (unsigned rgb, int r, int g, int b, int tol = 30)
{
    const int pr = static_cast<int> ((rgb >> 16) & 0xFF);
    const int pg = static_cast<int> ((rgb >> 8) & 0xFF);
    const int pb = static_cast<int> (rgb & 0xFF);
    return std::abs (pr - r) <= tol && std::abs (pg - g) <= tol && std::abs (pb - b) <= tol;
}

bool PumpUntil (const std::function<bool ()>& done, int timeoutMs)
{
    const ULONGLONG start = GetTickCount64 ();
    for (;;)
    {
        MSG msg;
        while (PeekMessageW (&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (gHostAccel && gHostWnd && TranslateAcceleratorW (gHostWnd, gHostAccel, &msg))
                continue;
            TranslateMessage (&msg);
            DispatchMessageW (&msg);
        }
        if (done ())
            return true;
        if (GetTickCount64 () - start >= static_cast<ULONGLONG> (timeoutMs))
            return false;
        MsgWaitForMultipleObjects (0, nullptr, FALSE, 50, QS_ALLINPUT);
    }
}

void PumpFor (int ms)
{
    PumpUntil ([] () { return false; }, ms);
}

LRESULT CALLBACK HostWndProc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_COMMAND && LOWORD (wp) >= kHostCtrlACommand && LOWORD (wp) <= kHostEnterCommand)
    {
        ++gAccelHits;
        return 0;
    }
    return DefWindowProcW (hwnd, msg, wp, lp);
}

// Brings the host window to the foreground so injected keyboard input lands on the plugin EDIT.
void ForceForeground (HWND target)
{
    const HWND fg = GetForegroundWindow ();
    const DWORD fgThread = fg ? GetWindowThreadProcessId (fg, nullptr) : 0;
    const DWORD myThread = GetCurrentThreadId ();
    const bool attach = fgThread != 0 && fgThread != myThread;
    if (attach)
        AttachThreadInput (myThread, fgThread, TRUE);
    BringWindowToTop (target);
    SetForegroundWindow (target);
    SetActiveWindow (target);
    SetFocus (target);
    if (attach)
        AttachThreadInput (myThread, fgThread, FALSE);
}

std::string LastLineFor (const std::string& log, const std::string& key)
{
    std::string found;
    size_t pos = 0;
    while ((pos = log.find (key, pos)) != std::string::npos)
    {
        const size_t lineStartRaw = log.rfind ('\n', pos);
        const size_t start = lineStartRaw == std::string::npos ? 0 : lineStartRaw + 1;
        size_t end = log.find ('\n', pos);
        if (end == std::string::npos)
            end = log.size ();
        found = log.substr (start, end - start);
        pos = end;
    }
    return found;
}

std::string FieldOf (const std::string& line, const std::string& key)
{
    const size_t p = line.find (key);
    if (p == std::string::npos)
        return {};
    const size_t v = p + key.size ();
    size_t end = v;
    while (end < line.size () && line[end] != ' ' && line[end] != '\r' && line[end] != '\n')
        ++end;
    return line.substr (v, end - v);
}

long long NumberFieldOf (const std::string& line, const std::string& key)
{
    const std::string value = FieldOf (line, key);
    if (value.empty ())
        return -1;
    return std::atoll (value.c_str ());
}

class TestMemStream final : public IBStream
{
public:
    std::vector<uint8_t> bytes;
    size_t pos = 0;
    size_t maxWriteBytes = static_cast<size_t> (-1);
    int refs = 1;

    TestMemStream () = default;
    explicit TestMemStream (const std::vector<uint8_t>& b) : bytes (b) {}
    tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
    {
        if (! obj)
            return kInvalidArgument;
        if (std::memcmp (iid, FUnknown::iid, 16) == 0 || std::memcmp (iid, IBStream::iid, 16) == 0)
        {
            *obj = static_cast<IBStream*> (this);
            addRef ();
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef () override { return static_cast<uint32> (++refs); }
    uint32 PLUGIN_API release () override { return static_cast<uint32> (--refs); }
    tresult PLUGIN_API read (void* buffer, int32 numBytes, int32* numBytesRead) override
    {
        if (! buffer || numBytes < 0)
            return kInvalidArgument;
        const size_t avail = pos < bytes.size () ? bytes.size () - pos : 0;
        const size_t n = std::min (static_cast<size_t> (numBytes), avail);
        if (n > 0)
            std::memcpy (buffer, bytes.data () + pos, n);
        pos += n;
        if (numBytesRead)
            *numBytesRead = static_cast<int32> (n);
        return kResultOk; // short reads still report kResultOk
    }
    tresult PLUGIN_API write (void* buffer, int32 numBytes, int32* numBytesWritten) override
    {
        if (! buffer || numBytes < 0)
            return kInvalidArgument;
        const size_t allowed =
            maxWriteBytes > pos ? std::min (maxWriteBytes - pos, static_cast<size_t> (numBytes)) : size_t (0);
        if (pos + allowed > bytes.size ())
            bytes.resize (pos + allowed);
        if (allowed > 0)
            std::memcpy (bytes.data () + pos, buffer, allowed);
        pos += allowed;
        if (numBytesWritten)
            *numBytesWritten = static_cast<int32> (allowed);
        return kResultOk;
    }
    tresult PLUGIN_API seek (int64 p, int32 mode, int64* result) override
    {
        int64 next = mode == kIBSeekSet ? p : (mode == kIBSeekCur ? static_cast<int64> (pos) + p
                                                                 : static_cast<int64> (bytes.size ()) + p);
        if (next < 0)
            return kResultFalse;
        pos = static_cast<size_t> (next);
        if (result)
            *result = next;
        return kResultOk;
    }
    tresult PLUGIN_API tell (int64* p) override
    {
        if (! p)
            return kInvalidArgument;
        *p = static_cast<int64> (pos);
        return kResultOk;
    }
};


struct ChildInfo
{
    HWND host = nullptr;
    HWND linkEdit = nullptr;
    HWND cookieEdit = nullptr;
    int edits = 0;
    int combos = 0;
    int visibleEdits = 0;
    int visibleCombos = 0;
    int visibleLinkEdits = 0;
    int visibleCookieEdits = 0;
};

BOOL CALLBACK EnumChildrenProc (HWND child, LPARAM lp)
{
    auto* info = reinterpret_cast<ChildInfo*> (lp);
    wchar_t cls[128] {};
    GetClassNameW (child, cls, 128);
    if (std::wcscmp (cls, L"NetmusicNativeHost") == 0)
        info->host = child;
    if (std::wcscmp (cls, L"Edit") == 0)
    {
        ++info->edits;
        // The link EDIT is deliberately created multiline (single-line-looking, EM_SETRECTNP centred),
        // so identify the two EDIT controls by their dialog IDs instead of the multiline style.
        const int id = GetDlgCtrlID (child);
        if (id == 101)
            info->linkEdit = child;
        else if (id == 104)
            info->cookieEdit = child;
        if (IsWindowVisible (child))
        {
            ++info->visibleEdits;
            if (child == info->linkEdit || id == 101)
                ++info->visibleLinkEdits;
            if (child == info->cookieEdit || id == 104)
                ++info->visibleCookieEdits;
        }
    }
    else if (std::wcscmp (cls, L"ComboBox") == 0)
    {
        ++info->combos;
        if (IsWindowVisible (child))
            ++info->visibleCombos;
    }
    return TRUE;
}

ChildInfo CollectChildren (HWND root)
{
    ChildInfo info;
    EnumChildWindows (root, EnumChildrenProc, reinterpret_cast<LPARAM> (&info));
    return info;
}

std::wstring Utf8ToWide (const std::string& s)
{
    if (s.empty ())
        return {};
    const int n = MultiByteToWideChar (CP_UTF8, 0, s.data (), static_cast<int> (s.size ()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring out (static_cast<size_t> (n), L'\0');
    MultiByteToWideChar (CP_UTF8, 0, s.data (), static_cast<int> (s.size ()), out.data (), n);
    return out;
}

// Minimal reader for a flat string field of config.json (used to restore the font after T05).
std::string ReadConfigJsonString (const std::filesystem::path& configPath, const std::string& key)
{
    const std::string raw = ReadFileBytes (configPath);
    const std::string needle = "\"" + key + "\"";
    const size_t pos = raw.find (needle);
    if (pos == std::string::npos)
        return {};
    const size_t colon = raw.find (':', pos + needle.size ());
    if (colon == std::string::npos)
        return {};
    const size_t q1 = raw.find ('"', colon);
    if (q1 == std::string::npos)
        return {};
    std::string out;
    for (size_t i = q1 + 1; i < raw.size (); ++i)
    {
        const char ch = raw[i];
        if (ch == '\\' && i + 1 < raw.size ())
        {
            ++i;
            out.push_back (raw[i]);
            continue;
        }
        if (ch == '"')
            break;
        out.push_back (ch);
    }
    return out;
}

int ReadConfigZoom (const std::filesystem::path& configPath)
{
    const std::string raw = ReadFileBytes (configPath);
    const size_t pos = raw.find ("\"zoom\"");
    if (pos == std::string::npos)
        return 100;
    const size_t colon = raw.find (':', pos);
    if (colon == std::string::npos)
        return 100;
    const int value = std::atoi (raw.c_str () + colon + 1);
    return value >= 80 && value <= 150 ? value : 100;
}

// Cheap fingerprint of the real .runtime/cache tree (relative path + size + mtime) used to prove
// the isolated editor test never touches the user's real cache.
std::string CacheFingerprint (const std::filesystem::path& cacheDir)
{
    std::error_code ec;
    if (! std::filesystem::exists (cacheDir, ec))
        return {};
    std::vector<std::string> entries;
    for (std::filesystem::recursive_directory_iterator it (cacheDir, ec), end; ! ec && it != end; it.increment (ec))
    {
        const std::string relPath = std::filesystem::relative (it->path (), cacheDir, ec).generic_string ();
        if (it->is_regular_file (ec))
        {
            const auto sz = std::filesystem::file_size (it->path (), ec);
            const auto mt = std::filesystem::last_write_time (it->path (), ec).time_since_epoch ().count ();
            entries.push_back (relPath + "|" + std::to_string (sz) + "|" + std::to_string (mt));
        }
        else
        {
            entries.push_back (relPath + "|dir");
        }
    }
    std::sort (entries.begin (), entries.end ());
    std::string out;
    for (const auto& e : entries)
        out += e + "\n";
    return out;
}

// Test sandbox (T01): redirects runtime data to a unique temp directory, enables the test-mode
// gate, and restores the user's clipboard, foreground window and original environment on exit.
struct TestSandbox
{
    std::filesystem::path repoRoot;
    std::filesystem::path dataDir;
    std::filesystem::path cacheDir;
    std::string realConfigBefore;
    std::string realCacheBefore;
    bool hadTestMode = false;
    std::wstring prevTestMode;
    bool hadDataDir = false;
    std::wstring prevDataDir;
    bool hadOnnxDll = false;
    std::wstring prevOnnxDll;
    HWND prevForeground = nullptr;
    struct ClipItem
    {
        UINT format = 0;
        std::string bytes; // HGLOBAL-backed formats
        bool bitmap = false;
        HBITMAP bmp = nullptr; // CF_BITMAP copy
    };
    std::vector<ClipItem> clipboard;
    bool clipboardSaved = false;

    explicit TestSandbox (const std::filesystem::path& root) : repoRoot (root)
    {
        wchar_t tmp[MAX_PATH + 1] = {};
        const DWORD n = GetTempPathW (MAX_PATH, tmp);
        std::wstring tempRoot (tmp, n);
        if (tempRoot.empty ())
            tempRoot = (repoRoot / L"build" / L"tmp").wstring () + L"\\";
        dataDir = std::filesystem::path (tempRoot) /
                  (L"netmusic-editortest-" + std::to_wstring (GetCurrentProcessId ()) + L"-" +
                   std::to_wstring (GetTickCount64 ()));
        cacheDir = dataDir / L"cache";
        std::error_code ec;
        std::filesystem::create_directories (dataDir, ec);

        realConfigBefore = ReadFileBytes (repoRoot / L".runtime" / L"config.json");
        realCacheBefore = CacheFingerprint (repoRoot / L".runtime" / L"cache");

        // Seed the isolated data dir with the user's real config so the dynamic zoom assertions
        // actually exercise the configured zoom (e.g. 120%) and login state the user runs with.
        if (! realConfigBefore.empty ())
            WriteTextFile (dataDir / L"config.json", realConfigBefore);

        prevForeground = GetForegroundWindow ();
        SaveClipboard ();

        const EnvSnapshot tm = ReadEnvSnapshot (L"NETMUSIC_EDITOR_TEST");
        hadTestMode = tm.existed;
        prevTestMode = tm.value;
        const EnvSnapshot dd = ReadEnvSnapshot (L"NETMUSIC_DATA_DIR");
        hadDataDir = dd.existed;
        prevDataDir = dd.value;
        const EnvSnapshot od = ReadEnvSnapshot (L"NETMUSIC_ONNXRUNTIME_DLL");
        hadOnnxDll = od.existed;
        prevOnnxDll = od.value;

        SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", L"1");
        SetEnvironmentVariableW (L"NETMUSIC_DATA_DIR", dataDir.wstring ().c_str ());
    }

    ~TestSandbox ()
    {
        if (hadTestMode)
            SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", prevTestMode.c_str ());
        else
            SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", nullptr);
        if (hadDataDir)
            SetEnvironmentVariableW (L"NETMUSIC_DATA_DIR", prevDataDir.c_str ());
        else
            SetEnvironmentVariableW (L"NETMUSIC_DATA_DIR", nullptr);
        if (hadOnnxDll)
            SetEnvironmentVariableW (L"NETMUSIC_ONNXRUNTIME_DLL", prevOnnxDll.c_str ());
        else
            SetEnvironmentVariableW (L"NETMUSIC_ONNXRUNTIME_DLL", nullptr);
        RestoreClipboard ();
        for (auto& item : clipboard)
        {
            if (item.bmp)
            {
                DeleteObject (item.bmp);
                item.bmp = nullptr;
            }
        }
        if (prevForeground && IsWindow (prevForeground))
        {
            const DWORD fgThread = GetWindowThreadProcessId (prevForeground, nullptr);
            const DWORD myThread = GetCurrentThreadId ();
            const bool attach = fgThread != 0 && fgThread != myThread;
            if (attach)
                AttachThreadInput (myThread, fgThread, TRUE);
            SetForegroundWindow (prevForeground);
            if (attach)
                AttachThreadInput (myThread, fgThread, FALSE);
        }
        std::error_code ec;
        std::filesystem::remove_all (dataDir, ec);
    }

    struct EnvSnapshot
    {
        bool existed = false;
        std::wstring value;
    };

    static EnvSnapshot ReadEnvSnapshot (const wchar_t* name)
    {
        EnvSnapshot snap;
        wchar_t buf[4096] = {};
        SetLastError (ERROR_SUCCESS);
        const DWORD n = GetEnvironmentVariableW (name, buf, 4096);
        if (n > 0 && n < 4096)
        {
            snap.existed = true;
            snap.value.assign (buf, n);
        }
        else
        {
            // Distinguish "set to empty" from "not set" so the restore is exact.
            snap.existed = GetLastError () != ERROR_ENVVAR_NOT_FOUND;
        }
        return snap;
    }

    void SaveClipboard ()
    {
        if (! OpenClipboard (nullptr))
            return;
        clipboard.clear ();
        UINT fmt = 0;
        while ((fmt = EnumClipboardFormats (fmt)) != 0)
        {
            if (fmt == CF_BITMAP)
            {
                HBITMAP src = static_cast<HBITMAP> (GetClipboardData (CF_BITMAP));
                if (! src)
                    continue;
                HBITMAP copy = static_cast<HBITMAP> (CopyImage (src, IMAGE_BITMAP, 0, 0, 0));
                if (! copy)
                    continue;
                ClipItem item;
                item.format = fmt;
                item.bitmap = true;
                item.bmp = copy;
                clipboard.push_back (item);
                continue;
            }
            // Handle-based formats other than HGLOBAL are not snapshotted.
            if (fmt == CF_PALETTE || fmt == CF_ENHMETAFILE || fmt == CF_METAFILEPICT || fmt == CF_OWNERDISPLAY)
                continue;
            if (fmt >= CF_DSPBITMAP && fmt <= CF_DSPENHMETAFILE)
                continue;
            HANDLE h = GetClipboardData (fmt);
            if (! h)
                continue;
            const SIZE_T size = GlobalSize (h);
            if (size == 0)
                continue;
            const void* ptr = GlobalLock (h);
            if (! ptr)
                continue;
            ClipItem item;
            item.format = fmt;
            item.bytes.assign (static_cast<const char*> (ptr), size);
            GlobalUnlock (h);
            clipboard.push_back (std::move (item));
        }
        clipboardSaved = true;
        CloseClipboard ();
    }

    void RestoreClipboard ()
    {
        if (! clipboardSaved)
            return;
        if (! OpenClipboard (nullptr))
            return;
        EmptyClipboard ();
        for (auto& item : clipboard)
        {
            if (item.bitmap && item.bmp)
            {
                if (! SetClipboardData (item.format, item.bmp))
                    DeleteObject (item.bmp);
                item.bmp = nullptr;
                continue;
            }
            HGLOBAL h = GlobalAlloc (GMEM_MOVEABLE | GMEM_ZEROINIT, item.bytes.size ());
            if (! h)
                continue;
            if (void* dst = GlobalLock (h))
            {
                std::memcpy (dst, item.bytes.data (), item.bytes.size ());
                GlobalUnlock (h);
                if (! SetClipboardData (item.format, h))
                    GlobalFree (h);
            }
            else
            {
                GlobalFree (h);
            }
        }
        CloseClipboard ();
        clipboard.clear ();
        clipboardSaved = false;
    }
};

} // namespace

int main ()
{
    SetConsoleOutputCP (CP_UTF8);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW (GetCommandLineW (), &argc);
    wchar_t exeBuf[4096] {};
    const DWORD exeLen = GetModuleFileNameW (nullptr, exeBuf, static_cast<DWORD> (sizeof exeBuf / sizeof exeBuf[0]));
    const std::filesystem::path exePath (std::wstring (exeBuf, exeLen));
    const std::filesystem::path repoRoot = exePath.parent_path ().parent_path ();
    std::filesystem::path pluginPath =
        (argc > 1) ? std::filesystem::path (argv[1])
                   : repoRoot / L"dist" / L"Netmusic.vst3" / L"Contents" / L"x86_64-win" / L"Netmusic.vst3";
    if (argv)
        LocalFree (argv);
    pluginPath = std::filesystem::absolute (pluginPath);
    std::printf ("[editortest] plugin: %s\n", WideToUtf8 (pluginPath.wstring ()).c_str ());

    // Isolated runtime data dir + test-mode gate (T01): the real .runtime/config.json and cache
    // tree are never read or written by the test; clipboard and foreground are restored on exit.
    TestSandbox sandbox (repoRoot);
    // Initial zoom is read before the plugin starts (from the seeded isolated config).
    const int initialZoom = ReadConfigZoom (sandbox.dataDir / L"config.json");

    // T09: stage a copy of onnxruntime.dll inside the isolated data dir and make the plugin load
    // that copy; after ExitDll the copy must be unlocked (FreeLibrary no longer holds it open).
    const std::filesystem::path t09RuntimeDir = sandbox.dataDir / L"_t09_runtime";
    const std::filesystem::path t09Dll = t09RuntimeDir / L"onnxruntime.dll";
    const std::filesystem::path t09DllSrc = exePath.parent_path () / L"onnxruntime.dll";
    std::error_code t09Ec;
    std::filesystem::create_directories (t09RuntimeDir, t09Ec);
    t09Ec.clear ();
    std::filesystem::copy_file (t09DllSrc, t09Dll, std::filesystem::copy_options::overwrite_existing, t09Ec);
    const bool t09CopyOk = ! t09Ec && std::filesystem::exists (t09Dll, t09Ec);
    check (t09CopyOk, "T09: staged onnxruntime.dll copy for unload test");
    if (t09CopyOk)
        SetEnvironmentVariableW (L"NETMUSIC_ONNXRUNTIME_DLL", t09Dll.wstring ().c_str ());
    // A loaded DLL stays readable, but an exclusive read/write open fails with a sharing
    // violation until FreeLibrary drops the loader's reference.
    auto t09ExclusiveOpen = [] (const std::filesystem::path& p) {
        HANDLE h = CreateFileW (p.c_str (), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return false;
        CloseHandle (h);
        return true;
    };

    const std::filesystem::path logPath = repoRoot / L"build" / L"editortest-bridge.log";
    std::error_code ec;
    std::filesystem::remove (logPath, ec);
    SetEnvironmentVariableW (L"NETMUSIC_BRIDGE_LOG", logPath.wstring ().c_str ());

    const std::filesystem::path snapshotPath = repoRoot / L"build" / L"native-ui-snapshot.png";
    std::filesystem::remove (snapshotPath, ec);
    SetEnvironmentVariableW (L"NETMUSIC_SNAPSHOT", snapshotPath.wstring ().c_str ());

    if (FAILED (OleInitialize (nullptr)))
    {
        std::printf ("  FAIL  OleInitialize\n");
        return 1;
    }

    HMODULE mod = LoadLibraryW (pluginPath.c_str ());
    if (! mod)
    {
        std::printf ("  FAIL  LoadLibrary error %lu\n", GetLastError ());
        return 1;
    }

    using InitDllProc = bool (*) ();
    using ExitDllProc = bool (*) ();
    using GetFactoryProc = IPluginFactory* (*) ();

    auto initDll = reinterpret_cast<InitDllProc> (GetProcAddress (mod, "InitDll"));
    auto exitDll = reinterpret_cast<ExitDllProc> (GetProcAddress (mod, "ExitDll"));
    auto getFactory = reinterpret_cast<GetFactoryProc> (GetProcAddress (mod, "GetPluginFactory"));
    check (initDll && exitDll && getFactory, "plugin exports InitDll/ExitDll/GetPluginFactory");
    if (! initDll || ! exitDll || ! getFactory)
        return 2;
    check (initDll (), "InitDll()");

    IPluginFactory* factory = getFactory ();
    check (factory != nullptr, "GetPluginFactory() != null");
    if (! factory)
        return 3;

    TUID audioUid {};
    bool foundClass = false;
    const int32 numClasses = factory->countClasses ();
    for (int32 i = 0; i < numClasses; ++i)
    {
        PClassInfo ci {};
        if (factory->getClassInfo (i, &ci) == kResultOk && std::strcmp (ci.category, kVstAudioEffectClass) == 0)
        {
            std::memcpy (audioUid, ci.cid, sizeof (TUID));
            foundClass = true;
            break;
        }
    }
    check (foundClass, "audio effect class found in factory");
    IComponent* comp = nullptr;
    if (foundClass)
        factory->createInstance (audioUid, IComponent::iid, reinterpret_cast<void**> (&comp));
    check (comp != nullptr, "createInstance(IComponent)");
    if (! comp)
        return 4;
    check (comp->initialize (nullptr) == kResultOk, "IComponent::initialize");

    IEditController* ctrl = nullptr;
    comp->queryInterface (IEditController::iid, reinterpret_cast<void**> (&ctrl));
    check (ctrl != nullptr, "IEditController available");
    if (! ctrl)
        return 5;

    IPlugView* view = ctrl->createView ("editor");
    check (view != nullptr, "IEditController::createView(\"editor\")");
    if (! view)
        return 6;
    check (view->isPlatformTypeSupported (kPlatformTypeHWND) == kResultTrue,
           "isPlatformTypeSupported(kPlatformTypeHWND)");
    check (view->canResize () == kResultTrue, "canResize()");

    ViewRect size {};
    const bool sizeOk = view->getSize (&size) == kResultOk && size.right - size.left >= 560 &&
                        size.bottom - size.top >= 460;
    std::printf ("[editortest] view size: %dx%d\n", static_cast<int> (size.right - size.left),
                 static_cast<int> (size.bottom - size.top));
    check (sizeOk, "getSize() >= 560x460");

    ViewRect constrained {0, 0, 100, 100};
    view->checkSizeConstraint (&constrained);
    check (constrained.right - constrained.left >= 560 && constrained.bottom - constrained.top >= 460,
           "checkSizeConstraint() clamps to >= 560x460");

    WNDCLASSEXW wc {};
    wc.cbSize = sizeof (wc);
    wc.lpfnWndProc = &HostWndProc;
    wc.hInstance = GetModuleHandleW (nullptr);
    wc.hCursor = LoadCursorW (nullptr, IDC_ARROW);
    wc.lpszClassName = L"NetmusicEditorTestHost";
    RegisterClassExW (&wc);
    HWND hwnd = CreateWindowExW (0, L"NetmusicEditorTestHost", L"Netmusic editortest", WS_OVERLAPPEDWINDOW,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr, nullptr, GetModuleHandleW (nullptr),
                                 nullptr);
    check (hwnd != nullptr, "Win32 host window created");
    if (! hwnd)
        return 7;
    gHostWnd = hwnd;
    ACCEL hostAccel[4] {};
    hostAccel[0].fVirt = FCONTROL | FVIRTKEY;
    hostAccel[0].key = 'A';
    hostAccel[0].cmd = kHostCtrlACommand;
    hostAccel[1].fVirt = FVIRTKEY;
    hostAccel[1].key = VK_BACK;
    hostAccel[1].cmd = kHostBackCommand;
    hostAccel[2].fVirt = FVIRTKEY;
    hostAccel[2].key = VK_DELETE;
    hostAccel[2].cmd = kHostDeleteCommand;
    hostAccel[3].fVirt = FVIRTKEY;
    hostAccel[3].key = VK_RETURN;
    hostAccel[3].cmd = kHostEnterCommand;
    gHostAccel = CreateAcceleratorTableW (hostAccel, 4);
    ShowWindow (hwnd, SW_SHOW);
    UpdateWindow (hwnd);

    const tresult attachResult = view->attached (hwnd, kPlatformTypeHWND);
    check (attachResult == kResultOk, "view->attached(HWND)");

    RECT client {};
    GetClientRect (hwnd, &client);
    ViewRect hostRect {0, 0, client.right - client.left, client.bottom - client.top};
    check (view->onSize (&hostRect) == kResultOk, "view->onSize()");

    auto readLog = [&] () { return ReadFileBytes (logPath); };
    const bool rendered = PumpUntil (
        [&] () {
            const std::string log = readLog ();
            return log.find ("event=native-ready") != std::string::npos &&
                   log.find ("event=layout") != std::string::npos &&
                   log.find ("event=fonts") != std::string::npos;
        },
        20000);
    check (rendered, "native UI rendered (native-ready + layout + fonts logged)");

    const std::string log = readLog ();
    std::printf ("[editortest] bridge log:\n%s\n", log.empty () ? "(empty)\n" : log.c_str ());
    const std::string createLine = LastLineFor (log, "event=native-create");
    const std::string readyLine = LastLineFor (log, "event=native-ready");
    const std::string layoutLine = LastLineFor (log, "event=layout");
    const std::string fontsLine = LastLineFor (log, "event=fonts");
    const std::string controlsLine = LastLineFor (log, "event=controls");
    const std::string snapshotLine = LastLineFor (log, "event=snapshot");
    check (! createLine.empty (), "native window created");
    check (! readyLine.empty (), "first frame rendered (native-ready)");

    const long long layoutWidth = NumberFieldOf (layoutLine, "width=");
    const long long layoutHeight = NumberFieldOf (layoutLine, "height=");
    check (layoutWidth > 0 && layoutHeight > 0, "layout has positive width/height");
    std::printf ("[editortest] layout: %lldx%lld\n", layoutWidth, layoutHeight);

    const std::vector<std::wstring> fonts = Netmusic::Fonts::List ();
    check (! fonts.empty (), "EnumFontFamiliesExW returned font families");
    const std::string sampleFonts = fonts.empty ()
                                        ? std::string ()
                                        : WideToUtf8 (fonts[0]) + ", " +
                                              WideToUtf8 (fonts[fonts.size () / 2]) + ", " +
                                              WideToUtf8 (fonts.back ());
    std::printf ("[editortest] fonts: %zu (%s)\n", fonts.size (), sampleFonts.c_str ());
    check (NumberFieldOf (fontsLine, "count=") == static_cast<long long> (fonts.size ()),
           "native UI enumerates the same font list");
    check (controlsLine.find ("edit=2") != std::string::npos && controlsLine.find ("combo=2") != std::string::npos,
           "native controls created (2 Edit + 2 ComboBox)");

    // D2D text must resolve the GDI face name (EnumFontFamiliesExW lists weight-specific faces
    // such as "MiSans Heavy") to the DirectWrite family + weight; otherwise CreateTextFormat
    // silently falls back to the default font and D2D text differs from the native EDIT controls.
    {
        const std::string ffLine = LastLineFor (log, "event=font-family");
        check (! ffLine.empty (), "GDI font face resolution logged (event=font-family)");
        const std::string ffResolved = FieldOf (ffLine, "resolved=");
        const std::string ffWeight = FieldOf (ffLine, "weight=");
        const std::size_t reqPos = ffLine.find ("requested=");
        std::string ffRequested =
            reqPos == std::string::npos ? std::string () : ffLine.substr (reqPos + 10);
        while (! ffRequested.empty () && (ffRequested.back () == '\r' || ffRequested.back () == '\n'))
            ffRequested.pop_back ();
        if (ffRequested == "MiSans Heavy")
            check (ffResolved == "MiSans" && ffWeight == "900",
                   "GDI face MiSans Heavy resolves to DirectWrite family MiSans at weight 900");
        else
            check (! ffResolved.empty () && ! ffWeight.empty (),
                   "configured face resolves to a DirectWrite family + weight");
    }

    ChildInfo children = CollectChildren (hwnd);
    check (children.host != nullptr, "native UI child window present");
    check (children.edits == 2, "two native EDIT controls exist");
    check (children.combos == 2, "two native ComboBox controls exist");
    check (children.visibleLinkEdits == 1 && children.visibleCookieEdits == 0,
           "link EDIT visible, cookie EDIT hidden while settings closed");

    if (children.host)
    {
        HWND linkEdit = children.linkEdit;
        const std::wstring keptUrl = L"https://music.163.com/song?id=1333340512";
        if (linkEdit)
            SetWindowTextW (linkEdit, keptUrl.c_str ());
        SendMessageW (children.host, kMsgOpenSettings, 1, 0);
        PumpFor (500);
        children = CollectChildren (hwnd);
        check (children.visibleCookieEdits == 1 && children.visibleLinkEdits == 0,
               "settings drawer hides the native URL EDIT so it cannot paint over the drawer");
        if (linkEdit)
        {
            wchar_t buf[256] {};
            GetWindowTextW (linkEdit, buf, 256);
            check (std::wstring (buf) == keptUrl, "opening settings keeps the typed URL text");
            HRGN rgn = CreateRectRgn (0, 0, 0, 0);
            const int rt = GetWindowRgn (linkEdit, rgn);
            DeleteObject (rgn);
            check (rt == ERROR, "URL EDIT carries no window region (region clipping is gone)");
            SendMessageW (children.host, kMsgSnapshot, 0, 0);
            const std::string openWithUrlPng = ReadFileBytes (snapshotPath);
            SetWindowTextW (linkEdit, L"");
            SendMessageW (children.host, kMsgSnapshot, 0, 0);
            const std::string openEmptyPng = ReadFileBytes (snapshotPath);
            SetWindowTextW (linkEdit, keptUrl.c_str ());
            check (! openWithUrlPng.empty () && openWithUrlPng != openEmptyPng,
                   "URL text is rendered by Direct2D while the drawer hides the native EDIT");
        }

        // Font combo dropdown: mouse wheel must scroll the open list (both when the wheel reaches
        // the focused combo and when it is routed to the dropdown list window).
        HWND comboFont = linkEdit ? GetDlgItem (children.host, 103) : nullptr;
        check (comboFont != nullptr, "font ComboBox control found by dialog id");
        if (comboFont)
        {
            const LPARAM clickPt = MAKELPARAM (6, 6);
            SendMessageW (comboFont, WM_LBUTTONDOWN, MK_LBUTTON, clickPt);
            SendMessageW (comboFont, WM_LBUTTONUP, 0, clickPt);
            PumpFor (160);
            COMBOBOXINFO info {};
            info.cbSize = sizeof (info);
            SendMessageW (comboFont, CB_GETCOMBOBOXINFO, 0, reinterpret_cast<LPARAM> (&info));
            check (info.hwndList != nullptr, "font ComboBox dropdown list opened");
            if (info.hwndList)
            {
                const int before =
                    static_cast<int> (SendMessageW (info.hwndList, LB_GETTOPINDEX, 0, 0));
                SendMessageW (comboFont, WM_MOUSEWHEEL, MAKEWPARAM (0, -WHEEL_DELTA), 0);
                PumpFor (40);
                const int afterCombo =
                    static_cast<int> (SendMessageW (info.hwndList, LB_GETTOPINDEX, 0, 0));
                check (afterCombo > before, "wheel over the font ComboBox scrolls its open list");
                SendMessageW (info.hwndList, WM_MOUSEWHEEL, MAKEWPARAM (0, WHEEL_DELTA), 0);
                PumpFor (40);
                const int afterList =
                    static_cast<int> (SendMessageW (info.hwndList, LB_GETTOPINDEX, 0, 0));
                check (afterList < afterCombo,
                       "wheel over the dropdown list scrolls the font list back up");
                SendMessageW (comboFont, WM_KEYDOWN, VK_ESCAPE, 0);
                PumpFor (120);
            }
        }

        SendMessageW (children.host, kMsgOpenSettings, 0, 0);
        PumpFor (500);
        children = CollectChildren (hwnd);
        check (children.visibleLinkEdits == 1 && children.visibleCookieEdits == 0,
               "closing settings restores the link EDIT");
        if (linkEdit)
        {
            HRGN rgn = CreateRectRgn (0, 0, 0, 0);
            const int rt = GetWindowRgn (linkEdit, rgn);
            DeleteObject (rgn);
            check (rt == ERROR, "closing settings leaves the URL EDIT unclipped");
            wchar_t buf[256] {};
            GetWindowTextW (linkEdit, buf, 256);
            check (std::wstring (buf) == keptUrl, "closing settings preserves the URL text");
            SetWindowTextW (linkEdit, L"");
            PumpFor (20);
        }

        // The URL EDIT is hidden under the open drawer, so its visible left part is a scrim target:
        // clicking it closes the drawer and then focuses the URL EDIT at the click point.
        if (linkEdit)
        {
            SendMessageW (children.host, kMsgOpenSettings, 1, 0);
            PumpFor (500);
            children = CollectChildren (hwnd);
            RECT boxRc {};
            GetWindowRect (linkEdit, &boxRc);
            POINT pt {(boxRc.left + boxRc.right) / 2 - 240, (boxRc.top + boxRc.bottom) / 2};
            ScreenToClient (children.host, &pt);
            SetFocus (children.host);
            SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM (pt.x, pt.y));
            SendMessageW (children.host, WM_LBUTTONUP, 0, MAKELPARAM (pt.x, pt.y));
            PumpFor (500);
            children = CollectChildren (hwnd);
            check (children.visibleCookieEdits == 0 && children.visibleLinkEdits == 1,
                   "clicking the URL box under the drawer scrim closes the drawer");
            check (GetFocus () == children.linkEdit,
                   "clicking the URL box while the drawer is open focuses the URL EDIT");
        }
    }

    // URL input: the native EDIT fills the box interior (large click target), and clicks on the
    // remaining prefix/padding are handled by the box hit test which focuses + places the caret.
    if (children.host && children.linkEdit)
    {
        RECT linkRc {};
        GetWindowRect (children.linkEdit, &linkRc);
        const int linkW = static_cast<int> (linkRc.right - linkRc.left);
        const int linkH = static_cast<int> (linkRc.bottom - linkRc.top);
        check (linkH >= 28 && linkW >= 400, "URL EDIT fills the box (native hit target >= 28px tall)");
        std::printf ("[editortest] link EDIT rect: %dx%d px\n", linkW, linkH);

        const LONG_PTR linkStyle = GetWindowLongPtrW (children.linkEdit, GWL_STYLE);
        check ((linkStyle & ES_MULTILINE) != 0 && (linkStyle & ES_AUTOHSCROLL) != 0 &&
                   (linkStyle & ES_WANTRETURN) == 0,
               "URL EDIT uses single-line-looking multiline style (no wrap / no return)");
        RECT fmtRect {};
        SendMessageW (children.linkEdit, EM_GETRECT, 0, reinterpret_cast<LPARAM> (&fmtRect));
        check (fmtRect.left >= 6 && fmtRect.top >= 3,
               "URL EDIT formatting rect adds left margin + vertical centring");
        std::printf ("[editortest] link EDIT fmt: left=%ld top=%ld right=%ld bottom=%ld\n", fmtRect.left,
                     fmtRect.top, fmtRect.right, fmtRect.bottom);
        SetWindowTextW (children.linkEdit,
                        L"https://music.163.com/song?id=1333340512&userid=1234567890&from=plugin&extra=abcdefghijklmnopqrstuvwxyz");
        const long long lineCount =
            static_cast<long long> (SendMessageW (children.linkEdit, EM_GETLINECOUNT, 0, 0));
        check (lineCount == 1, "long URL stays on a single line (no wrapping)");
        SetWindowTextW (children.linkEdit, L"");
        PumpFor (20);

        // Hovering the clickable URL box (native EDIT area) draws the accent hover glow; moving
        // away removes it again.
        {
            POINT oldCur {};
            GetCursorPos (&oldCur);
            SendMessageW (children.host, kMsgSnapshot, 0, 0);
            const std::string idlePng = ReadFileBytes (snapshotPath);
            RECT er {};
            GetWindowRect (children.linkEdit, &er);
            SetCursorPos ((er.left + er.right) / 2, (er.top + er.bottom) / 2);
            SendMessageW (children.linkEdit, WM_MOUSEMOVE, 0, 0);
            PumpFor (30);
            SendMessageW (children.host, kMsgSnapshot, 0, 0);
            const std::string hoverPng = ReadFileBytes (snapshotPath);
            check (! idlePng.empty () && hoverPng != idlePng,
                   "hovering the URL box (over the EDIT) renders the accent glow");
            POINT away {400, 300};
            ClientToScreen (children.host, &away);
            SetCursorPos (away.x, away.y);
            SendMessageW (children.linkEdit, WM_MOUSELEAVE, 0, 0);
            PumpFor (30);
            SendMessageW (children.host, kMsgSnapshot, 0, 0);
            const std::string clearedPng = ReadFileBytes (snapshotPath);
            check (clearedPng == idlePng, "leaving the URL box removes the hover glow");
            SetCursorPos (oldCur.x, oldCur.y);
        }

        SetFocus (children.host);
        const LPARAM padPoint = MAKELPARAM (30, 80); // URL prefix strip, outside the EDIT
        SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, padPoint);
        SendMessageW (children.host, WM_LBUTTONUP, 0, padPoint);
        PumpFor (30);
        check (GetFocus () == children.linkEdit, "clicking URL box prefix/padding focuses the link EDIT");

        SetWindowTextW (children.linkEdit, L"https://music.163.com/song?id=1333340512");
        SendMessageW (children.linkEdit, EM_SETSEL, 0, 0);
        SendMessageW (children.linkEdit, WM_CHAR, 0x01, 0); // translated Ctrl+A fallback
        DWORD selStart = 0, selEnd = 0;
        SendMessageW (children.linkEdit, EM_GETSEL, reinterpret_cast<WPARAM> (&selStart),
                      reinterpret_cast<LPARAM> (&selEnd));
        check (selStart == 0 && selEnd == 40, "Ctrl+A in the URL EDIT selects the whole link");

        // Regress FL Studio stealing Ctrl+A in its message loop: the host loop runs
        // TranslateAccelerator on the Ctrl+A chord before dispatching; the plugin's thread
        // WH_KEYBOARD hook must swallow the chord while the EDIT is focused and select all locally.
        ForceForeground (gHostWnd);
        const bool fgOk = GetForegroundWindow () == gHostWnd;
        check (fgOk, "host window foreground for injected Ctrl+A test");
        if (fgOk)
        {
            SetWindowTextW (children.linkEdit, L"https://music.163.com/song?id=1333340512");
            SetFocus (children.linkEdit);
            SendMessageW (children.linkEdit, EM_SETSEL, 0, 0);
            gAccelHits = 0;
            PumpFor (60);
            INPUT inputs[4] {};
            inputs[0].type = INPUT_KEYBOARD;
            inputs[0].ki.wVk = VK_CONTROL;
            inputs[1].type = INPUT_KEYBOARD;
            inputs[1].ki.wVk = 'A';
            inputs[2].type = INPUT_KEYBOARD;
            inputs[2].ki.wVk = 'A';
            inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
            inputs[3].type = INPUT_KEYBOARD;
            inputs[3].ki.wVk = VK_CONTROL;
            inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput (4, inputs, sizeof (INPUT));
            PumpFor (150);
            DWORD hostStart = 0, hostEnd = 0;
            SendMessageW (children.linkEdit, EM_GETSEL, reinterpret_cast<WPARAM> (&hostStart),
                          reinterpret_cast<LPARAM> (&hostEnd));
            check (hostStart == 0 && hostEnd == 40,
                   "Ctrl+A selects all while host accelerator table would steal it");
            check (gAccelHits == 0, "plugin swallows Ctrl+A before host accelerator fires");

            auto sendKey = [&] (WORD vk) {
                INPUT ev[2] {};
                ev[0].type = INPUT_KEYBOARD;
                ev[0].ki.wVk = vk;
                ev[1].type = INPUT_KEYBOARD;
                ev[1].ki.wVk = vk;
                ev[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput (2, ev, sizeof (INPUT));
            };
            auto editText = [&] () {
                return WideToUtf8 ([&] () {
                    const int n = GetWindowTextLengthW (children.linkEdit);
                    std::wstring t (static_cast<size_t> (n) + 1, L'\0');
                    const int got = GetWindowTextW (children.linkEdit, t.data (), n + 1);
                    t.resize (static_cast<size_t> (got));
                    return t;
                } ());
            };

            // Backspace / Delete / Enter would also be stolen by the host accelerator table; the
            // thread WH_KEYBOARD hook replays them on the focused EDIT locally.
            SetWindowTextW (children.linkEdit, L"abcd");
            SetFocus (children.linkEdit);
            SendMessageW (children.linkEdit, EM_SETSEL, 4, 4);
            gAccelHits = 0;
            PumpFor (40);
            sendKey (VK_BACK);
            PumpFor (120);
            check (editText () == "abc", "Backspace deletes text while host accelerator table would steal it");
            check (gAccelHits == 0, "plugin swallows Backspace before host accelerator fires");

            SendMessageW (children.linkEdit, EM_SETSEL, 0, 0);
            gAccelHits = 0;
            PumpFor (40);
            sendKey (VK_DELETE);
            PumpFor (120);
            check (editText () == "bc", "Delete removes the character at the caret");
            check (gAccelHits == 0, "plugin swallows Delete before host accelerator fires");

            SetWindowTextW (children.linkEdit, L"not-a-link");
            SetFocus (children.linkEdit);
            gAccelHits = 0;
            PumpFor (40);
            sendKey (VK_RETURN);
            const bool resolved = PumpUntil (
                [&] () { return readLog ().find ("event=fetchResult ok=0") != std::string::npos; }, 5000);
            check (resolved, "Enter in the URL EDIT triggers resolve");
            check (gAccelHits == 0, "plugin swallows Enter before host accelerator fires");
            SendMessageW (children.linkEdit, WM_KEYDOWN, VK_ESCAPE, 0); // hide the resolve banner again
            PumpFor (40);
        }
        SetWindowTextW (children.linkEdit, L"");
        PumpFor (20);
    }

    // ---- Shared real-UI helpers (T14): layout rect lookup, real mouse clicks on rendered
    // buttons, and real IComponent::setState track restore (no track/beat test message hooks). ----
    auto layoutNow = [&] (HWND target = nullptr) -> std::string {
        HWND h = target ? target : children.host;
        const size_t before = readLog ().size ();
        SendMessageW (h, kMsgLayoutRects, 0, 0);
        const std::string full = readLog ();
        const std::string tail = full.size () > before ? full.substr (before) : std::string ();
        std::string l = LastLineFor (tail, "event=layout-rects");
        while (! l.empty () && (l.back () == '\r' || l.back () == '\n'))
            l.pop_back ();
        return l;
    };
    auto rectField = [] (const std::string& line, const char* key, double out[4]) -> bool {
        out[0] = out[1] = out[2] = out[3] = 0.0;
        const std::string s = FieldOf (line, std::string (" ") + key + "=");
        return std::sscanf (s.c_str (), "%lf,%lf,%lf,%lf", &out[0], &out[1], &out[2], &out[3]) == 4;
    };
    auto rectFieldOk = [&rectField] (const std::string& line, const char* key) -> bool {
        double r[4] = {0, 0, 0, 0};
        return rectField (line, key, r) && r[2] > r[0] + 0.5 && r[3] > r[1] + 0.5;
    };
    auto clickRectInLine = [&] (HWND host, const std::string& line, const char* rectKey, bool drawerItem) -> bool {
        if (! host || line.empty ())
            return false;
        double r[4] = {0, 0, 0, 0};
        if (! rectField (line, rectKey, r) || r[2] <= r[0] || r[3] <= r[1])
            return false;
        int pxW = 0, pxH = 0;
        std::sscanf (FieldOf (line, "px=").c_str (), "%dx%d", &pxW, &pxH);
        const double dipW = std::strtod (FieldOf (line, " w=").c_str (), nullptr);
        const double scale = (dipW > 0.0 && pxW > 0) ? static_cast<double> (pxW) / dipW : 1.0;
        const double dx = drawerItem ? std::strtod (FieldOf (line, " drawerDx=").c_str (), nullptr) : 0.0;
        const double scroll = (drawerItem && std::strcmp (rectKey, "drawerClose") != 0)
                                  ? std::strtod (FieldOf (line, " drawerScroll=").c_str (), nullptr)
                                  : 0.0;
        const int cx = static_cast<int> (std::lround (((r[0] + r[2]) * 0.5 + dx) * scale));
        const int cy = static_cast<int> (std::lround (((r[1] + r[3]) * 0.5 - scroll) * scale));
        if (pxW <= 0 || pxH <= 0 || cx < 0 || cy < 0 || cx >= pxW || cy >= pxH)
            return false;
        const LPARAM pt = MAKELPARAM (cx, cy);
        SendMessageW (host, WM_LBUTTONDOWN, MK_LBUTTON, pt);
        SendMessageW (host, WM_LBUTTONUP, 0, pt);
        PumpFor (40);
        return true;
    };
    auto drawerAnimVal = [&] (const std::string& line) {
        return std::strtod (FieldOf (line, " drawerAnim=").c_str (), nullptr);
    };
    auto openDrawerReal = [&] () -> bool {
        if (! children.host)
            return false;
        PumpUntil ([&] () { return drawerAnimVal (layoutNow ()) <= 1e-6; }, 3000);
        if (FieldOf (layoutNow (), " settingsOpen=") != "1")
            clickRectInLine (children.host, layoutNow (), "settings", false);
        const bool openOk = PumpUntil ([&] () {
            const std::string l = layoutNow ();
            return FieldOf (l, " settingsOpen=") == "1" && drawerAnimVal (l) >= 0.999999;
        }, 5000);
        // DrawerControlsReady() also requires !animating; wait until editCookie is actually placed & shown.
        HWND ck = GetDlgItem (children.host, 104);
        PumpUntil ([&] () { return OwnWindowShown (ck); }, 2000);
        PumpFor (40);
        return openOk && OwnWindowShown (ck);
    };
    auto closeDrawerReal = [&] () -> bool {
        if (! children.host)
            return false;
        if (FieldOf (layoutNow (), " settingsOpen=") == "1")
        {
            PumpUntil ([&] () { return drawerAnimVal (layoutNow ()) >= 0.999; }, 3000);
            clickRectInLine (children.host, layoutNow (), "drawerClose", true);
        }
        return PumpUntil ([&] () {
            const std::string l = layoutNow ();
            return FieldOf (l, " settingsOpen=") == "0" && drawerAnimVal (l) <= 0.001;
        }, 5000);
    };
    auto scrollDrawerToTopOn = [&] (HWND nativeHost) {
        for (int i = 0; i < 12; ++i)
        {
            const std::string l = layoutNow (nativeHost);
            if (std::strtod (FieldOf (l, " drawerScroll=").c_str (), nullptr) <= 0.5)
                break;
            SendMessageW (nativeHost, WM_MOUSEWHEEL, MAKEWPARAM (0, WHEEL_DELTA), 0);
            PumpFor (25);
        }
        PumpFor (30);
    };
    auto scrollDrawerRectVisible = [&] (const char* rectKey) -> bool {
        if (! children.host)
            return false;
        PumpUntil ([&] () { return drawerAnimVal (layoutNow ()) >= 0.999999; }, 3000);
        for (int i = 0; i < 24; ++i)
        {
            const std::string l = layoutNow ();
            double r[4] = {0, 0, 0, 0}, hdr[4] = {0, 0, 0, 0};
            if (! rectField (l, rectKey, r) || ! rectField (l, "drawerHeader", hdr) || r[2] <= r[0])
                return false;
            const double scroll = std::strtod (FieldOf (l, " drawerScroll=").c_str (), nullptr);
            const double h = std::strtod (FieldOf (l, " h=").c_str (), nullptr);
            const double visTop = r[1] - scroll;
            const double visBot = r[3] - scroll;
            if (visTop >= hdr[3] + 0.5 && visBot <= h - 0.5)
                return clickRectInLine (children.host, l, rectKey, true);
            if (visTop < hdr[3] + 0.5)
                SendMessageW (children.host, WM_MOUSEWHEEL, MAKEWPARAM (0, WHEEL_DELTA), 0);
            else
                SendMessageW (children.host, WM_MOUSEWHEEL, MAKEWPARAM (0, -WHEEL_DELTA), 0);
            PumpFor (30);
        }
        const std::string last = layoutNow ();
        double r[4] = {0, 0, 0, 0}, hdr[4] = {0, 0, 0, 0};
        if (! rectField (last, rectKey, r) || ! rectField (last, "drawerHeader", hdr))
            return false;
        const double scroll = std::strtod (FieldOf (last, " drawerScroll=").c_str (), nullptr);
        const double h = std::strtod (FieldOf (last, " h=").c_str (), nullptr);
        if (r[1] - scroll < hdr[3] || r[3] - scroll > h)
            return false;
        return clickRectInLine (children.host, last, rectKey, true);
    };
    auto clickQrLoginButtonReal = [&] () -> bool {
        if (! children.host)
            return false;
        PumpUntil ([&] () { return drawerAnimVal (layoutNow ()) >= 0.999; }, 3000);
        scrollDrawerToTopOn (children.host);
        const std::string l = layoutNow ();
        double r[4] = {0, 0, 0, 0}, hdr[4] = {0, 0, 0, 0};
        if (! rectField (l, "qrBtn", r) || ! rectField (l, "drawerHeader", hdr) || r[1] < hdr[3] - 0.5)
            return false;
        return clickRectInLine (children.host, l, "qrBtn", true);
    };
    auto clickQrGuideButtonReal = [&] () -> bool {
        PumpFor (30);
        return scrollDrawerRectVisible ("qrCookieBtn");
    };
    auto clickQrBtnOn = [&] (HWND nativeHost) -> bool {
        if (! nativeHost)
            return false;
        PumpUntil ([&] () { return drawerAnimVal (layoutNow (nativeHost)) >= 0.999; }, 3000);
        scrollDrawerToTopOn (nativeHost);
        const std::string l = layoutNow (nativeHost);
        double r[4] = {0, 0, 0, 0}, hdr[4] = {0, 0, 0, 0};
        if (! rectField (l, "qrBtn", r) || ! rectField (l, "drawerHeader", hdr) || r[1] < hdr[3] - 0.5)
            return false;
        return clickRectInLine (nativeHost, l, "qrBtn", true);
    };
    long long localTrackSeq = 920100;
    auto applyProjectSpecOnMain = [&] (const TestProjectTrackSpec& spec, const char* restoreNeedle) -> bool {
        if (! comp || ! children.host)
            return false;
        const size_t from = readLog ().size ();
        TestMemStream ms (BuildProjectStateBytes (spec));
        if (comp->setState (&ms) != kResultOk)
            return false;
        const bool ok = PumpUntil ([&] () { return readLog ().find (restoreNeedle, from) != std::string::npos; },
                                  5000);
        PumpFor (40);
        return ok;
    };
    auto applyLocalTrackOnMain = [&] (const std::wstring& wavInCache) -> bool {
        std::error_code ec;
        const uint64_t sz = std::filesystem::file_size (wavInCache, ec);
        if (ec)
            return false;
        TestProjectTrackSpec s;
        s.hasTrack = true;
        s.songId = ++localTrackSeq;
        s.cacheRelPath = std::filesystem::relative (wavInCache, sandbox.cacheDir, ec).generic_wstring ();
        s.fileSize = sz;
        s.bpm = 0.0;
        s.tonic = -1;
        s.analysisDone = false;
        return applyProjectSpecOnMain (s, "event=state-restore ok=1 cache=1 hasTrack=1");
    };
    // Mirrors the old beat-test postconditions through production paths: restored cached track,
    // parse -> beat page transition (logs page=1 and beat-page) and automatic StartAnalysis(false).
    auto startBeatFromLocalWav = [&] (const std::wstring& wavInCache) -> bool {
        if (! applyLocalTrackOnMain (wavInCache))
            return false;
        SendMessageW (children.host, kMsgPage, 0, 0);
        PumpFor (20);
        SendMessageW (children.host, kMsgPage, 1, 0);
        PumpFor (40);
        return true;
    };
    auto clearMainTrack = [&] () -> bool {
        const bool ok = applyProjectSpecOnMain (TestProjectTrackSpec (), "event=state-restore ok=1 cache=0 hasTrack=0");
        SendMessageW (children.host, kMsgPage, 0, 0);
        PumpFor (30);
        return ok;
    };
    std::error_code snapEc;
    const auto snapSize = std::filesystem::exists (snapshotPath, snapEc)
                              ? std::filesystem::file_size (snapshotPath, snapEc)
                              : 0;
    check (! snapshotLine.empty () && snapshotLine.find ("ok=1") != std::string::npos,
           "native UI snapshot rendered to PNG");
    check (snapSize > 1000, "native UI snapshot PNG is non-trivial");
    std::printf ("[editortest] snapshot: %s (%llu bytes)\n", WideToUtf8 (snapshotPath.wstring ()).c_str (),
                 static_cast<unsigned long long> (snapSize));

    const std::filesystem::path previewTrackDir = sandbox.cacheDir / L"_editortest_track_preview";
    const std::filesystem::path previewTrackWav = previewTrackDir / L"preview-120.wav";
    std::filesystem::remove_all (previewTrackDir, ec);
    check (TestWav::Write (previewTrackWav, 120.0, 0, false, 8.0), "preview WAV fixture written in cache");
    if (children.host && snapSize > 1000)
    {
        const std::string idlePng = ReadFileBytes (snapshotPath);
        applyLocalTrackOnMain (previewTrackWav);
        PumpFor (40);
        SendMessageW (children.host, kMsgSnapshot, 0, 0);
        const std::string activePng1 = ReadFileBytes (snapshotPath);
        PumpFor (260);
        SendMessageW (children.host, kMsgSnapshot, 0, 0);
        const std::string activePng2 = ReadFileBytes (snapshotPath);
        const std::filesystem::path activePath = repoRoot / L"build" / L"native-ui-active.png";
        WriteTextFile (activePath, activePng2);
        WriteTextFile (snapshotPath, idlePng);
        clearMainTrack ();
        check (activePng1.size () > 1000 && activePng2.size () > 1000,
               "active drop-zone snapshots rendered to PNG");
        check (activePng1 != activePng2,
               "active drop-zone diagonal stripes scroll across frames");
        std::printf ("[editortest] active snapshot: %s (%zu bytes)\n", WideToUtf8 (activePath.wstring ()).c_str (),
                     activePng2.size ());
    }

    // Drop zone single click copies the cached audio file to the clipboard (CF_HDROP) instead of
    // starting an OLE drag; track restored from a real file in the isolated cache directory.
    if (children.host)
    {
        check (applyLocalTrackOnMain (previewTrackWav), "preview cached track restored via setState");
        const size_t infoFrom = readLog ().size ();
        SendMessageW (children.host, kMsgProjectStateInfo, 0, 0);
        const std::string infoLine = LastLineFor (readLog ().substr (infoFrom), "event=project-state-info");
        double dropR[4] = {0, 0, 0, 0};
        std::sscanf (FieldOf (infoLine, " drop=").c_str (), "%lf,%lf,%lf,%lf",
                     &dropR[0], &dropR[1], &dropR[2], &dropR[3]);
        const LPARAM dropPoint = MAKELPARAM (static_cast<int> (std::lround ((dropR[0] + dropR[2]) * 0.5)),
                                             static_cast<int> (std::lround ((dropR[1] + dropR[3]) * 0.5)));
        const size_t clickFrom = readLog ().size ();
        SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, dropPoint);
        SendMessageW (children.host, WM_LBUTTONUP, 0, dropPoint);
        PumpFor (60);
        const std::string clickLog = readLog ().substr (clickFrom);
        const std::string copyLine = LastLineFor (clickLog, "event=copy-file");
        check (copyLine.find ("ok=1") != std::string::npos,
               "single click on drop zone copies the audio file to clipboard");
        check (clickLog.find ("event=drag-start") == std::string::npos,
               "single click does not start an OLE drag");
        bool clipboardOk = false;
        std::wstring clipPath;
        if (IsClipboardFormatAvailable (CF_HDROP) && OpenClipboard (nullptr))
        {
            if (HDROP drop = static_cast<HDROP> (GetClipboardData (CF_HDROP)))
            {
                wchar_t buf[MAX_PATH * 4] {};
                if (DragQueryFileW (drop, 0, buf, static_cast<UINT> (std::size (buf))) > 0)
                    clipPath = buf;
                clipboardOk = DragQueryFileW (drop, 0xFFFFFFFF, nullptr, 0) == 1;
            }
            CloseClipboard ();
        }
        const std::wstring expectedPath = std::filesystem::weakly_canonical (previewTrackWav, ec).wstring ();
        check (clipboardOk && _wcsicmp (clipPath.c_str (), expectedPath.c_str ()) == 0,
               "clipboard CF_HDROP exposes the cached audio absolute path");
        std::printf ("[editortest] clipboard CF_HDROP: %s\n", WideToUtf8 (clipPath).c_str ());
        clearMainTrack ();
        std::filesystem::remove_all (previewTrackDir, ec);
    }

    // UI zoom stepper: a step rescales layout and native controls, restored without persisting.
    // Expectations are derived from the initial layout line and the initial configured zoom so the
    // test stays valid when the real user config is not at 100%.
    if (children.host && children.linkEdit && layoutWidth > 0 && layoutHeight > 0)
    {
        const int deltaSteps = initialZoom + 10 <= 150 ? 1 : -1;
        const int zoomed = initialZoom + deltaSteps * 10;
        // Expected layout uses the same px/dpi/zoom float math as NativeUi::ComputeLayout (the
        // layout line reports px= and dpi=), so rounding matches even at non-100% zoom.
        const std::string pxField = FieldOf (layoutLine, "px=");
        int layoutPxW = 0;
        int layoutPxH = 0;
        std::sscanf (pxField.c_str (), "%dx%d", &layoutPxW, &layoutPxH);
        const int layoutDpi = static_cast<int> (NumberFieldOf (layoutLine, "dpi="));
        const auto expectedLayout = [&] (int zoom) {
            if (layoutPxW > 0 && layoutPxH > 0 && layoutDpi > 0)
            {
                const float effDpi = static_cast<float> (layoutDpi) * (static_cast<float> (zoom) / 100.f);
                const long long w = static_cast<long long> (std::lround (static_cast<float> (layoutPxW) * 96.f / effDpi));
                const long long h = static_cast<long long> (std::lround (static_cast<float> (layoutPxH) * 96.f / effDpi));
                return std::to_string (w) + "x" + std::to_string (h);
            }
            const long long w = static_cast<long long> (std::llround (static_cast<double> (layoutWidth) *
                                                                      static_cast<double> (initialZoom) /
                                                                      static_cast<double> (zoom)));
            const long long h = static_cast<long long> (std::llround (static_cast<double> (layoutHeight) *
                                                                      static_cast<double> (initialZoom) /
                                                                      static_cast<double> (zoom)));
            return std::to_string (w) + "x" + std::to_string (h);
        };
        const std::string cfgBeforeZoom = ReadFileBytes (sandbox.dataDir / L"config.json");
        SendMessageW (children.host, kMsgZoom, deltaSteps, 0);
        PumpFor (80);
        const std::string zoomLine = LastLineFor (readLog (), "event=zoom value=" + std::to_string (zoomed));
        check (! zoomLine.empty (), "zoom step logs event=zoom with the new zoom value");
        RECT linkRc {};
        GetWindowRect (children.linkEdit, &linkRc);
        const int zoomedH = static_cast<int> (linkRc.bottom - linkRc.top);
        check (deltaSteps > 0 ? zoomedH >= 32 : zoomedH > 0, "zoom step scales native controls");
        const std::string expectedZoomed = "layout=" + expectedLayout (zoomed);
        check (zoomLine.find (expectedZoomed) != std::string::npos,
               "zoom step rescales the layout to the expected DIP size");
        std::printf ("[editortest] zoom %d%%: %s (expected %s)\n", zoomed, zoomLine.c_str (),
                     expectedZoomed.c_str ());
        SendMessageW (children.host, kMsgZoom, -deltaSteps, 0);
        PumpFor (80);
        const std::string backLine = LastLineFor (readLog (), "event=zoom value=" + std::to_string (initialZoom));
        const std::string expectedBack = "layout=" + expectedLayout (initialZoom);
        check (backLine.find (expectedBack) != std::string::npos,
               "zoom restored to the initial value and layout");
        const std::string cfgBytes = ReadFileBytes (sandbox.dataDir / L"config.json");
        check (cfgBytes == cfgBeforeZoom, "zoom test hook leaves config.json byte-identical");
        check (cfgBytes.find ("\"zoom\": " + std::to_string (zoomed)) == std::string::npos,
               "zoom test hook does not persist the new zoom value");
    }

    // Beat page: topbar tab switch, local BPM/key analysis of a synthetic WAV and the copy-BPM
    // button (clipboard text + log). The synthetic track is 120 BPM in C major.
    if (children.host)
    {
        const std::filesystem::path beatDir = sandbox.cacheDir / L"_editortest_beat";
        const std::filesystem::path beatWav = beatDir / L"beat-120-c-major.wav";
        std::filesystem::remove_all (beatDir, ec);
        check (TestWav::Write (beatWav, 120.0, 0, false, 16.0), "synthetic 120 BPM C major WAV generated");
        startBeatFromLocalWav (beatWav);
        PumpFor (80);
        const std::string pageLog = readLog ();
        check (LastLineFor (pageLog, "event=page value=1").find ("value=1") != std::string::npos,
               "topbar tab switches to the beat page (event=page value=1)");
        const std::string beatPageLine = LastLineFor (pageLog, "event=beat-page");
        const std::string copyRectText = FieldOf (beatPageLine, "copy=");
        check (! copyRectText.empty (), "beat page logs the copy-button rect");
        const bool analyzed = PumpUntil (
            [&] () { return readLog ().find ("event=analysis ok=1") != std::string::npos; }, 10000);
        check (analyzed, "local BPM/key analysis finishes for the synthetic track");
        const std::string analysisLine = LastLineFor (readLog (), "event=analysis ok=1");
        check (FieldOf (analysisLine, "bpmInt=") == "120", "analysis detects 120 BPM");
        check (FieldOf (analysisLine, "tonic=") == "0" && FieldOf (analysisLine, "minor=") == "0",
               "analysis detects C major");
        std::printf ("[editortest] analysis: %s\n", analysisLine.c_str ());
        ChildInfo beatChildren = CollectChildren (children.host);
        check (beatChildren.visibleLinkEdits == 0, "URL EDIT hidden on the beat page");

        // Beat page snapshot (restore the idle snapshot file afterwards).
        if (snapSize > 1000)
        {
            const std::string idlePng = ReadFileBytes (snapshotPath);
            SendMessageW (children.host, kMsgSnapshot, 0, 0);
            const std::string beatPng = ReadFileBytes (snapshotPath);
            const std::filesystem::path beatPngPath = repoRoot / L"build" / L"native-ui-beat.png";
            WriteTextFile (beatPngPath, beatPng);
            WriteTextFile (snapshotPath, idlePng);
            check (beatPng.size () > 1000, "beat page snapshot rendered to PNG");
            std::printf ("[editortest] beat snapshot: %s (%zu bytes)\n",
                         WideToUtf8 (beatPngPath.wstring ()).c_str (), beatPng.size ());
        }

        // Click the copy button at the logged pixel rect and check the clipboard text.
        int rx = 0, ry = 0, rw = 0, rh = 0;
        if (std::sscanf (copyRectText.c_str (), "%d,%d,%d,%d", &rx, &ry, &rw, &rh) == 4)
        {
            const LPARAM copyPoint = MAKELPARAM (rx + rw / 2, ry + rh / 2);
            SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, copyPoint);
            SendMessageW (children.host, WM_LBUTTONUP, 0, copyPoint);
            PumpFor (60);
        }
        const std::string copyLine = LastLineFor (readLog (), "event=copy-bpm");
        // Beat This! reports exactly 120.0 BPM for the synthetic 120 BPM track (the DSP estimator
        // used to land on 120.06 -> "120.1").
        check (copyLine.find ("ok=1") != std::string::npos && FieldOf (copyLine, "value=") == "120.0",
               "copy BPM button logs ok=1 value=120.0");
        std::wstring clipText;
        if (IsClipboardFormatAvailable (CF_UNICODETEXT) && OpenClipboard (nullptr))
        {
            if (HANDLE hData = GetClipboardData (CF_UNICODETEXT))
            {
                if (const wchar_t* ptr = static_cast<const wchar_t*> (GlobalLock (hData)))
                {
                    clipText = ptr;
                    GlobalUnlock (hData);
                }
            }
            CloseClipboard ();
        }
        check (clipText == L"120.0", "clipboard holds the BPM text (1 decimal) after clicking copy");
        std::printf ("[editortest] clipboard BPM: %s\n", WideToUtf8 (clipText).c_str ());

        SendMessageW (children.host, kMsgPage, 0, 0);
        PumpFor (60);
        ChildInfo backChildren = CollectChildren (children.host);
        check (backChildren.visibleLinkEdits == 1, "URL EDIT visible again on the parse page");
        clearMainTrack ();
        PumpFor (40);
        std::filesystem::remove_all (beatDir, ec);
    }

    // T08: beat-analysis trust — corrupted sidecars are recomputed, forced DSP results report their
    // source without writing a cache, and re-analysing mid-flight returns quickly with the newest
    // track's result.
    if (children.host)
    {
        const std::filesystem::path t08Dir = sandbox.cacheDir / L"_editortest_t08";
        std::filesystem::remove_all (t08Dir, ec);
        std::filesystem::create_directories (t08Dir, ec);
        wchar_t prevModelsT08[2048] {};
        const DWORD prevModelsLenT08 = GetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", prevModelsT08, 2048);
        const bool hadPrevModelsT08 = prevModelsLenT08 > 0 && prevModelsLenT08 < 2048;
        const std::wstring prevModelsValueT08 =
            hadPrevModelsT08 ? std::wstring (prevModelsT08, prevModelsLenT08) : std::wstring ();
        auto setModelsT08 = [&] (const std::wstring& value) {
            if (value.empty ())
                SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", nullptr);
            else
                SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", value.c_str ());
        };
        auto oneDecimal = [] (const std::string& s) {
            const size_t dot = s.find ('.');
            if (dot == std::string::npos || dot == 0 || dot + 2 != s.size ())
                return false;
            for (size_t i = 0; i < s.size (); ++i)
                if (i != dot && (s[i] < '0' || s[i] > '9'))
                    return false;
            return true;
        };
        auto readClipboardText = [] () {
            std::wstring text;
            if (IsClipboardFormatAvailable (CF_UNICODETEXT) && OpenClipboard (nullptr))
            {
                if (HANDLE hData = GetClipboardData (CF_UNICODETEXT))
                {
                    if (const wchar_t* ptr = static_cast<const wchar_t*> (GlobalLock (hData)))
                    {
                        text = ptr;
                        GlobalUnlock (hData);
                    }
                }
                CloseClipboard ();
            }
            return text;
        };
        std::string t08CopyRect;

        // 1) Corrupted sidecar (version/size match, bpm=nan) is ignored -> model recompute.
        {
            const std::filesystem::path wav = t08Dir / L"t08-corrupt-cache.wav";
            check (TestWav::Write (wav, 120.0, 0, false, 16.0), "T08: corrupt-cache WAV generated");
            const std::filesystem::path sidecar = std::filesystem::path (wav.wstring () + L".analysis.txt");
            const auto wavSize = std::filesystem::file_size (wav, ec);
            const std::string corrupt = "version=5\nsource=model\nmodels=beat-this-small0+musical-key-cnn-keynet\nsize=" +
                                        std::to_string (static_cast<unsigned long long> (wavSize)) +
                                        "\nbpm=nan\nbpmInt=120\ntonic=0\nminor=0\n";
            WriteTextFile (sidecar, corrupt);
            const std::string logBefore = readLog ();
            startBeatFromLocalWav (wav);
            const bool done = PumpUntil ([&] () {
                return readLog ().substr (logBefore.size ()).find ("event=analysis ok=1") != std::string::npos;
            }, 10000);
            const std::string fresh = readLog ().substr (logBefore.size ());
            const std::string line = LastLineFor (fresh, "event=analysis ok=1");
            check (done && FieldOf (line, "cached=") == "0" && FieldOf (line, "source=") == "model" &&
                       FieldOf (line, "bpmInt=") == "120",
                   "T08: nan cache is ignored and recomputed by the models");
            check (line.find ("nan") == std::string::npos, "T08: no non-finite BPM reaches the analysis log");
            t08CopyRect = FieldOf (LastLineFor (fresh, "event=beat-page"), "copy=");
            int rx = 0, ry = 0, rw = 0, rh = 0;
            if (std::sscanf (t08CopyRect.c_str (), "%d,%d,%d,%d", &rx, &ry, &rw, &rh) == 4)
            {
                const LPARAM pt = MAKELPARAM (rx + rw / 2, ry + rh / 2);
                SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, pt);
                SendMessageW (children.host, WM_LBUTTONUP, 0, pt);
                PumpFor (60);
            }
            const std::string copyLine = LastLineFor (readLog ().substr (logBefore.size ()), "event=copy-bpm");
            const std::string copyValue = FieldOf (copyLine, "value=");
            check (copyLine.find ("ok=1") != std::string::npos && copyValue == "120.0" &&
                       oneDecimal (copyValue),
                   "T08: copied BPM after corrupted cache is 120.0 (one decimal)");
            check (readClipboardText () == L"120.0", "T08: clipboard holds the legal one-decimal BPM");
            std::printf ("[editortest] T08 corrupted-cache analysis: %s\n", line.c_str ());
        }

        // 2) Forced DSP (empty model override): source=dsp, legal copy text, no sidecar cache.
        {
            const std::filesystem::path emptyModels = t08Dir / L"empty-models";
            std::filesystem::create_directories (emptyModels, ec);
            const std::filesystem::path wav = t08Dir / L"t08-dsp.wav";
            check (TestWav::Write (wav, 120.0, 0, false, 16.0), "T08: DSP WAV generated");
            const std::filesystem::path sidecar = std::filesystem::path (wav.wstring () + L".analysis.txt");
            setModelsT08 (emptyModels.wstring ());
            const std::string logBefore = readLog ();
            startBeatFromLocalWav (wav);
            const bool done = PumpUntil ([&] () {
                return readLog ().substr (logBefore.size ()).find ("event=analysis ok=1") != std::string::npos;
            }, 10000);
            const std::string line = LastLineFor (readLog ().substr (logBefore.size ()), "event=analysis ok=1");
            check (done && FieldOf (line, "source=") == "dsp" && FieldOf (line, "cached=") == "0",
                   "T08: forced DSP analysis reports source=dsp");
            check (! std::filesystem::exists (sidecar, ec), "T08: DSP fallback writes no sidecar cache");
            int rx = 0, ry = 0, rw = 0, rh = 0;
            if (std::sscanf (t08CopyRect.c_str (), "%d,%d,%d,%d", &rx, &ry, &rw, &rh) == 4)
            {
                const LPARAM pt = MAKELPARAM (rx + rw / 2, ry + rh / 2);
                SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, pt);
                SendMessageW (children.host, WM_LBUTTONUP, 0, pt);
                PumpFor (60);
            }
            const std::string copyLine = LastLineFor (readLog ().substr (logBefore.size ()), "event=copy-bpm");
            const std::string copyValue = FieldOf (copyLine, "value=");
            const std::wstring clip = readClipboardText ();
            check (copyLine.find ("ok=1") != std::string::npos && oneDecimal (copyValue) &&
                       clip == Utf8ToWide (copyValue),
                   "T08: DSP copy shows a legal one-decimal BPM on screen and clipboard");
            std::printf ("[editortest] T08 DSP analysis: %s (copy %s)\n", line.c_str (), copyValue.c_str ());
        }
        setModelsT08 (hadPrevModelsT08 ? prevModelsValueT08 : std::wstring ());

        // 3) Re-analysis mid-flight: the synchronous UI call returns quickly and the newest track wins.
        {
            const std::filesystem::path longWav = t08Dir / L"t08-long-120s.wav";
            check (TestWav::Write (longWav, 90.0, 2, false, 120.0), "T08: long 90 BPM WAV generated");
            const std::filesystem::path shortWav = t08Dir / L"t08-second-track.wav";
            check (TestWav::Write (shortWav, 120.0, 0, false, 16.0), "T08: second WAV generated");
            startBeatFromLocalWav (longWav);
            // Wait until decode + log-mel front end are past and Beat This! inference is running.
            PumpFor (700);
            const size_t afterStart = readLog ().size ();
            const ULONGLONG t0 = GetTickCount64 ();
            startBeatFromLocalWav (shortWav);
            const ULONGLONG waitMs = GetTickCount64 () - t0;
            check (waitMs < 2000, "T08: re-analysis mid-flight returns in under 2 s");
            const bool done = PumpUntil ([&] () {
                const std::string line = LastLineFor (readLog ().substr (afterStart), "event=analysis ok=1");
                return ! line.empty () && FieldOf (line, "bpmInt=") == "120" && FieldOf (line, "tonic=") == "0";
            }, 10000);
            check (done, "T08: UI finishes with the newest track result (120 BPM C major)");
            PumpFor (600);
            const std::string after = readLog ().substr (afterStart);
            check (after.find ("tonic=2") == std::string::npos && after.find ("bpmInt=90") == std::string::npos,
                   "T08: cancelled long-track result never reaches the UI");
            std::printf ("[editortest] T08 re-analysis wait: %llu ms\n",
                         static_cast<unsigned long long> (waitMs));
        }

        clearMainTrack ();
        std::filesystem::remove_all (t08Dir, ec);
    }

    // ---- T10: narrow-window / high-zoom layout, topbar hit testing, drop-stripe timer, hint ----
    if (children.host)
    {
        struct T10Rect
        {
            double l = 0, t = 0, r = 0, b = 0;
            bool valid = false;
            bool empty () const { return r <= l + 0.001 || b <= t + 0.001; }
        };
        auto parseRect = [&] (const std::string& line, const char* key) -> T10Rect {
            T10Rect out;
            const std::string s = FieldOf (line, std::string (key) + "=");
            if (std::sscanf (s.c_str (), "%lf,%lf,%lf,%lf", &out.l, &out.t, &out.r, &out.b) == 4)
                out.valid = true;
            return out;
        };
        auto intersects = [] (const T10Rect& a, const T10Rect& b) {
            return ! (a.r <= b.l + 0.001 || b.r <= a.l + 0.001 || a.b <= b.t + 0.001 || b.b <= a.t + 0.001);
        };
        auto rectOk = [] (const T10Rect& a) { return a.valid && ! a.empty (); };
        auto layoutRectsNow = [&] () -> std::string {
            const size_t before = readLog ().size ();
            SendMessageW (children.host, kMsgLayoutRects, 0, 0);
            const std::string full = readLog ();
            const std::string tail = full.size () > before ? full.substr (before) : std::string ();
            std::string line = LastLineFor (tail, "event=layout-rects");
            while (! line.empty () && (line.back () == '\r' || line.back () == '\n'))
                line.pop_back ();
            return line;
        };
        RECT t10Wr {}, t10Cr {};
        GetWindowRect (hwnd, &t10Wr);
        GetClientRect (hwnd, &t10Cr);
        const int t10NonClientW = static_cast<int> ((t10Wr.right - t10Wr.left) - (t10Cr.right - t10Cr.left));
        const int t10NonClientH = static_cast<int> ((t10Wr.bottom - t10Wr.top) - (t10Cr.bottom - t10Cr.top));
        const int t10OrigClientW = static_cast<int> (t10Cr.right - t10Cr.left);
        const int t10OrigClientH = static_cast<int> (t10Cr.bottom - t10Cr.top);
        auto t10Resize = [&] (int clientW, int clientH) {
            SetWindowPos (hwnd, nullptr, 0, 0, clientW + t10NonClientW, clientH + t10NonClientH,
                          SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            const std::string want = "px=" + std::to_string (clientW) + "x" + std::to_string (clientH);
            return PumpUntil (
                [&] () { return LastLineFor (readLog (), "event=layout width=").find (want) != std::string::npos; },
                2500);
        };
        auto t10ZoomNow = [&] () {
            const std::string l = layoutRectsNow ();
            return static_cast<int> (std::strtol (FieldOf (l, "zoom=").c_str (), nullptr, 10));
        };
        auto t10ZoomTo = [&] (int target) {
            for (int guard = 0; guard < 24; ++guard)
            {
                const int cur = t10ZoomNow ();
                if (cur == target || cur <= 0)
                    return cur;
                const int step = target > cur ? 1 : -1;
                SendMessageW (children.host, kMsgZoom, static_cast<WPARAM> (static_cast<INT_PTR> (step)), 0);
            }
            return t10ZoomNow ();
        };
        auto t10ScaleFor = [] (const std::string& line, double zoomPct) {
            const double dpi = std::strtod (FieldOf (line, "dpi=").c_str (), nullptr);
            return (dpi > 0 ? dpi / 96.0 : 1.0) * (zoomPct / 100.0);
        };

        auto fieldToEnd = [] (const std::string& line, const std::string& key) {
            const size_t pos = line.find (key);
            return pos == std::string::npos ? std::string () : line.substr (pos + key.size ());
        };
        const std::string expectedHint =
            WideToUtf8 (L"按钮把 BPM（1 位小数）写入剪贴板：FL Studio 速度显示处双击 → Ctrl+V → 回车。");
        const std::string hintNeedle = WideToUtf8 (L"1 位小数");
        const std::string hintBanned = WideToUtf8 (L"取整 BPM");
        const int t10Widths[] = {560, 620, 680, 700, 760};
        const int t10Zooms[] = {80, 90, 100, 110, 120, 130, 140, 150};
        int t10Cases = 0;
        int t10Mismatch = 0;
        int t10TopFailures = 0;
        int t10BeatFailures = 0;
        int t10BoundsFailures = 0;
        int t10HintChecked = 0;
        int t10HintFailures = 0;
        bool t10ResizeOk = true;
        std::string t10NarrowLine;
        std::vector<std::string> t10Violations;
        auto t10Record = [&] (const std::string& what, int width, int zoom, int page) {
            if (t10Violations.size () < 6)
                t10Violations.push_back (what + " w=" + std::to_string (width) + " zoom=" + std::to_string (zoom) +
                                         " page=" + std::to_string (page));
        };
        for (int width : t10Widths)
        {
            if (! t10Resize (width, t10OrigClientH))
            {
                t10ResizeOk = false;
                t10Record ("host resize timed out", width, 0, 0);
                continue;
            }
            const int aligned = t10ZoomTo (80);
            if (aligned != 80)
                t10Record ("zoom could not reach 80", width, aligned, 0);
            for (int zi = 0; zi < static_cast<int> (sizeof t10Zooms / sizeof t10Zooms[0]); ++zi)
            {
                const int zoom = t10Zooms[zi];
                if (zi > 0)
                    SendMessageW (children.host, kMsgZoom, static_cast<WPARAM> (static_cast<INT_PTR> (1)), 0);
                for (int page = 0; page <= 1; ++page)
                {
                    SendMessageW (children.host, kMsgPage, static_cast<WPARAM> (page), 0);
                    const std::string line = layoutRectsNow ();
                    const int loggedPage = static_cast<int> (std::strtol (FieldOf (line, "page=").c_str (), nullptr, 10));
                    const int loggedZoom = static_cast<int> (std::strtol (FieldOf (line, "zoom=").c_str (), nullptr, 10));
                    if (line.empty () || loggedPage != page || loggedZoom != zoom)
                    {
                        ++t10Mismatch;
                        t10Record ("layout-rects page/zoom mismatch", width, zoom, page);
                        continue;
                    }
                    ++t10Cases;

                    T10Rect tabParse = parseRect (line, "tabParse");
                    T10Rect tabBeat = parseRect (line, "tabBeat");
                    T10Rect zoomOut = parseRect (line, "zoomOut");
                    T10Rect zoomValue = parseRect (line, "zoomValue");
                    T10Rect zoomIn = parseRect (line, "zoomIn");
                    T10Rect settings = parseRect (line, "settings");
                    T10Rect auth = parseRect (line, "auth");
                    T10Rect version = parseRect (line, "version");
                    const int authMode = static_cast<int> (std::strtol (FieldOf (line, "topbarAuth=").c_str (), nullptr, 10));
                    const int versionMode =
                        static_cast<int> (std::strtol (FieldOf (line, "versionMode=").c_str (), nullptr, 10));
                    std::vector<T10Rect> topRects;
                    bool topOk = rectOk (tabParse) && rectOk (tabBeat) && rectOk (zoomOut) && rectOk (zoomValue) &&
                                 rectOk (zoomIn) && rectOk (settings);
                    if (authMode != 3)
                        topOk = topOk && rectOk (auth);
                    if (versionMode > 0)
                        topOk = topOk && rectOk (version);
                    if (topOk)
                    {
                        topRects = {tabParse, tabBeat, zoomOut, zoomValue, zoomIn, settings};
                        if (authMode != 3)
                            topRects.push_back (auth);
                        if (versionMode > 0)
                            topRects.push_back (version);
                        for (size_t i = 0; i < topRects.size () && topOk; ++i)
                            for (size_t j = i + 1; j < topRects.size (); ++j)
                                if (intersects (topRects[i], topRects[j]))
                                {
                                    topOk = false;
                                    break;
                                }
                    }
                    if (! topOk)
                    {
                        ++t10TopFailures;
                        t10Record ("topbar rects overlap/empty: " + line.substr (0, 160), width, zoom, page);
                    }
                    if (width == 560 && zoom == 150 && page == 0)
                        t10NarrowLine = line;

                    if (page == 1)
                    {
                        T10Rect panel = parseRect (line, "beatPanel");
                        T10Rect footer = parseRect (line, "footer");
                        T10Rect bpm = parseRect (line, "bpm");
                        T10Rect bpmUnit = parseRect (line, "bpmUnit");
                        T10Rect keyLabel = parseRect (line, "keyLabel");
                        T10Rect keyValue = parseRect (line, "keyValue");
                        T10Rect status = parseRect (line, "beatStatus");
                        T10Rect hint = parseRect (line, "beatHint");
                        T10Rect copyBtn = parseRect (line, "beatCopy");
                        T10Rect retryBtn = parseRect (line, "beatRetry");
                        std::vector<T10Rect> beatRects = {bpm, bpmUnit, keyLabel, keyValue, status, hint, copyBtn, retryBtn};
                        bool beatOk = rectOk (panel) && rectOk (footer) && panel.b <= footer.t - 0.5;
                        for (const T10Rect& r : beatRects)
                            if (! rectOk (r))
                                beatOk = false;
                        if (beatOk)
                        {
                            for (size_t i = 0; i < beatRects.size () && beatOk; ++i)
                                for (size_t j = i + 1; j < beatRects.size (); ++j)
                                    if (intersects (beatRects[i], beatRects[j]) || intersects (beatRects[j], footer))
                                    {
                                        beatOk = false;
                                        break;
                                    }
                        }
                        if (! beatOk)
                        {
                            ++t10BeatFailures;
                            t10Record ("beat rects overlap/empty/footer", width, zoom, page);
                        }
                        bool boundsOk = beatOk;
                        if (boundsOk)
                        {
                            const double winW = std::strtod (FieldOf (line, "w=").c_str (), nullptr);
                            const double winH = std::strtod (FieldOf (line, "h=").c_str (), nullptr);
                            for (const T10Rect& rc : beatRects)
                            {
                                if (rc.l < panel.l - 0.01 || rc.r > panel.r + 0.01 || rc.t < panel.t - 0.01 ||
                                    rc.b > panel.b + 0.01 || rc.l < -0.01 || rc.t < -0.01 || rc.r > winW + 0.01 ||
                                    rc.b > winH + 0.01 || intersects (rc, footer))
                                    boundsOk = false;
                            }
                        }
                        if (! boundsOk)
                        {
                            ++t10BoundsFailures;
                            t10Record ("beat rects outside panel/window", width, zoom, page);
                        }
                        const std::string hintRest = fieldToEnd (line, " hint=");
                        const size_t renderedPos = hintRest.find (" rendered=");
                        const std::string hintPart = hintRest.substr (0, renderedPos);
                        ++t10HintChecked;
                        if (hintPart != expectedHint || hintPart.find (hintNeedle) == std::string::npos ||
                            hintPart.find (hintBanned) != std::string::npos)
                            ++t10HintFailures;
                    }
                }
            }
        }
        std::printf ("[editortest] T10 layout traversal: cases=%d mismatch=%d topFail=%d beatFail=%d boundsFail=%d hintChecked=%d hintFail=%d\n",
                     t10Cases, t10Mismatch, t10TopFailures, t10BeatFailures, t10BoundsFailures, t10HintChecked,
                     t10HintFailures);
        for (const std::string& v : t10Violations)
            std::printf ("[editortest] T10 violation: %s\n", v.c_str ());

        check (t10ResizeOk, "T10: host window resized across 560/620/680/700/760 px");
        check (t10Mismatch == 0 && t10Cases == 5 * 8 * 2 && t10Violations.empty (),
               "T10: traversal covered 5 widths x 8 zooms x 2 pages with matching page/zoom (80 cases)");
        check (t10TopFailures == 0,
               "T10: tabs, zoom stepper, settings, auth pill and version rects are pairwise disjoint everywhere");
        check (t10BeatFailures == 0,
               "T10: BPM/unit/key/status/hint/buttons rects are pairwise disjoint at every width and zoom");
        check (t10BoundsFailures == 0,
               "T10: beat rectangles stay inside the panel/window and never overlap the footer");
        check (t10HintChecked == 5 * 8 && t10HintFailures == 0,
               "T10: beat hint matches the exact spec sentence (contains \"1 位小数\", never \"取整 BPM\")");
        {
            const int narrowBrand = static_cast<int> (std::strtol (FieldOf (t10NarrowLine, "topbarBrand=").c_str (), nullptr, 10));
            const int narrowAuth = static_cast<int> (std::strtol (FieldOf (t10NarrowLine, "topbarAuth=").c_str (), nullptr, 10));
            check (! t10NarrowLine.empty () && (narrowBrand == 0 || narrowAuth >= 2),
                   "T10: 560px / 150% shrinks decorative topbar items (brand hidden or auth compact)");
        }

        // Clicking the visible zoom + at the minimum width must hit the + button, not the tab that
        // used to overlap it: 140% -> 150% increases the zoom; at the 150% max boundary + is
        // disabled and a click on its position must still stay on the parse page.
        if (t10Resize (560, t10OrigClientH))
        {
            t10ZoomTo (140);
            SendMessageW (children.host, kMsgPage, 0, 0);
            PumpFor (40);
            const std::string line = layoutRectsNow ();
            const T10Rect zIn = parseRect (line, "zoomIn");
            const double scale = t10ScaleFor (line, 140.0);
            const int cx = static_cast<int> (std::lround ((zIn.l + zIn.r) * 0.5 * scale));
            const int cy = static_cast<int> (std::lround ((zIn.t + zIn.b) * 0.5 * scale));
            check (rectOk (zIn) && cx > 0 && cx < 560 && cy > 0 && cy < t10OrigClientH,
                   "T10: visible zoom + button lies inside the 560px window at 140%");
            {
                const size_t clickStart = readLog ().size ();
                const LPARAM pt = MAKELPARAM (cx, cy);
                SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, pt);
                SendMessageW (children.host, WM_LBUTTONUP, 0, pt);
                PumpFor (80);
                const std::string full = readLog ();
                const std::string tail = full.size () > clickStart ? full.substr (clickStart) : std::string ();
                check (tail.find ("event=zoom value=150") != std::string::npos,
                       "T10: clicking visible + at 560px/140% increases zoom to 150%");
                check (tail.find ("event=page value=1") == std::string::npos,
                       "T10: clicking visible + at 560px/140% does not switch to the beat page");
            }
            {
                t10ZoomTo (150);
                SendMessageW (children.host, kMsgPage, 0, 0);
                PumpFor (30);
                const std::string line150 = layoutRectsNow ();
                const T10Rect zIn150 = parseRect (line150, "zoomIn");
                const double scale150 = t10ScaleFor (line150, 150.0);
                const int cx150 = static_cast<int> (std::lround ((zIn150.l + zIn150.r) * 0.5 * scale150));
                const int cy150 = static_cast<int> (std::lround ((zIn150.t + zIn150.b) * 0.5 * scale150));
                const size_t clickStart = readLog ().size ();
                const LPARAM pt = MAKELPARAM (cx150, cy150);
                SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, pt);
                SendMessageW (children.host, WM_LBUTTONUP, 0, pt);
                PumpFor (60);
                const std::string full = readLog ();
                const std::string tail = full.size () > clickStart ? full.substr (clickStart) : std::string ();
                check (rectOk (zIn150) && cx150 > 0 && cx150 < 560 && cy150 > 0 && cy150 < t10OrigClientH &&
                           tail.find ("event=page value=1") == std::string::npos,
                       "T10: at 560px/150% clicking the visible + position stays on the parse page");
            }
            // Tabs remain clickable at the narrow width (hit test sees the visible tab rectangle).
            {
                SendMessageW (children.host, kMsgPage, 0, 0);
                PumpFor (20);
                const std::string line150 = layoutRectsNow ();
                const T10Rect tabBeat = parseRect (line150, "tabBeat");
                const double scale150 = t10ScaleFor (line150, 150.0);
                const int tcx = static_cast<int> (std::lround ((tabBeat.l + tabBeat.r) * 0.5 * scale150));
                const int tcy = static_cast<int> (std::lround ((tabBeat.t + tabBeat.b) * 0.5 * scale150));
                const size_t clickStart = readLog ().size ();
                const LPARAM pt = MAKELPARAM (tcx, tcy);
                SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, pt);
                SendMessageW (children.host, WM_LBUTTONUP, 0, pt);
                PumpFor (60);
                const std::string full = readLog ();
                const std::string tail = full.size () > clickStart ? full.substr (clickStart) : std::string ();
                check (tail.find ("event=page value=1") != std::string::npos,
                       "T10: clicking the visible beat tab at 560px/150% switches pages");
            }
        }
        else
        {
            check (false, "T10: visible zoom + button lies inside the 560px window at 140%");
            check (false, "T10: clicking visible + at 560px/140% increases zoom to 150%");
            check (false, "T10: clicking visible + at 560px/140% does not switch to the beat page");
            check (false, "T10: at 560px/150% clicking the visible + position stays on the parse page");
            check (false, "T10: clicking the visible beat tab at 560px/150% switches pages");
        }

        // Rendered hint: trigger one RenderBeat snapshot and assert the exact string that
        // RenderBeat passed to DrawUiText (recorded in test mode) matches the spec sentence.
        if (t10Resize (560, t10OrigClientH))
        {
            t10ZoomTo (150);
            SendMessageW (children.host, kMsgPage, 1, 0);
            PumpFor (40);
            SendMessageW (children.host, kMsgSnapshot, 0, 0);
            PumpFor (40);
            const std::string rendered = fieldToEnd (layoutRectsNow (), " rendered=");
            check (rendered == expectedHint && rendered.find (hintNeedle) != std::string::npos &&
                       rendered.find (hintBanned) == std::string::npos,
                   "T10: RenderBeat passes the exact spec hint text to DrawUiText");
        }
        else
        {
            check (false, "T10: RenderBeat passes the exact spec hint text to DrawUiText");
        }

        // Sub-minimum width (equivalent to high OS DPI with 150% zoom): the emergency proportional
        // topbar must still keep every functional control disjoint and clickable.
        {
            const int narrowWidths[] = {320, 240};
            bool narrowOk = true;
            for (int nw : narrowWidths)
            {
                if (! t10Resize (nw, t10OrigClientH))
                {
                    narrowOk = false;
                    continue;
                }
                t10ZoomTo (150);
                SendMessageW (children.host, kMsgPage, 0, 0);
                PumpFor (40);
                const std::string line = layoutRectsNow ();
                if (FieldOf (line, "topbarEmergency=") != "1")
                    narrowOk = false;
                std::vector<T10Rect> top = {parseRect (line, "tabParse"), parseRect (line, "tabBeat"),
                                            parseRect (line, "zoomOut"),  parseRect (line, "zoomValue"),
                                            parseRect (line, "zoomIn"),   parseRect (line, "settings")};
                for (const T10Rect& tr : top)
                    if (! rectOk (tr))
                        narrowOk = false;
                for (size_t i = 0; i < top.size (); ++i)
                    for (size_t j = i + 1; j < top.size (); ++j)
                        if (intersects (top[i], top[j]))
                            narrowOk = false;
            }
            check (narrowOk, "T10: emergency topbar keeps tabs/zoom/settings disjoint at 320px and 240px @150%");
            if (t10Resize (320, t10OrigClientH))
            {
                t10ZoomTo (150);
                SendMessageW (children.host, kMsgPage, 0, 0);
                PumpFor (30);
                const std::string line = layoutRectsNow ();
                const T10Rect zOut = parseRect (line, "zoomOut");
                const double scale = t10ScaleFor (line, 150.0);
                const int cx = static_cast<int> (std::lround ((zOut.l + zOut.r) * 0.5 * scale));
                const int cy = static_cast<int> (std::lround ((zOut.t + zOut.b) * 0.5 * scale));
                const size_t clickStart = readLog ().size ();
                const LPARAM pt = MAKELPARAM (cx, cy);
                SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, pt);
                SendMessageW (children.host, WM_LBUTTONUP, 0, pt);
                PumpFor (80);
                const std::string full = readLog ();
                const std::string tail = full.size () > clickStart ? full.substr (clickStart) : std::string ();
                check (rectOk (zOut) && tail.find ("event=zoom value=140") != std::string::npos &&
                           tail.find ("event=page value=1") == std::string::npos,
                       "T10: clicking the visible zoom-out button at 320px/150% changes zoom, not page");
            }
            else
            {
                check (false, "T10: clicking the visible zoom-out button at 320px/150% changes zoom, not page");
            }
        }

        // The 8 beat rectangles must be non-empty, pairwise disjoint, inside the panel/window and
        // never intersecting the opaque footer. In the ultra-tight tier status/hint may be hidden.
        auto beatLayoutOk = [&] (const std::string& line, bool requireStatusHint) {
            T10Rect panel = parseRect (line, "beatPanel");
            T10Rect footer = parseRect (line, "footer");
            std::vector<T10Rect> rects = {parseRect (line, "bpm"),      parseRect (line, "bpmUnit"),
                                          parseRect (line, "keyLabel"), parseRect (line, "keyValue"),
                                          parseRect (line, "beatStatus"), parseRect (line, "beatHint"),
                                          parseRect (line, "beatCopy"), parseRect (line, "beatRetry")};
            if (! rectOk (panel) || ! rectOk (footer) || panel.b > footer.t - 0.5)
                return false;
            const double winW = std::strtod (FieldOf (line, "w=").c_str (), nullptr);
            const double winH = std::strtod (FieldOf (line, "h=").c_str (), nullptr);
            std::vector<T10Rect> active;
            for (size_t i = 0; i < rects.size (); ++i)
            {
                const bool optionalRow = i == 4 || i == 5;
                if (! rectOk (rects[i]))
                {
                    if (requireStatusHint || ! optionalRow)
                        return false;
                    continue;
                }
                const T10Rect& r = rects[i];
                if (r.l < panel.l - 0.01 || r.r > panel.r + 0.01 || r.t < panel.t - 0.01 || r.b > panel.b + 0.01 ||
                    r.l < -0.01 || r.t < -0.01 || r.r > winW + 0.01 || r.b > winH + 0.01 || intersects (r, footer))
                    return false;
                for (const T10Rect& o : active)
                    if (intersects (r, o))
                        return false;
                active.push_back (r);
            }
            return true;
        };

        // 240 px @150% (W=160 DIP): KEY label and key value must stack vertically instead of
        // collapsing the value width; all beat rectangles stay valid and inside the panel.
        if (t10Resize (240, t10OrigClientH))
        {
            t10ZoomTo (150);
            SendMessageW (children.host, kMsgPage, 1, 0);
            PumpFor (40);
            const std::string line = layoutRectsNow ();
            const T10Rect kl = parseRect (line, "keyLabel");
            const T10Rect kv = parseRect (line, "keyValue");
            check (FieldOf (line, "beatStacked=") == "1" && beatLayoutOk (line, true) && rectOk (kl) &&
                       rectOk (kv) && kv.t >= kl.b - 0.01,
                   "T10: 240px @150% stacks KEY label above key value and keeps all beat rectangles valid");
            SendMessageW (children.host, kMsgPage, 0, 0);
        }
        else
        {
            check (false, "T10: 240px @150% stacks KEY label above key value and keeps all beat rectangles valid");
        }

        // Synthetic track for the real-result stacked / font / banner layout checks.
        const std::filesystem::path t10Dir = sandbox.cacheDir / L"_editortest_t10";
        const std::filesystem::path t10Wav = t10Dir / L"t10-120.wav";
        std::filesystem::remove_all (t10Dir, ec);
        check (TestWav::Write (t10Wav, 120.0, 0, false, 12.0), "T10: synthetic 120 BPM WAV generated");
        const std::wstring t10Path = t10Wav.wstring ();

        // Narrower than the minimum window: beat page uses the stacked compact layout; with a
        // real analysis result all beat rectangles must stay disjoint and inside the panel/footer.
        if (t10Resize (420, t10OrigClientH))
        {
            const size_t analysisStart = readLog ().size ();
            startBeatFromLocalWav (t10Path);
            PumpFor (60);
            const bool analyzed = PumpUntil (
                [&] () {
                    const std::string l = LastLineFor (readLog ().substr (analysisStart), "event=analysis ok=1");
                    return ! l.empty () && FieldOf (l, "bpmInt=") == "120" && FieldOf (l, "tonic=") == "0";
                },
                15000);
            check (analyzed, "T10: real 120 BPM / C major analysis finishes for the layout matrix");
            t10ZoomTo (150);
            SendMessageW (children.host, kMsgPage, 1, 0);
            PumpFor (60);
            const std::string line = layoutRectsNow ();
            check (FieldOf (line, "beatStacked=") == "1",
                   "T10: narrow fallback switches the beat page to stacked layout");
            check (FieldOf (line, "bpmDisplay=") == "120.0",
                   "T10: stacked layout renders the real analyzed BPM value");
            check (beatLayoutOk (line, true),
                   "T10: stacked beat layout keeps all beat rectangles disjoint inside the panel above the footer");
            const std::string t10FontUtf8 = ReadConfigJsonString (sandbox.dataDir / L"config.json", "font");
            const std::wstring t10OrigT10Font = Utf8ToWide (t10FontUtf8);
            std::wstring t10AltFont;
            for (const std::wstring& f : fonts)
            {
                if (f != t10OrigT10Font)
                {
                    t10AltFont = f;
                    break;
                }
            }
            if (! t10AltFont.empty ())
            {
                SendMessageW (children.host, kMsgFontTest, 0, reinterpret_cast<LPARAM> (t10AltFont.c_str ()));
                PumpFor (120);
                check (beatLayoutOk (layoutRectsNow (), true),
                       "T10: stacked beat layout stays disjoint after switching the UI font");
                SendMessageW (children.host, kMsgFontTest, 0, reinterpret_cast<LPARAM> (t10OrigT10Font.c_str ()));
                PumpFor (120);
            }
            else
            {
                check (false, "T10: stacked beat layout stays disjoint after switching the UI font");
            }
            {
                std::vector<T10Rect> top = {parseRect (line, "tabParse"), parseRect (line, "tabBeat"),
                                            parseRect (line, "zoomOut"),  parseRect (line, "zoomValue"),
                                            parseRect (line, "zoomIn"),   parseRect (line, "settings")};
                bool topOk = true;
                for (const T10Rect& tr : top)
                    if (! rectOk (tr))
                        topOk = false;
                for (size_t i = 0; i < top.size (); ++i)
                    for (size_t j = i + 1; j < top.size (); ++j)
                        if (intersects (top[i], top[j]))
                            topOk = false;
                check (topOk, "T10: sub-minimum width still keeps the topbar controls disjoint");
            }
        }
        else
        {
            check (false, "T10: narrow fallback switches the beat page to stacked layout");
            check (false, "T10: stacked layout renders the real analyzed BPM value");
            check (false, "T10: stacked beat layout keeps all beat rectangles disjoint inside the panel above the footer");
            check (false, "T10: stacked beat layout stays disjoint after switching the UI font");
        }

        // Minimum window + 150% + a visible failure banner: the opaque footer must never cover
        // clickable beat buttons, and clicks on the footer band must not copy the BPM; the real
        // visible copy button still works.
        {
            SendMessageW (children.host, kMsgPage, 0, 0);
            PumpFor (30);
            const size_t analysisStart = readLog ().size ();
            startBeatFromLocalWav (t10Path); // real cached track + real analysis first
            const bool bannerAnalyzed = PumpUntil ([&] () {
                const std::string l = LastLineFor (readLog ().substr (analysisStart), "event=analysis ok=1");
                return ! l.empty () && FieldOf (l, "bpmInt=") == "120" && FieldOf (l, "tonic=") == "0";
            }, 15000);
            // A failing resolve on a non-VIP error keeps the active track and shows the banner.
            const size_t bannerStart = readLog ().size ();
            SendMessageW (children.host, kMsgFaultTest, 11, 0);
            SetWindowTextW (children.linkEdit, L"https://music.163.com/song?id=1333340512");
            SendMessageW (children.host, kMsgLinkEnter, 0, 0);
            const bool bannerShown = PumpUntil ([&] () {
                const std::string tail = readLog ().substr (bannerStart);
                return LastLineFor (tail, "event=fetchResult ok=0").size () > 0 &&
                       LastLineFor (tail, "event=banner").size () > 0;
            }, 5000);
            PumpFor (100);
            check (bannerShown && bannerAnalyzed,
                   "T10: failure banner visible on the beat page with a completed analysis");
            if (t10Resize (560, 460))
            {
                t10ZoomTo (150);
                SendMessageW (children.host, kMsgPage, 1, 0);
                PumpFor (80);
                const std::string line = layoutRectsNow ();
                T10Rect footer = parseRect (line, "footer");
                T10Rect copyBtn = parseRect (line, "beatCopy");
                check (beatLayoutOk (line, false) && rectOk (copyBtn) && rectOk (footer),
                       "T10: banner + 560x460 @150% keeps visible beat rectangles above the footer");
                const double scale = t10ScaleFor (line, 150.0);
                // Click inside the footer band at the copy button's x centre: the hidden band must
                // not trigger copy.
                const int fx = static_cast<int> (std::lround ((copyBtn.l + copyBtn.r) * 0.5 * scale));
                const int fy = static_cast<int> (std::lround ((footer.t + footer.b) * 0.5 * scale));
                const size_t footerClickStart = readLog ().size ();
                const LPARAM fpt = MAKELPARAM (fx, fy);
                SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, fpt);
                SendMessageW (children.host, WM_LBUTTONUP, 0, fpt);
                PumpFor (60);
                const std::string full1 = readLog ();
                const std::string tail1 = full1.size () > footerClickStart ? full1.substr (footerClickStart) : std::string ();
                check (rectOk (copyBtn) && tail1.find ("event=copy-bpm") == std::string::npos,
                       "T10: clicking the footer band over a would-be button does not trigger copy");
                // The actual visible copy button still copies.
                const int bx = static_cast<int> (std::lround ((copyBtn.l + copyBtn.r) * 0.5 * scale));
                const int by = static_cast<int> (std::lround ((copyBtn.t + copyBtn.b) * 0.5 * scale));
                const size_t copyClickStart = readLog ().size ();
                const LPARAM bpt = MAKELPARAM (bx, by);
                SendMessageW (children.host, WM_LBUTTONDOWN, MK_LBUTTON, bpt);
                SendMessageW (children.host, WM_LBUTTONUP, 0, bpt);
                PumpFor (60);
                const std::string full2 = readLog ();
                const std::string tail2 = full2.size () > copyClickStart ? full2.substr (copyClickStart) : std::string ();
                check (rectOk (copyBtn) && tail2.find ("event=copy-bpm ok=1") != std::string::npos,
                       "T10: clicking the visible copy button above the footer copies the BPM under a banner");
            }
            else
            {
                check (false, "T10: banner + 560x460 @150% keeps visible beat rectangles above the footer");
                check (false, "T10: clicking the footer band over a would-be button does not trigger copy");
                check (false, "T10: clicking the visible copy button above the footer copies the BPM under a banner");
            }
            SendMessageW (children.host, WM_KEYDOWN, VK_ESCAPE, 0);
            PumpFor (40);
            SendMessageW (children.host, kMsgPage, 0, 0);
            clearMainTrack ();
            SetWindowTextW (children.linkEdit, L"");
            PumpFor (60);
            std::error_code t10Ec;
            std::filesystem::remove_all (t10Dir, t10Ec);
        }

        // Extreme minimum height + 150% zoom (no banner): the compact tier keeps everything above
        // the footer and pairwise disjoint.
        if (t10Resize (560, 460))
        {
            t10ZoomTo (150);
            SendMessageW (children.host, kMsgPage, 1, 0);
            PumpFor (60);
            const std::string line = layoutRectsNow ();
            check (beatLayoutOk (line, true),
                   "T10: 560x460 at 150% keeps beat readout, hint and buttons pairwise disjoint above the footer");
        }
        else
        {
            check (false, "T10: 560x460 at 150% keeps beat readout, hint and buttons pairwise disjoint above the footer");
        }

        // Drop-stripe timer: runs on the parse page with a track; stops on the beat page and while
        // the drawer covers the drop zone; resumes when the parse page is visible again.
        SendMessageW (children.host, kMsgPage, 0, 0);
        t10ZoomTo (initialZoom);
        t10Resize (t10OrigClientW, t10OrigClientH);
        PumpFor (60);
        std::filesystem::create_directories (t10Dir, ec);
        TestWav::Write (t10Wav, 120.0, 0, false, 8.0);
        applyLocalTrackOnMain (t10Wav);
        PumpFor (120);
        const LRESULT tick0 = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
        PumpFor (280);
        const LRESULT tick1 = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
        check (tick1 > tick0 + 3, "T10: drop-stripe timer invalidates frames on the parse page with a track");
        {
            const std::string l = LastLineFor (readLog (), "event=drop-anim active=1");
            check (! l.empty () && l.find ("page=0") != std::string::npos,
                   "T10: drop-stripe timer logs active=1 on the parse page");
        }
        {
            const size_t switchStart = readLog ().size ();
            SendMessageW (children.host, kMsgPage, 1, 0);
            PumpFor (80);
            const LRESULT tick2 = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
            PumpFor (280);
            const LRESULT tick3 = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
            check (tick3 == tick2, "T10: switching to the beat page stops the drop-stripe repaint timer");
            const std::string l = LastLineFor (readLog ().substr (switchStart), "event=drop-anim active=0");
            check (l.find ("page=1") != std::string::npos,
                   "T10: drop-stripe timer logs active=0 when the beat page is shown");
        }
        {
            SendMessageW (children.host, kMsgPage, 0, 0);
            PumpFor (100);
            const LRESULT tick4 = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
            PumpFor (280);
            const LRESULT tick5 = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
            check (tick5 > tick4 + 3, "T10: switching back to the parse page resumes the drop-stripe timer");
        }
        {
            SendMessageW (children.host, kMsgOpenSettings, 1, 0);
            PumpFor (500);
            const LRESULT tick6 = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
            PumpFor (260);
            const LRESULT tick7 = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
            check (tick7 == tick6, "T10: open settings drawer pauses the drop-stripe repaint timer");
            SendMessageW (children.host, kMsgOpenSettings, 0, 0);
            PumpFor (500);
            const LRESULT tick8 = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
            PumpFor (280);
            const LRESULT tick9 = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
            check (tick9 > tick8 + 3, "T10: closing the settings drawer resumes the drop-stripe timer");
        }
        {
            // Effective production gate check: this instance has a non-zero dropAnimTicks counter
            // (the timer just ticked), so clearing NETMUSIC_EDITOR_TEST must make the stats hook
            // return 0 and the layout-rects hook stop logging.
            const LRESULT before = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
            SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", nullptr);
            const size_t gateStart = readLog ().size ();
            const LRESULT gated = SendMessageW (children.host, kMsgDropAnimStats, 0, 0);
            SendMessageW (children.host, kMsgLayoutRects, 0, 0);
            SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", L"1");
            const std::string full = readLog ();
            const std::string tail = full.size () > gateStart ? full.substr (gateStart) : std::string ();
            check (before > 0 && gated == 0 && tail.find ("event=layout-rects") == std::string::npos,
                   "T10: T10 hooks are ignored when NETMUSIC_EDITOR_TEST is unset (non-zero tick counter)");
        }
        clearMainTrack ();
        std::filesystem::remove_all (t10Dir, ec);
        PumpFor (60);

        // Restore the original window size, zoom and page for the following tests.
        SendMessageW (children.host, kMsgPage, 0, 0);
        t10ZoomTo (initialZoom);
        t10Resize (t10OrigClientW, t10OrigClientH);
        PumpFor (120);
    }

    // ---- T14: real QR login flow via real button clicks + loopback scripted HTTP (no hooks).
    // Also covers wheel-forwarding, close/reopen layout reset, 8821 guide click and removal of
    // the legacy state-injection message branches (runtime message checks + binary audit). ----
    if (children.host)
    {
        HWND cookieCtl = GetDlgItem (children.host, 104);
        auto countOccur = [] (const std::string& hay, const std::string& needle) {
            int n = 0;
            size_t pos = 0;
            while ((pos = hay.find (needle, pos)) != std::string::npos)
            {
                ++n;
                pos += needle.size ();
            }
            return n;
        };
        auto qrResp = [] (const std::string& body) {
            TestHttp::Response r;
            r.body = body;
            return r;
        };
        auto qrKeyBody = [&] (const std::wstring& key) {
            return std::string ("{\"code\":200,\"unikey\":\"") + WideToUtf8 (key) + "\"}";
        };
        auto reqCountPrefix = [] (TestHttp::Server& srv, const std::string& prefix) {
            int n = 0;
            for (const auto& req : srv.Requests ())
                if (req.target.rfind (prefix, 0) == 0)
                    ++n;
            return n;
        };
        auto pollBodyHasKey = [] (TestHttp::Server& srv, const std::wstring& key) {
            const std::string needle = "key=" + WideToUtf8 (key);
            for (const auto& req : srv.Requests ())
                if (req.target.rfind ("/api/login/qrcode/client/login", 0) == 0 &&
                    req.body.find (needle) != std::string::npos)
                    return true;
            return false;
        };
        auto editTextWide = [] (HWND ctl) {
            const int n = ctl ? GetWindowTextLengthW (ctl) : 0;
            std::wstring t (static_cast<size_t> (n) + 1, L'\0');
            const int got = ctl ? GetWindowTextW (ctl, t.data (), n + 1) : 0;
            t.resize (static_cast<size_t> (got));
            return t;
        };
        auto hostClientScreenRect = [&] () -> RECT {
            RECT r {};
            GetClientRect (children.host, &r);
            POINT tl {r.left, r.top};
            POINT br {r.right, r.bottom};
            ClientToScreen (children.host, &tl);
            ClientToScreen (children.host, &br);
            return RECT {tl.x, tl.y, br.x, br.y};
        };

        TestHttp::Server qrSrv;
        check (qrSrv.Start (), "T14: local QR HTTP server started");
        wchar_t prevApiQr[2048] {};
        const DWORD prevApiQrLen = GetEnvironmentVariableW (L"NETMUSIC_API_BASE", prevApiQr, 2048);
        const bool hadPrevApiQr = prevApiQrLen > 0 && prevApiQrLen < 2048;
        const std::wstring prevApiQrVal = hadPrevApiQr ? std::wstring (prevApiQr, prevApiQrLen) : std::wstring ();
        const std::filesystem::path qrCfgPath = sandbox.dataDir / L"config.json";
        const std::string qrCfgBefore = ReadFileBytes (qrCfgPath);
        check (closeDrawerReal (), "T14: drawer closed before QR real-flow tests");
        check (openDrawerReal (), "T14: drawer opened via real settings button click");
        const std::wstring origCookieEditText = editTextWide (cookieCtl);
        auto replaceCookieTextAsUser = [&] (const std::wstring& text) {
            if (! cookieCtl)
                return;
            SendMessageW (cookieCtl, EM_SETSEL, 0, static_cast<LPARAM> (-1));
            SendMessageW (cookieCtl, EM_REPLACESEL, 0, reinterpret_cast<LPARAM> (text.c_str ()));
        };
        SetEnvironmentVariableW (L"NETMUSIC_API_BASE", qrSrv.BaseUrl ().c_str ());

        // Establish an unlogged baseline through the real Save button so 803 flips topbar state.
        replaceCookieTextAsUser (L"");
        const size_t clearSaveFrom = readLog ().size ();
        check (scrollDrawerRectVisible ("saveBtn") &&
                   PumpUntil ([&] () {
                       return LastLineFor (readLog ().substr (clearSaveFrom), "event=saveSettings ok=1")
                                  .find ("cookieSet=0") != std::string::npos;
                   }, 4000),
               "T14: baseline empty cookie saved via real Save button");
        check (FieldOf (layoutNow (), " authAuthed=") == "0" &&
                   FieldOf (layoutNow (), " authText=") == WideToUtf8 (L"未登录"),
               "T14: topbar starts in unlogged state before 803");

        // 1) 801 -> 802 -> 803 real attempt driven by clicking the scan button.
        const std::wstring qrKey1 = L"4aa71c2e-506e-45d6-8251-a93bbaf70277";
        const std::string muVal = "t14-synthetic-mu-7c9e2b41a6d34f";
        const std::string csrfVal = "t14-synthetic-csrf-3b8d6a2e";
        const std::wstring muName = std::wstring (L"MUSIC") + L"_U";
        const std::wstring expectedLoginCookie = muName + L"=" + Utf8ToWide (muVal) + L"; __csrf=" + Utf8ToWide (csrfVal);
        qrSrv.ClearRequests ();
        qrSrv.SetRoute ("/api/login/qrcode/unikey", qrResp (qrKeyBody (qrKey1)));
        TestHttp::Response r801 = qrResp ("{\"code\":801,\"message\":\"waiting\"}");
        TestHttp::Response r802 = qrResp ("{\"code\":802,\"message\":\"scanned\",\"nickname\":\"t14user\"}");
        TestHttp::Response r803 = qrResp ("{\"code\":803,\"message\":\"ok\"}");
        r803.setCookies = {
            "NMTID=t14-unrelated-cookie; Expires=Wed, 21 Oct 2026 07:28:00 GMT; Path=/; Domain=.music.163.com",
            std::string ("MUSIC") + "_U=" + muVal +
                "; Expires=Thu, 22 Oct 2026 08:00:00 GMT; Path=/; Domain=.music.163.com; HttpOnly",
            "__csrf=" + csrfVal + "; Path=/; Domain=.music.163.com"
        };
        qrSrv.SetRouteSequence ("/api/login/qrcode/client/login", {r801, r802, r803});
        const size_t s1LogFrom = readLog ().size ();
        check (clickQrLoginButtonReal (), "T14: real click on scan-login button dispatched");
        const bool reachedWaiting = PumpUntil ([&] () {
            return FieldOf (layoutNow (), " qrState=") == "2";
        }, 5000);
        check (reachedWaiting, "T14: 801 sequence reaches Waiting via real worker");
        const std::string waitingLayout = layoutNow ();
        double qrBoxR[4] = {0, 0, 0, 0};
        double hdrR[4] = {0, 0, 0, 0};
        rectField (waitingLayout, "qrBox", qrBoxR);
        rectField (waitingLayout, "drawerHeader", hdrR);
        const double s1Scroll = std::strtod (FieldOf (waitingLayout, " drawerScroll=").c_str (), nullptr);
        const double s1H = std::strtod (FieldOf (waitingLayout, " h=").c_str (), nullptr);
        check (qrBoxR[2] - qrBoxR[0] > 140.0 && qrBoxR[3] - qrBoxR[1] > 140.0 &&
                   qrBoxR[1] - s1Scroll >= hdrR[3] - 0.5 && qrBoxR[3] - s1Scroll <= s1H + 0.5 &&
                   FieldOf (waitingLayout, " qrRisk=") == "0",
               "T14: Waiting renders 144 DIP QR matrix rect inside visible drawer body");

        // Wheel over native Cookie EDIT still forwards to drawer scroll during real QR flow.
        if (cookieCtl)
        {
            RECT beforeWheel {};
            GetWindowRect (cookieCtl, &beforeWheel);
            const size_t wheelFrom = readLog ().size ();
            SendMessageW (cookieCtl, WM_MOUSEWHEEL, MAKEWPARAM (0, -48), 0);
            PumpFor (60);
            RECT afterWheel {};
            GetWindowRect (cookieCtl, &afterWheel);
            check (! LastLineFor (readLog ().substr (wheelFrom), "event=drawer-scroll").empty () &&
                       afterWheel.top < beforeWheel.top,
                   "T14: wheel on Cookie EDIT scrolls drawer during real QR flow");
            for (int i = 0; i < 4; ++i)
                SendMessageW (cookieCtl, WM_MOUSEWHEEL, MAKEWPARAM (0, WHEEL_DELTA), 0);
            PumpFor (80);
        }

        const bool reachedScanned = PumpUntil ([&] () {
            return FieldOf (layoutNow (), " qrState=") == "3";
        }, 10000);
        check (reachedScanned, "T14: 802 sequence reaches Scanned via real polling");
        check (FieldOf (layoutNow (), " qrStatusHex=") == WideHex (L"已扫码，请在手机上确认"),
               "T14: Scanned status text is the expected Chinese text");
        const bool reachedConfirmed = PumpUntil ([&] () {
            return FieldOf (layoutNow (), " qrState=") == "4" &&
                   LastLineFor (readLog (), "event=qr-login").find ("ok=1") != std::string::npos;
        }, 10000);
        PumpFor (120);
        check (reachedConfirmed, "T14: 803 sequence reaches Confirmed and logs event=qr-login ok=1");
        const std::string cfgAfter803 = ReadFileBytes (qrCfgPath);
        check (cfgAfter803.find (muVal) != std::string::npos &&
                   cfgAfter803.find (csrfVal) != std::string::npos &&
                   cfgAfter803.find ("t14-unrelated-cookie") == std::string::npos,
               "T14: 803 writes exact MUSIC_U and __csrf (not unrelated first cookie) to isolated config.json");
        check (editTextWide (cookieCtl) == expectedLoginCookie,
               "T14: Cookie EDIT refilled with exact normalized MUSIC_U + __csrf login cookie");
        const std::string confLayout = layoutNow ();
        const std::string authTextAfter = FieldOf (confLayout, " authText=");
        check (FieldOf (confLayout, " authAuthed=") == "1" &&
                   (authTextAfter == WideToUtf8 (L"已设置登录态") || authTextAfter == WideToUtf8 (L"已登录")),
               "T14: topbar login pill updates to logged-in state after 803");
        const std::string s1Log = readLog ().substr (s1LogFrom);
        check (countOccur (s1Log, "event=qr-status code=801") == 1 &&
                   countOccur (s1Log, "event=qr-status code=802") == 1 &&
                   countOccur (s1Log, "event=qr-status code=803") == 1 &&
                   countOccur (s1Log, "event=qr-login ok=1") == 1,
               "T14: QR status and login logs are deduplicated (one per code and one login)");
        check (s1Log.find (muVal) == std::string::npos && s1Log.find (csrfVal) == std::string::npos,
               "T14: bridge log never contains MUSIC_U or __csrf cookie values");
        const int pollCountAfter803 = reqCountPrefix (qrSrv, "/api/login/qrcode/client/login");
        PumpFor (2300);
        check (reqCountPrefix (qrSrv, "/api/login/qrcode/client/login") == pollCountAfter803,
               "T14: polling stops after 803 Confirmed");

        // 2) 801 -> 802 -> 8821 risk-control state and real click on the Cookie guide entry.
        const std::wstring qrKey2 = L"5bb82d3f-617f-46e7-9362-b04ccb180288";
        qrSrv.SetRoute ("/api/login/qrcode/unikey", qrResp (qrKeyBody (qrKey2)));
        qrSrv.SetRouteSequence ("/api/login/qrcode/client/login",
                                {r801, r802, qrResp ("{\"code\":8821,\"message\":\"verify\"}")});
        const size_t s2LogFrom = readLog ().size ();
        check (clickQrLoginButtonReal (), "T14: real click on refresh button for 8821 sequence");
        const bool reachedRisk = PumpUntil ([&] () {
            const std::string l = layoutNow ();
            return FieldOf (l, " qrState=") == "6" && FieldOf (l, " qrRisk=") == "1";
        }, 12000);
        check (reachedRisk, "T14: 801->802->8821 reaches risk-control Error state via real worker");
        const std::string riskLayout = layoutNow ();
        double guideR[4] = {0, 0, 0, 0};
        double riskHdr[4] = {0, 0, 0, 0};
        rectField (riskLayout, "qrCookieBtn", guideR);
        rectField (riskLayout, "drawerHeader", riskHdr);
        const double riskH = std::strtod (FieldOf (riskLayout, " h=").c_str (), nullptr);
        check (FieldOf (riskLayout, " qrStatusHex=") == WideHex (L"触发风控验证（8821）") &&
                   guideR[2] > guideR[0] && guideR[3] > guideR[1] &&
                   guideR[1] >= riskHdr[3] - 0.5 && guideR[3] <= riskH + 0.5 &&
                   ! rectFieldOk (riskLayout, "qrBox"),
               "T14: 8821 shows Chinese risk text and visible guide button in drawer body");
        check (LastLineFor (readLog ().substr (s2LogFrom), "event=qr-error risk=1").find ("code=8821") !=
                   std::string::npos,
               "T14: 8821 logs deduplicated risk error event without cookie data");
        check (readLog ().substr (s2LogFrom).find (muVal) == std::string::npos,
               "T14: 8821 phase log still free of prior cookie value");

        // Scroll slightly down first to verify guide click also scrolls the cookie area back into view.
        SendMessageW (cookieCtl, WM_MOUSEWHEEL, MAKEWPARAM (0, -WHEEL_DELTA), 0);
        PumpFor (80);
        const double scrollBeforeGuide = std::strtod (FieldOf (layoutNow (), " drawerScroll=").c_str (), nullptr);
        check (scrollBeforeGuide > 1.0, "T14: drawer scrolled down before guide click (setup)");
        const size_t guideFrom = readLog ().size ();
        check (clickQrGuideButtonReal (), "T14: real click on Cookie guide button dispatched");
        PumpFor (100);
        const std::string guideLogLine = LastLineFor (readLog ().substr (guideFrom), "event=qr-cookie-guide");
        check (guideLogLine.find ("focus=1") != std::string::npos &&
                   guideLogLine.find ("visible=1") != std::string::npos,
               "T14: guide handler logs focus=1 visible=1");
        check (GetFocus () == cookieCtl, "T14: after real guide click focus is on Cookie EDIT (GetFocus)");
        RECT cookieRectAfterGuide {};
        GetWindowRect (cookieCtl, &cookieRectAfterGuide);
        const RECT hostScreenAfterGuide = hostClientScreenRect ();
        const double afterGuideScroll = std::strtod (FieldOf (layoutNow (), " drawerScroll=").c_str (), nullptr);
        check (afterGuideScroll < scrollBeforeGuide && OwnWindowShown (cookieCtl) &&
                   cookieRectAfterGuide.top >= hostScreenAfterGuide.top + 30 &&
                   cookieRectAfterGuide.bottom <= hostScreenAfterGuide.bottom + 1,
               "T14: guide click scrolls Cookie EDIT into visible drawer area natively");

        // 3) 801 -> 800 Expired sequence, then real refresh button fetches a fresh key.
        const std::wstring qrKey3 = L"6cc93e4a-7280-47f8-a473-c15ddc290399";
        const std::wstring qrKey4 = L"7dd04f5b-8391-4809-b584-d26edd30140a";
        qrSrv.ClearRequests ();
        qrSrv.SetRoute ("/api/login/qrcode/unikey", qrResp (qrKeyBody (qrKey3)));
        qrSrv.SetRouteSequence ("/api/login/qrcode/client/login",
                                {r801, qrResp ("{\"code\":800,\"message\":\"expired\"}")});
        const int keyBeforeExp = reqCountPrefix (qrSrv, "/api/login/qrcode/unikey");
        check (clickQrLoginButtonReal (), "T14: real click on refresh for expired sequence");
        const bool reachedExpired = PumpUntil ([&] () {
            return FieldOf (layoutNow (), " qrState=") == "5";
        }, 10000);
        check (reachedExpired && reqCountPrefix (qrSrv, "/api/login/qrcode/unikey") - keyBeforeExp == 1 &&
                   pollBodyHasKey (qrSrv, qrKey3),
               "T14: 800 sequence reaches Expired using freshly fetched key3");
        const std::string expLayout = layoutNow ();
        check (FieldOf (expLayout, " qrStatusHex=") == WideHex (L"二维码已过期") &&
                   ! rectFieldOk (expLayout, "qrBox") && ! rectFieldOk (expLayout, "qrCookieBtn"),
               "T14: Expired drops QR matrix and guide button and shows expired text");

        qrSrv.SetRoute ("/api/login/qrcode/unikey", qrResp (qrKeyBody (qrKey4)));
        qrSrv.SetRouteSequence ("/api/login/qrcode/client/login", {r801});
        const int keyBeforeRe = reqCountPrefix (qrSrv, "/api/login/qrcode/unikey");
        check (clickQrLoginButtonReal (), "T14: real click on refresh button while Expired");
        const bool reFetchedKey = PumpUntil ([&] () {
            const std::string l = layoutNow ();
            return FieldOf (l, " qrState=") == "2" && rectFieldOk (l, "qrBox");
        }, 5000);
        const bool key4Polled = PumpUntil ([&] () { return pollBodyHasKey (qrSrv, qrKey4); }, 5000);
        check (reFetchedKey && key4Polled && reqCountPrefix (qrSrv, "/api/login/qrcode/unikey") - keyBeforeRe == 1,
               "T14: refresh from Expired fetches new key4 and renders QR again");

        // 4) Two consecutive refreshes while polls are in flight, then immediate close + reopen.
        check (closeDrawerReal () && openDrawerReal (), "T14: drawer reset to Idle before refresh race test");
        RECT cookieRcBaseline {};
        GetWindowRect (cookieCtl, &cookieRcBaseline);
        qrSrv.ClearRequests ();
        const std::wstring kA = L"8ee15a6c-94a2-491a-c695-e37fee40251b";
        const std::wstring kB = L"9ff26b7d-a5b3-4a2b-d7a6-48100f51362c";
        const std::wstring kC = L"a0027c8e-b6c4-4b3c-e8b7-59211a62473d";
        const std::wstring kD = L"b1138d9f-c7d5-4c4d-f9c8-6a322b73584e";
        TestHttp::Response slow801a = r801;
        slow801a.delayMs = 1600;
        qrSrv.SetRouteSequence ("/api/login/qrcode/unikey",
                                {qrResp (qrKeyBody (kA)), qrResp (qrKeyBody (kB)),
                                 qrResp (qrKeyBody (kC)), qrResp (qrKeyBody (kD))});
        qrSrv.SetRouteSequence ("/api/login/qrcode/client/login", {slow801a});
        const size_t raceLogFrom = readLog ().size ();
        check (clickQrLoginButtonReal (), "T14: race attempt A started by real button click");
        check (PumpUntil ([&] () {
                   return reqCountPrefix (qrSrv, "/api/login/qrcode/unikey") == 1 &&
                          FieldOf (layoutNow (), " qrState=") == "2";
               }, 5000),
               "T14: attempt A reached Waiting");
        check (PumpUntil ([&] () { return reqCountPrefix (qrSrv, "/api/login/qrcode/client/login") >= 1; }, 5000),
               "T14: attempt A poll request in flight before refresh 1");
        check (clickQrLoginButtonReal (), "T14: real refresh click 1 accepted");
        check (PumpUntil ([&] () {
                   return reqCountPrefix (qrSrv, "/api/login/qrcode/unikey") == 2 &&
                          countOccur (readLog ().substr (raceLogFrom), "event=qr-key ok=1") == 2 &&
                          FieldOf (layoutNow (), " qrState=") == "2";
               }, 5000),
               "T14: attempt B key applied as current generation");
        check (PumpUntil ([&] () { return reqCountPrefix (qrSrv, "/api/login/qrcode/client/login") >= 2; }, 6000),
               "T14: attempt B poll request in flight before refresh 2");
        check (clickQrLoginButtonReal (), "T14: real refresh click 2 accepted");
        check (PumpUntil ([&] () {
                   return reqCountPrefix (qrSrv, "/api/login/qrcode/unikey") == 3 &&
                          countOccur (readLog ().substr (raceLogFrom), "event=qr-key ok=1") == 3 &&
                          FieldOf (layoutNow (), " qrState=") == "2";
               }, 5000),
               "T14: attempt C key applied as newest generation");
        check (PumpUntil ([&] () { return reqCountPrefix (qrSrv, "/api/login/qrcode/client/login") >= 3; }, 6000),
               "T14: attempt C poll request in flight before immediate close");
        const size_t closeFrom = readLog ().size ();
        check (closeDrawerReal (), "T14: drawer closed immediately during in-flight C poll");
        check (LastLineFor (readLog ().substr (closeFrom), "event=qr-cancel").size () > 0,
               "T14: close during polling cancels current QR generation");
        check (openDrawerReal (), "T14: drawer reopened after rapid refresh sequence");
        const size_t afterReopenLogPos = readLog ().size ();
        RECT cookieRcReopen {};
        GetWindowRect (cookieCtl, &cookieRcReopen);
        const std::string reopenLine = layoutNow ();
        check (FieldOf (reopenLine, " qrState=") == "0" && FieldOf (reopenLine, " qrRisk=") == "0" &&
                   cookieRcReopen.left == cookieRcBaseline.left && cookieRcReopen.top == cookieRcBaseline.top &&
                   OwnWindowShown (cookieCtl),
               "T14: reopened drawer returns to Idle layout with Cookie EDIT at exact initial position");
        PumpFor (2400); // outlast delayed 801 responses from cancelled generations A/B/C
        const std::string postReopenTail = readLog ().substr (afterReopenLogPos);
        check (postReopenTail.find ("event=qr-login") == std::string::npos &&
                   postReopenTail.find ("event=qr-key") == std::string::npos &&
                   postReopenTail.find ("event=qr-status") == std::string::npos &&
                   FieldOf (layoutNow (), " qrState=") == "0",
               "T14: no stale generation key/status/login result takes effect after close and reopen");
        const int keyBeforeD = reqCountPrefix (qrSrv, "/api/login/qrcode/unikey");
        check (clickQrLoginButtonReal () && PumpUntil ([&] () {
                   return reqCountPrefix (qrSrv, "/api/login/qrcode/unikey") - keyBeforeD == 1 &&
                          FieldOf (layoutNow (), " qrState=") == "2" &&
                          rectFieldOk (layoutNow (), "qrBox");
               }, 5000),
               "T14: only fresh post-reopen attempt D applies its key and renders QR");
        // 5) Removed test state-injection message IDs are complete no-ops even in TestMode.
        check (closeDrawerReal () && openDrawerReal (), "T14: clean Idle drawer before removed-ID probes");
        const std::string cfgBeforeRemoved = ReadFileBytes (qrCfgPath);
        const std::string layoutBeforeRemoved = layoutNow ();
        auto projectStateLine = [&] () {
            const size_t from = readLog ().size ();
            SendMessageW (children.host, kMsgProjectStateInfo, 0, 0);
            std::string line = LastLineFor (readLog ().substr (from), "event=project-state-info");
            while (! line.empty () && (line.back () == '\r' || line.back () == '\n'))
                line.pop_back ();
            return line;
        };
        auto trackSummary = [] (const std::string& l) {
            return FieldOf (l, " hasTrack=") + "|" + FieldOf (l, " cacheReady=") + "|" +
                   FieldOf (l, " beatState=") + "|" + FieldOf (l, " titleHex=") + "|" +
                   FieldOf (l, " filePathHex=");
        };
        const std::string projBeforeRemoved = projectStateLine ();
        check (! projBeforeRemoved.empty (), "T14: captured project-state-info baseline before removed-ID probes");
        const std::wstring probePath = L"C:\\nonexistent-t14-probe.wav";
        const std::wstring probeKey = qrKey1;
        const size_t removedLogFrom = readLog ().size ();
        const LRESULT rm1 = SendMessageW (children.host, kRemovedMsgQrTest, 4, 0);
        const LRESULT rm2 = SendMessageW (children.host, kRemovedMsgQrTest, 1,
                                          reinterpret_cast<LPARAM> (probeKey.c_str ()));
        const LRESULT rm3 = SendMessageW (children.host, kRemovedMsgPreviewTrack, 1, 0);
        const LRESULT rm4 = SendMessageW (children.host, kRemovedMsgBeatTest, 1,
                                          reinterpret_cast<LPARAM> (probePath.c_str ()));
        const LRESULT rm5 = SendMessageW (children.host, kRemovedMsgQrStart, 0, 0);
        PumpFor (250);
        const std::string removedTail = readLog ().substr (removedLogFrom);
        const std::string afterRemovedLayout = layoutNow ();
        check (rm1 == 0 && rm2 == 0 && rm3 == 0 && rm4 == 0 && rm5 == 0 &&
                   ReadFileBytes (qrCfgPath) == cfgBeforeRemoved,
               "T14: removed fake-cookie/track/beat/QR messages return 0 and leave config.json untouched in TestMode");
        const std::string projAfterRemoved = projectStateLine ();
        check (FieldOf (afterRemovedLayout, " qrState=") == FieldOf (layoutBeforeRemoved, " qrState=") &&
                   FieldOf (afterRemovedLayout, " page=") == FieldOf (layoutBeforeRemoved, " page=") &&
                   trackSummary (projAfterRemoved) == trackSummary (projBeforeRemoved) &&
                   removedTail.find ("event=qr-test") == std::string::npos &&
                   removedTail.find ("event=qr-login") == std::string::npos &&
                   removedTail.find ("event=qr-start") == std::string::npos &&
                   removedTail.find ("event=analysis") == std::string::npos,
               "T14: removed message IDs leave QR/page/track/beat state unchanged with no side-effect logs");
        // 6) Binary audit: compiled plugin has no fake-cookie sentinel or QR/track hook strings.
        const std::string dllBytes = ReadFileBytes (pluginPath);
        check (dllBytes.size () > 100000 &&
                   dllBytes.find ("editortest-fake-music-u") == std::string::npos &&
                   dllBytes.find ("editortest-csrf") == std::string::npos &&
                   ! BytesContainWide (dllBytes, L"editortest-fake-music-u") &&
                   ! BytesContainWide (dllBytes, L"editortest-csrf") &&
                   ! BytesContainWide (dllBytes, L"event=qr-test") &&
                   ! BytesContainWide (dllBytes, L"节拍测试曲目") &&
                   ! BytesContainWide (dllBytes, L"周杰伦 - 晴天.flac"),
               "T14: built plugin binary contains no fake-cookie sentinel or qr/track test hook strings");
        // 7) Overlong unikey fails QR encoding -> terminal Error, worker cancelled before any poll.
        const std::wstring longKey (140, L'a');
        qrSrv.ClearRequests ();
        qrSrv.SetRoute ("/api/login/qrcode/unikey", qrResp (qrKeyBody (longKey)));
        qrSrv.SetRouteSequence ("/api/login/qrcode/client/login", {r801});
        check (clickQrLoginButtonReal (), "T14: real click on scan button for overlong unikey case");
        const bool encodeErr = PumpUntil ([&] () {
            const std::string l = layoutNow ();
            return FieldOf (l, " qrState=") == "6" &&
                   FieldOf (l, " qrStatusHex=") == WideHex (L"二维码生成失败");
        }, 5000);
        check (encodeErr && FieldOf (layoutNow (), " qrRisk=") == "0" &&
                   LastLineFor (readLog (), "event=qr-key ok=0 encode-failed").size () > 0,
               "T14: overlong unikey enters non-risk QR encode failure Error state");
        PumpFor (2500);
        check (FieldOf (layoutNow (), " qrState=") == "6" &&
                   FieldOf (layoutNow (), " qrStatusHex=") == WideHex (L"二维码生成失败") &&
                   reqCountPrefix (qrSrv, "/api/login/qrcode/client/login") == 0,
               "T14: encode failure cancels worker so zero poll requests occur even after 2.5s");
        // 8) HTTP non-200 responses carrying risk codes 8821 / -462 still enter risk Error + guide.
        TestHttp::Response http403risk8821;
        http403risk8821.status = 403;
        http403risk8821.body = "{\"code\":8821,\"message\":\"risk\"}";
        TestHttp::Response http403riskM462;
        http403riskM462.status = 403;
        http403riskM462.body = "{\"code\":-462,\"message\":\"risk\"}";
        qrSrv.ClearRequests ();
        qrSrv.SetRoute ("/api/login/qrcode/unikey", http403risk8821);
        qrSrv.SetRouteSequence ("/api/login/qrcode/client/login", {r801});
        check (clickQrLoginButtonReal (), "T14: real click on scan button for HTTP 403 key 8821");
        const bool keyHttp8821 = PumpUntil ([&] () {
            const std::string l = layoutNow ();
            return FieldOf (l, " qrState=") == "6" && FieldOf (l, " qrRisk=") == "1";
        }, 5000);
        const std::string http8821Layout = layoutNow ();
        double httpGuideR[4] = {0, 0, 0, 0}, httpHdrR[4] = {0, 0, 0, 0};
        rectField (http8821Layout, "qrCookieBtn", httpGuideR);
        rectField (http8821Layout, "drawerHeader", httpHdrR);
        const double httpScroll = std::strtod (FieldOf (http8821Layout, " drawerScroll=").c_str (), nullptr);
        const double httpH = std::strtod (FieldOf (http8821Layout, " h=").c_str (), nullptr);
        check (keyHttp8821 &&
                   FieldOf (http8821Layout, " qrStatusHex=") == WideHex (L"触发风控验证（8821）") &&
                   httpGuideR[2] > httpGuideR[0] &&
                   httpGuideR[1] - httpScroll >= httpHdrR[3] - 0.5 &&
                   httpGuideR[3] - httpScroll <= httpH + 0.5 &&
                   reqCountPrefix (qrSrv, "/api/login/qrcode/client/login") == 0,
               "T14: HTTP 403 body code=8821 on key endpoint enters risk Error with visible guide and no polling");
        qrSrv.SetRoute ("/api/login/qrcode/unikey", http403riskM462);
        check (clickQrLoginButtonReal (), "T14: real click on scan button for HTTP 403 key -462");
        const bool keyHttp462 = PumpUntil ([&] () {
            const std::string l = layoutNow ();
            return FieldOf (l, " qrState=") == "6" && FieldOf (l, " qrRisk=") == "1" &&
                   FieldOf (l, " qrStatusHex=") == WideHex (L"触发风控拦截（-462）");
        }, 5000);
        check (keyHttp462, "T14: HTTP 403 body code=-462 on key endpoint enters -462 risk Error state");
        const std::wstring qrKeyHttpPoll = L"c114b2f0-1123-4f5e-8a91-2c6d0f9e8871";
        qrSrv.SetRoute ("/api/login/qrcode/unikey", qrResp (qrKeyBody (qrKeyHttpPoll)));
        qrSrv.SetRouteSequence ("/api/login/qrcode/client/login", {http403risk8821});
        check (clickQrLoginButtonReal (), "T14: real click on scan button for HTTP 403 poll 8821");
        const bool pollHttp8821 = PumpUntil ([&] () {
            const std::string l = layoutNow ();
            return FieldOf (l, " qrState=") == "6" && FieldOf (l, " qrRisk=") == "1" &&
                   FieldOf (l, " qrStatusHex=") == WideHex (L"触发风控验证（8821）");
        }, 8000);
        check (pollHttp8821 &&
                   LastLineFor (readLog (), "event=qr-error risk=1").find ("code=8821") != std::string::npos,
               "T14: HTTP 403 body code=8821 on poll endpoint enters risk Error with guide state");
        // 9) Small window (560x460 client) at zoom 150: guide auto-scrolls into view and real click works.
        RECT qrWr {}, qrCr {};
        GetWindowRect (hwnd, &qrWr);
        GetClientRect (hwnd, &qrCr);
        const int qrNcW = static_cast<int> ((qrWr.right - qrWr.left) - (qrCr.right - qrCr.left));
        const int qrNcH = static_cast<int> ((qrWr.bottom - qrWr.top) - (qrCr.bottom - qrCr.top));
        const int qrOrigW = static_cast<int> (qrCr.right - qrCr.left);
        const int qrOrigH = static_cast<int> (qrCr.bottom - qrCr.top);
        auto qrCurZoom = [&] () {
            return static_cast<int> (std::strtol (FieldOf (layoutNow (), " zoom=").c_str (), nullptr, 10));
        };
        auto qrResizeTo = [&] (int cw, int ch) {
            SetWindowPos (hwnd, nullptr, 0, 0, cw + qrNcW, ch + qrNcH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            return PumpUntil ([&] () {
                return FieldOf (layoutNow (), " px=") == std::to_string (cw) + "x" + std::to_string (ch);
            }, 3000);
        };
        auto qrZoomTo = [&] (int target) {
            for (int guard = 0; guard < 24; ++guard)
            {
                const int cur = qrCurZoom ();
                if (cur == target || cur <= 0)
                    return cur;
                SendMessageW (children.host, kMsgZoom,
                              static_cast<WPARAM> (static_cast<INT_PTR> (target > cur ? 1 : -1)), 0);
            }
            return qrCurZoom ();
        };
        qrSrv.SetRoute ("/api/login/qrcode/unikey", http403risk8821);
        const bool smallResized = qrResizeTo (560, 460);
        check (smallResized && qrZoomTo (150) == 150,
               "T14: host resized to 560x460 client at zoom 150 for small risk layout");
        check (clickQrLoginButtonReal (), "T14: real click on scan button in small high-zoom window");
        const bool smallRisk = PumpUntil ([&] () {
            const std::string l = layoutNow ();
            return FieldOf (l, " qrState=") == "6" && FieldOf (l, " qrRisk=") == "1";
        }, 5000);
        const std::string smallRiskLine = layoutNow ();
        double smallGuide[4] = {0, 0, 0, 0}, smallHdr[4] = {0, 0, 0, 0};
        rectField (smallRiskLine, "qrCookieBtn", smallGuide);
        rectField (smallRiskLine, "drawerHeader", smallHdr);
        const double smallScroll = std::strtod (FieldOf (smallRiskLine, " drawerScroll=").c_str (), nullptr);
        const double smallH = std::strtod (FieldOf (smallRiskLine, " h=").c_str (), nullptr);
        check (smallRisk && smallGuide[2] > smallGuide[0] &&
                   smallGuide[1] - smallScroll >= smallHdr[3] - 0.5 &&
                   smallGuide[3] - smallScroll <= smallH + 0.5,
               "T14: at 560x460 and zoom 150 risk guide button auto-scrolls fully inside visible drawer body");
        check (scrollDrawerRectVisible ("qrCookieBtn"),
               "T14: small high-zoom guide button clickable via real scroll + click");
        PumpFor (100);
        check (GetFocus () == cookieCtl &&
                   LastLineFor (readLog (), "event=qr-cookie-guide").find ("visible=1") != std::string::npos,
               "T14: small high-zoom real guide click focuses Cookie EDIT with visible=1");
        check (qrZoomTo (initialZoom) == initialZoom && qrResizeTo (qrOrigW, qrOrigH) &&
                   qrCurZoom () == initialZoom,
               "T14: restored original client size and non-persisted initial zoom after small risk test");
        // Restore original cookie (in-memory via real Save + on-disk exact bytes) and API env.
        replaceCookieTextAsUser (origCookieEditText);
        const size_t restoreSaveFrom = readLog ().size ();
        check (scrollDrawerRectVisible ("saveBtn") &&
                   PumpUntil ([&] () {
                       return LastLineFor (readLog ().substr (restoreSaveFrom), "event=saveSettings ok=1").size () > 0;
                   }, 4000) &&
                   editTextWide (cookieCtl) == origCookieEditText,
               "T14: original cookie restored via real Save button click and edit box verified");
        check (closeDrawerReal (), "T14: drawer closed after real QR flow tests");
        WriteTextFile (qrCfgPath, qrCfgBefore);
        auto asciiHexLower = [] (const std::string& s) {
            static const char kHexDigits[] = "0123456789abcdef";
            std::string out;
            out.reserve (s.size () * 2);
            for (unsigned char c : s)
            {
                out.push_back (kHexDigits[c >> 4]);
                out.push_back (kHexDigits[c & 15]);
            }
            return out;
        };
        const std::string fullQrLog = readLog ();
        check (fullQrLog.find (muVal) == std::string::npos &&
                   fullQrLog.find (csrfVal) == std::string::npos &&
                   fullQrLog.find (asciiHexLower (muVal)) == std::string::npos &&
                   fullQrLog.find (asciiHexLower (csrfVal)) == std::string::npos,
               "T14: entire bridge log contains neither raw nor lowercase-hex cookie values");
        SetEnvironmentVariableW (L"NETMUSIC_API_BASE", hadPrevApiQr ? prevApiQrVal.c_str () : nullptr);
        qrSrv.Stop ();
        SendMessageW (children.host, kMsgPage, 0, 0);
        PumpFor (80);
    }

    // ---- T15: settings drawer "05 版本与更新" real-UI flow driven by a loopback-scripted GitHub API.
    // Every transition is triggered by a real mouse click on the rendered update button; the worker
    // thread only talks to the loopback server (production URL is never contacted). ----
    if (children.host)
    {
        TestHttp::Server updSrv;
        check (updSrv.Start (), "T15: local update HTTP server started");
        wchar_t prevUpdBase[2048] {};
        const DWORD prevUpdBaseLen = GetEnvironmentVariableW (L"NETMUSIC_UPDATE_API_BASE", prevUpdBase, 2048);
        const bool hadPrevUpdBase = prevUpdBaseLen > 0 && prevUpdBaseLen < 2048;
        const std::wstring prevUpdBaseVal =
            hadPrevUpdBase ? std::wstring (prevUpdBase, prevUpdBaseLen) : std::wstring ();
        check (closeDrawerReal () && openDrawerReal (),
               "T15: drawer opened via real settings button click for update tests");
        SetEnvironmentVariableW (L"NETMUSIC_UPDATE_API_BASE", updSrv.BaseUrl ().c_str ());

        // The plugin under test is loaded from dist/; derive a strictly newer version from VERSION.
        std::string verRaw = ReadFileBytes (repoRoot / L"VERSION");
        while (! verRaw.empty () &&
               (verRaw.back () == '\n' || verRaw.back () == '\r' || verRaw.back () == ' '))
            verRaw.pop_back ();
        const std::wstring curVer = Utf8ToWide (verRaw);
        long long vMajor = 0, vMinor = 0, vPatch = 0;
        const int verParts = std::swscanf (curVer.c_str (), L"%lld.%lld.%lld", &vMajor, &vMinor, &vPatch);
        check (verParts == 3 && vMajor >= 0 && vMinor >= 0, "T15: repo VERSION parses as X.Y.Z");
        const std::wstring newVer = std::to_wstring (vMajor) + L"." + std::to_wstring (vMinor + 1) + L".0";
        const std::string setupName = "Netmusic-" + WideToUtf8 (newVer) + "-win-x64-setup.exe";
        const std::wstring setupNameW = Utf8ToWide (setupName);
        const std::string apiPath = "/repos/G1oow/Netmusic/releases/latest";
        const std::string updBase = WideToUtf8 (updSrv.BaseUrl ());
        const std::string exeUrl = updBase + "/dl/exe";
        const std::string shaUrl = updBase + "/dl/sha";
        const std::filesystem::path updatesDir = sandbox.dataDir / L"updates";
        const std::filesystem::path finalPath = updatesDir / setupNameW;
        const std::filesystem::path partPath = updatesDir / (setupNameW + L".part");
        std::error_code updEc;
        std::filesystem::remove_all (updatesDir, updEc);
        updEc.clear ();

        // Deterministic 4096-byte fake installer (MZ header + LCG body). Its SHA-256 was computed
        // offline (node:crypto) for exactly this generator; editortest links no CNG/hash code.
        std::string payload (4096u, '\0');
        payload[0] = 'M';
        payload[1] = 'Z';
        uint32_t prng = 0x13579BDFu;
        for (size_t i = 2; i < payload.size (); ++i)
        {
            prng = prng * 1664525u + 1013904223u;
            payload[i] = static_cast<char> ((prng >> 24) & 0xFF);
        }
        const std::string goodSha = "37c3456779ad144119bc9d45fb542bf33c58b0a11a19059133a9105d90b0d446";
        const std::string wrongSha = "0000000000000000000000000000000000000000000000000000000000000000";

        auto updResp = [] (int status, const std::string& body) {
            TestHttp::Response r;
            r.status = status;
            r.body = body;
            return r;
        };
        auto updBytes = [] (const std::string& body) {
            TestHttp::Response r;
            r.contentType = "application/octet-stream";
            r.body = body;
            return r;
        };
        auto releaseJson = [&] (const std::wstring& ver) {
            return std::string ("{\"tag_name\":\"v") + WideToUtf8 (ver) +
                   "\",\"draft\":false,\"prerelease\":false,\"assets\":[" + "{\"name\":\"" + setupName +
                   "\",\"browser_download_url\":\"" + exeUrl + "\",\"size\":" +
                   std::to_string (payload.size ()) + "}," + "{\"name\":\"" + setupName +
                   ".sha256\",\"browser_download_url\":\"" + shaUrl + "\",\"size\":120}]}";
        };
        auto updStateNow = [&] () {
            return static_cast<int> (std::strtol (FieldOf (layoutNow (), " updateState=").c_str (), nullptr, 10));
        };
        auto hexToUtf8 = [] (const std::string& hex) {
            auto nib = [] (char c) -> int {
                if (c >= '0' && c <= '9')
                    return c - '0';
                if (c >= 'a' && c <= 'f')
                    return c - 'a' + 10;
                if (c >= 'A' && c <= 'F')
                    return c - 'A' + 10;
                return -1;
            };
            std::string out;
            for (size_t i = 0; i + 1 < hex.size (); i += 2)
            {
                const int hi = nib (hex[i]);
                const int lo = nib (hex[i + 1]);
                if (hi < 0 || lo < 0)
                    return std::string ();
                out.push_back (static_cast<char> ((hi << 4) | lo));
            }
            return out;
        };
        // Status text is laid out in at most two lines; longer strings are cut by two chars + "…".
        auto shownFitsOrTruncated = [&hexToUtf8] (const std::string& hex, const std::string& fullUtf8) {
            const std::string shown = hexToUtf8 (hex);
            if (shown == fullUtf8)
                return true;
            const std::string ell = "\xE2\x80\xA6";
            if (shown.size () <= ell.size () ||
                shown.compare (shown.size () - ell.size (), ell.size (), ell) != 0)
                return false;
            const std::string head = shown.substr (0, shown.size () - ell.size ());
            return ! head.empty () && fullUtf8.rfind (head, 0) == 0;
        };

        // 1) Latest tag equals the running version -> UpToDate.
        updSrv.SetRoute (apiPath, updResp (200, releaseJson (curVer)));
        const size_t upToDateFrom = readLog ().size ();
        check (scrollDrawerRectVisible ("updateBtn"), "T15: real click on the update button (first check) dispatched");
        const bool upToDate = PumpUntil ([&] () { return updStateNow () == 2; }, 10000);
        const std::string upToDateLayout = layoutNow ();
        const std::string upToDateLog = readLog ().substr (upToDateFrom);
        check (upToDate && FieldOf (upToDateLayout, " updateStatusHex=") == WideHex (L"已是最新版本"),
               "T15: same-version release reaches UpToDate and shows the up-to-date text");
        check (LastLineFor (upToDateLog, "event=update-check ok=1 newer=0 reason=uptodate")
                       .find ("latest=" + verRaw) != std::string::npos,
               "T15: update-check logs reason=uptodate with the latest release version");
        check (updSrv.Requests ().size () == 1 && updSrv.Requests ().back ().target == apiPath &&
                   updSrv.Requests ().back ().Header ("accept") == "application/vnd.github+json" &&
                   updSrv.Requests ().back ().Header ("user-agent").rfind ("Netmusic-VST/", 0) == 0,
               "T15: update check hit the overridden loopback API with GitHub JSON headers");

        // 2) Newer release whose .sha256 disagrees with the streamed bytes -> Error, nothing kept.
        updSrv.SetRoute (apiPath, updResp (200, releaseJson (newVer)));
        updSrv.SetRoute ("/dl/sha", updBytes (wrongSha + "  " + setupName + "\n"));
        updSrv.SetRoute ("/dl/exe", updBytes (payload));
        const size_t hashErrFrom = readLog ().size ();
        check (scrollDrawerRectVisible ("updateBtn"), "T15: real click on the update button (retry from UpToDate) dispatched");
        const bool hashError = PumpUntil ([&] () { return updStateNow () == 8; }, 15000);
        const std::string hashErrLayout = layoutNow ();
        const std::string hashErrLog = readLog ().substr (hashErrFrom);
        const std::string hashErrStatus = hexToUtf8 (FieldOf (hashErrLayout, " updateStatusHex="));
        check (hashError && hashErrStatus.rfind (WideToUtf8 (L"SHA-256 校验失败"), 0) == 0,
               "T15: SHA-256 mismatch ends in Error and shows the Chinese hash-mismatch text");
        check (LastLineFor (hashErrLog, "event=update-download ok=0").find ("SHA-256") != std::string::npos,
               "T15: failed download logs event=update-download ok=0 with the SHA-256 error");
        check (! std::filesystem::exists (finalPath, updEc) && ! std::filesystem::exists (partPath, updEc),
               "T15: hash-mismatch download leaves neither the setup exe nor a .part file");
        updEc.clear ();

        // 3) Correct .sha256 -> ReadyToInstall with the verified setup exe under <DataDir>/updates.
        updSrv.SetRoute ("/dl/sha", updBytes (goodSha + "  " + setupName + "\n"));
        const size_t readyFrom = readLog ().size ();
        check (scrollDrawerRectVisible ("updateBtn"), "T15: real click on the update button (retry from Error) dispatched");
        const bool ready = PumpUntil ([&] () { return updStateNow () == 6; }, 20000);
        const std::string readyLayout = layoutNow ();
        const std::string readyLog = readLog ().substr (readyFrom);
        check (ready &&
                   LastLineFor (readyLog, "event=update-download ok=1 ver=" + WideToUtf8 (newVer))
                           .find ("sha256=" + goodSha) != std::string::npos,
               "T15: verified download reaches ReadyToInstall and logs ver/sha256");
        check (shownFitsOrTruncated (FieldOf (readyLayout, " updateStatusHex="),
                                     WideToUtf8 (L"新版本 v" + newVer +
                                                 L" 已下载并通过 SHA-256 校验，请保存工程")),
               "T15: ReadyToInstall shows the downloaded-and-verified status text");
        check (std::filesystem::exists (finalPath, updEc) && ! updEc &&
                   ReadFileBytes (finalPath) == payload && ! std::filesystem::exists (partPath, updEc),
               "T15: verified setup exe written to <DataDir>/updates with exact bytes and no .part left");
        check (FieldOf (readyLayout, " settingsOpen=") == "1" && rectFieldOk (readyLayout, "updateBtn"),
               "T15: update section stays laid out inside the open drawer after ReadyToInstall");
        // Never click the update button again: ReadyToInstall would ShellExecute the fake setup.
        check (readyLog.find ("event=update-launch") == std::string::npos,
               "T15: no installer launch is logged before the user confirms");
        updSrv.Stop ();
        SetEnvironmentVariableW (L"NETMUSIC_UPDATE_API_BASE",
                                 hadPrevUpdBase ? prevUpdBaseVal.c_str () : nullptr);
        check (closeDrawerReal (), "T15: drawer closed after update flow tests");
        std::filesystem::remove_all (updatesDir, updEc);
    }

    // ---- T11: drawer child clipping/focus handoff, shared shortcuts + GetKeyState hook,
    //           IME composition gating, placeholder paint and combo/owner-draw metrics ----
    if (children.host && children.linkEdit)
    {
        children = CollectChildren (hwnd);
        HWND cookieCtl = GetDlgItem (children.host, 104);
        HWND qualityCtl = GetDlgItem (children.host, 102);
        HWND fontCtl = GetDlgItem (children.host, 103);
        auto getTextW = [] (HWND ctl) {
            const int n = ctl ? GetWindowTextLengthW (ctl) : 0;
            std::wstring t (static_cast<size_t> (n) + 1, L'\0');
            const int got = ctl ? GetWindowTextW (ctl, t.data (), n + 1) : 0;
            t.resize (static_cast<size_t> (got));
            return t;
        };
        auto t11LayoutLine = [&] () -> std::string {
            const size_t before = readLog ().size ();
            SendMessageW (children.host, kMsgLayoutRects, 0, 0);
            const std::string full = readLog ();
            const std::string tail = full.size () > before ? full.substr (before) : std::string ();
            std::string line = LastLineFor (tail, "event=layout-rects");
            while (! line.empty () && (line.back () == '\r' || line.back () == '\n'))
                line.pop_back ();
            return line;
        };
        auto t11Rect = [] (const std::string& line, const char* key, double out[4]) {
            out[0] = out[1] = out[2] = out[3] = 0.0;
            const std::string s = FieldOf (line, std::string (key) + "=");
            std::sscanf (s.c_str (), "%lf,%lf,%lf,%lf", &out[0], &out[1], &out[2], &out[3]);
        };
        auto t11Scale = [&] () -> double {
            const std::string l = t11LayoutLine ();
            const double dpi = std::strtod (FieldOf (l, "dpi=").c_str (), nullptr);
            const double zoom = std::strtod (FieldOf (l, "zoom=").c_str (), nullptr);
            return (dpi > 0 ? dpi / 96.0 : 1.0) * (zoom > 0 ? zoom / 100.0 : 1.0);
        };
        auto setCtrlDelta = [&] (int delta) {
            const WPARAM wp = static_cast<WPARAM> (MAKELONG (0, static_cast<WORD> (static_cast<short> (delta))));
            SendMessageW (children.host, WM_MOUSEWHEEL, wp, 0);
            PumpFor (25);
        };
        auto setWheelToScroll = [&] (double targetScroll) {
            for (int pass = 0; pass < 6; ++pass)
            {
                const double cur = std::strtod (FieldOf (t11LayoutLine (), "drawerScroll=").c_str (), nullptr);
                const double diff = targetScroll - cur;
                if (std::fabs (diff) < 0.6)
                    break;
                const double raw = -diff / 48.0 * WHEEL_DELTA;
                int delta = static_cast<int> (std::lround (raw));
                if (delta == 0)
                    delta = diff > 0 ? -2 : 2;
                setCtrlDelta (delta);
            }
        };
        // Click close through the real child at that point (ChildWindowFromPoint): if a native
        // child covered the close button it would receive the click and the drawer would stay open.
        auto clickCloseButtonReal = [&] () -> bool {
            const std::string l = t11LayoutLine ();
            double closeR[4];
            t11Rect (l, "drawerClose", closeR);
            const double sc = t11Scale ();
            POINT pt {static_cast<LONG> (std::lround ((closeR[0] + closeR[2]) * 0.5 * sc)),
                      static_cast<LONG> (std::lround ((closeR[1] + closeR[3]) * 0.5 * sc))};
            HWND target = ChildWindowFromPoint (children.host, pt);
            if (target != children.host)
                return false;
            const LPARAM lp = MAKELPARAM (pt.x, pt.y);
            SendMessageW (target, WM_LBUTTONDOWN, MK_LBUTTON, lp);
            SendMessageW (target, WM_LBUTTONUP, 0, lp);
            PumpFor (600);
            const double anim = std::strtod (FieldOf (t11LayoutLine (), "drawerAnim=").c_str (), nullptr);
            return anim < 0.01;
        };
        auto focusInPluginChild = [&] () -> bool {
            HWND f = GetFocus ();
            return f && f != hwnd && (f == children.host || IsChild (children.host, f));
        };
        auto setKeyStateVk = [] (int vk, bool down) {
            BYTE ks[256] {};
            GetKeyboardState (ks);
            ks[vk] = down ? 0x80 : 0x00;
            SetKeyboardState (ks);
        };
        auto setCtrlModifier = [] (bool down) {
            BYTE ks[256] {};
            GetKeyboardState (ks);
            ks[VK_CONTROL] = ks[VK_LCONTROL] = down ? 0x80 : 0x00;
            ks[VK_RCONTROL] = 0x00;
            SetKeyboardState (ks);
        };
        auto writeClipboardW = [&] (const wchar_t* text) {
            if (! OpenClipboard (hwnd))
                return false;
            EmptyClipboard ();
            const SIZE_T bytes = (std::wcslen (text) + 1) * sizeof (wchar_t);
            HGLOBAL h = GlobalAlloc (GMEM_MOVEABLE, bytes);
            if (h)
            {
                void* p = GlobalLock (h);
                if (p)
                    std::memcpy (p, text, bytes);
                GlobalUnlock (h);
                SetClipboardData (CF_UNICODETEXT, h);
            }
            CloseClipboard ();
            return h != nullptr;
        };
        auto readClipboardW = [&] () -> std::wstring {
            std::wstring out;
            if (OpenClipboard (hwnd))
            {
                if (HANDLE h = GetClipboardData (CF_UNICODETEXT))
                    if (const wchar_t* p = static_cast<const wchar_t*> (GlobalLock (h)))
                    {
                        out = p;
                        GlobalUnlock (h);
                    }
                CloseClipboard ();
            }
            return out;
        };

        const std::wstring origLinkText = getTextW (children.linkEdit);
        const std::wstring origCookieText = getTextW (cookieCtl);
        BYTE origKeyState[256] {};
        GetKeyboardState (origKeyState);
        RECT origOuterWr {}, origOuterCr {};
        GetWindowRect (hwnd, &origOuterWr);
        GetClientRect (hwnd, &origOuterCr);
        const int origClientW = origOuterCr.right - origOuterCr.left;
        const int origClientH = origOuterCr.bottom - origOuterCr.top;
        const int ncW = static_cast<int> ((origOuterWr.right - origOuterWr.left) - origClientW);
        const int ncH = static_cast<int> ((origOuterWr.bottom - origOuterWr.top) - origClientH);
        auto resizeClient = [&] (int cw, int ch) {
            SetWindowPos (hwnd, nullptr, 0, 0, cw + ncW, ch + ncH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            const std::string want = "px=" + std::to_string (cw) + "x" + std::to_string (ch);
            return PumpUntil (
                [&] () { return LastLineFor (readLog (), "event=layout width=").find (want) != std::string::npos; },
                2500);
        };

        SendMessageW (children.host, kMsgOpenSettings, 0, 0);
        SendMessageW (children.host, kMsgPage, 0, 0);
        PumpFor (500);
        SetWindowTextW (children.linkEdit, L"");
        SetActiveWindow (hwnd);
        SetFocus (children.host);

        // --- A. Native-child visibility inside body + close button clicks at many scroll offsets ---
        check (resizeClient (700, 460), "T11: host resized to 700x460 client for drawer scroll tests");
        SendMessageW (children.host, kMsgOpenSettings, 1, 0);
        PumpFor (500);
        const std::string baseLine = t11LayoutLine ();
        double hdrR[4], ceR[4], qR[4], fR[4];
        t11Rect (baseLine, "drawerHeader", hdrR);
        t11Rect (baseLine, "cookieEdit", ceR);
        t11Rect (baseLine, "qualityCombo", qR);
        t11Rect (baseLine, "fontCombo", fR);
        const double hdrBottom = hdrR[3];
        // Offset that leaves Cookie EDIT partially exposed above the header bottom edge.
        const double partialScroll = ceR[1] - hdrBottom + 14.0;
        const double maxScrollAtStart = std::strtod (FieldOf (baseLine, "drawerScrollMax=").c_str (), nullptr);
        const double positions[6] = {0.0, 12.0, std::max (partialScroll - 6.0, 1.0), partialScroll,
                                     std::min (partialScroll + 20.0, maxScrollAtStart), -1.0};
        int posChecked = 0;
        bool overlapViolation = false;
        bool partialHiddenSeen = false;
        bool partialHiddenAll = true;
        bool previewDrawn = false;
        bool fullVisibleOk = true;
        bool closePointUnobstructed = true;
        for (double target : positions)
        {
            const double maxScroll = std::strtod (FieldOf (t11LayoutLine (), "drawerScrollMax=").c_str (), nullptr);
            const double goal = target < 0 ? maxScroll : std::min (target, maxScroll);
            setWheelToScroll (goal);
            PumpFor (40);
            const std::string line = t11LayoutLine ();
            const double actualScroll = std::strtod (FieldOf (line, "drawerScroll=" ).c_str (), nullptr);
            const double scale = t11Scale ();
            RECT hostCr {};
            GetClientRect (children.host, &hostCr);
            HWND drawerControls[3] = {cookieCtl, qualityCtl, fontCtl};
            for (HWND ctl : drawerControls)
            {
                if (! ctl || ! IsWindowVisible (ctl))
                    continue;
                RECT r {};
                GetWindowRect (ctl, &r);
                POINT origin {0, 0};
                ClientToScreen (children.host, &origin);
                const double topDip = (r.top - origin.y) / scale;
                const double botDip = (r.bottom - origin.y) / scale;
                if (topDip < hdrBottom - 0.5 || botDip > (hostCr.bottom - hostCr.top) / scale + 2.0)
                    overlapViolation = true;
            }
            const double cookieShiftTop = ceR[1] - actualScroll;
            const double cookieShiftBot = ceR[3] - actualScroll;
            const double windowDipH = (hostCr.bottom - hostCr.top) / scale;
            const double basesTop[3] = {ceR[1], qR[1], fR[1]};
            const double basesBot[3] = {ceR[3], qR[3], fR[3]};
            for (int ci = 0; ci < 3; ++ci)
            {
                const bool wantNative = (basesTop[ci] - actualScroll) >= hdrBottom - 1e-4 &&
                                        (basesBot[ci] - actualScroll) <= windowDipH + 1e-4;
                if (OwnWindowShown (drawerControls[ci]) != wantNative)
                    overlapViolation = true;
            }
            if (actualScroll < 10.0)
                fullVisibleOk = fullVisibleOk && OwnWindowShown (cookieCtl);
            if (cookieShiftTop < hdrBottom - 1.0 && cookieShiftBot > hdrBottom + 10.0)
            {
                if (! OwnWindowShown (cookieCtl))
                {
                    partialHiddenSeen = true;
                    SetWindowTextW (cookieCtl, L"T11_PREVIEW_SENTINEL_TEXT_0123456789");
                    SendMessageW (children.host, kMsgSnapshot, 0, 0);
                    const std::string snapWithText = ReadFileBytes (snapshotPath);
                    SetWindowTextW (cookieCtl, L"");
                    SendMessageW (children.host, kMsgSnapshot, 0, 0);
                    const std::string snapEmpty = ReadFileBytes (snapshotPath);
                    if (! snapWithText.empty () && snapWithText != snapEmpty)
                        previewDrawn = true;
                    SetWindowTextW (cookieCtl, origCookieText.c_str ());
                }
                else
                    partialHiddenAll = false;
            }
            double closeR[4];
            t11Rect (line, "drawerClose", closeR);
            const double sc2 = t11Scale ();
            POINT cpt {static_cast<LONG> (std::lround ((closeR[0] + closeR[2]) * 0.5 * sc2)),
                       static_cast<LONG> (std::lround ((closeR[1] + closeR[3]) * 0.5 * sc2))};
            if (ChildWindowFromPoint (children.host, cpt) != children.host)
                closePointUnobstructed = false;
            if (clickCloseButtonReal ())
                ++posChecked;
            SendMessageW (children.host, kMsgOpenSettings, 1, 0);
            PumpFor (500);
        }
        check (! overlapViolation, "T11: native drawer child visibility matches full-body containment and never overlaps header");
        check (fullVisibleOk, "T11: Cookie EDIT stays native-visible while fully inside drawer body");
        check (partialHiddenSeen && partialHiddenAll && previewDrawn,
               "T11: partially exposed Cookie EDIT is hidden natively and drawn by clipped D2D preview");
        check (closePointUnobstructed && posChecked == 6,
               "T11: close button unobstructed and real hit-tested clicks close drawer at 6 scroll offsets");

        // --- B. Focus handoff to plugin child window when closing via button or Esc ---
        const bool caseEsc[4] = {false, true, false, true};
        const bool caseCombo[4] = {false, false, true, true};
        for (int i = 0; i < 4; ++i)
        {
            SendMessageW (children.host, kMsgOpenSettings, 0, 0);
            PumpFor (450);
            SendMessageW (children.host, kMsgOpenSettings, 1, 0);
            PumpFor (500);
            HWND targetCtl = caseCombo[i] ? qualityCtl : cookieCtl;
            SetActiveWindow (hwnd);
            SetFocus (targetCtl);
            const bool hadFocus = GetFocus () == targetCtl;
            bool closedOk = false;
            if (caseEsc[i])
            {
                SendMessageW (targetCtl, WM_KEYDOWN, VK_ESCAPE, 0);
                PumpFor (600);
                closedOk = std::strtod (FieldOf (t11LayoutLine (), "drawerAnim=").c_str (), nullptr) < 0.01;
            }
            else
                closedOk = clickCloseButtonReal ();
            check (hadFocus && closedOk && focusInPluginChild (),
                   caseCombo[i]
                       ? (caseEsc[i] ? "T11: focus on quality combo + Esc closes drawer with focus in plugin child window"
                                     : "T11: focus on quality combo + close click closes drawer with focus in plugin child window")
                       : (caseEsc[i] ? "T11: focus on Cookie EDIT + Esc closes drawer with focus in plugin child window"
                                     : "T11: focus on Cookie EDIT + close click closes drawer with focus in plugin child window"));
        }

        // --- C. GetKeyState-based hook, external modifier release, non-composing shortcuts ---
        // Deliver one key through the thread WH_KEYBOARD hook decision first (exact KeyboardHookProc),
        // and only when the hook does not swallow (returns 0) run the host loop's TranslateAccelerator
        // -> TranslateMessage -> DispatchMessage sequence. PostMessageW bypasses WH_KEYBOARD on Win32.
        auto deliverKey = [&] (HWND target, WPARAM vk, LPARAM lp) -> LRESULT {
            const LRESULT hookRet = SendMessageW (children.host, kMsgHookKeyTest, vk, lp);
            if (hookRet != 0)
                return hookRet;
            MSG m {};
            m.hwnd = target;
            m.message = WM_KEYDOWN;
            m.wParam = vk;
            m.lParam = lp;
            m.time = GetTickCount ();
            GetCursorPos (&m.pt);
            if (gHostAccel && TranslateAcceleratorW (gHostWnd, gHostAccel, &m))
                return 1;
            TranslateMessage (&m);
            DispatchMessageW (&m);
            PumpFor (40); // dispatch any WM_CHAR posted by TranslateMessage
            return 0;
        };
        SendMessageW (children.host, kMsgPage, 0, 0);
        PumpFor (100);
        SetActiveWindow (hwnd);
        SetFocus (children.linkEdit);
        check (GetFocus () == children.linkEdit, "T11: URL EDIT holds thread focus for hook tests");
        SetWindowTextW (children.linkEdit, L"https://music.163.com/song?id=1333340512");
        SendMessageW (children.linkEdit, EM_SETSEL, 0, 0);
        setCtrlModifier (true);
        gAccelHits = 0;
        const LRESULT ctrlASwallowed = deliverKey (children.linkEdit, 'A', 1);
        DWORD selS = 0, selE = 0;
        SendMessageW (children.linkEdit, EM_GETSEL, reinterpret_cast<WPARAM> (&selS),
                      reinterpret_cast<LPARAM> (&selE));
        check (ctrlASwallowed == 1 && selS == 0 && selE == 40 && gAccelHits == 0,
               "T11: hook swallows Ctrl+A via GetKeyState and selects all with host accelerator hits 0");
        setCtrlModifier (false);
        SetWindowTextW (children.linkEdit, L"xyz");
        SendMessageW (children.linkEdit, EM_SETSEL, 3, 3);
        gAccelHits = 0;
        const LRESULT releasedHookRet = SendMessageW (children.host, kMsgHookKeyTest, 'A', 1);
        deliverKey (children.linkEdit, 'A', 1);
        const std::wstring afterA = getTextW (children.linkEdit);
        SendMessageW (children.linkEdit, EM_GETSEL, reinterpret_cast<WPARAM> (&selS),
                      reinterpret_cast<LPARAM> (&selE));
        check (releasedHookRet == 0 && afterA == L"xyza" && selS == 4 && selE == 4 && gAccelHits == 0,
               "T11: after external Ctrl release plain 'a' types into URL EDIT instead of select-all");
        SetWindowTextW (children.linkEdit, L"abcDEF");
        SendMessageW (children.linkEdit, EM_SETSEL, 0, 3);
        gAccelHits = 0;
        setCtrlModifier (true);
        deliverKey (children.linkEdit, 'C', 1);
        check (readClipboardW () == L"abc" && gAccelHits == 0,
               "T11: Ctrl+C copies selection via shared shortcut");
        SetWindowTextW (children.linkEdit, L"start|");
        SendMessageW (children.linkEdit, EM_SETSEL, 6, 6);
        writeClipboardW (L"clip");
        gAccelHits = 0;
        deliverKey (children.linkEdit, 'V', 1);
        setCtrlModifier (false);
        check (getTextW (children.linkEdit) == L"start|clip" && gAccelHits == 0,
               "T11: Ctrl+V pastes via shared shortcut without duplicate WM_CHAR");
        SetWindowTextW (children.linkEdit, L"abcd");
        SendMessageW (children.linkEdit, EM_SETSEL, 4, 4);
        gAccelHits = 0;
        deliverKey (children.linkEdit, VK_BACK, 1);
        check (getTextW (children.linkEdit) == L"abc" && gAccelHits == 0,
               "T11: non-composing Backspace deletes once via hook with host accelerator hits 0");
        SendMessageW (children.linkEdit, EM_SETSEL, 0, 0);
        gAccelHits = 0;
        deliverKey (children.linkEdit, VK_DELETE, 1);
        check (getTextW (children.linkEdit) == L"bc" && gAccelHits == 0,
               "T11: non-composing Delete deletes once via hook with host accelerator hits 0");
        SetWindowTextW (children.linkEdit, L"");
        SetFocus (children.linkEdit);
        gAccelHits = 0;
        const size_t enterLogBefore = readLog ().size ();
        deliverKey (children.linkEdit, VK_RETURN, 1);
        PumpFor (150);
        const std::string enterTail = readLog ().substr (enterLogBefore);
        check (LastLineFor (enterTail, "event=banner").find ("level=1") != std::string::npos && gAccelHits == 0,
               "T11: non-composing Enter triggers resolve locally with host accelerator hits 0");
        SendMessageW (children.linkEdit, WM_KEYDOWN, VK_ESCAPE, 0);
        PumpFor (60);
        SendMessageW (children.linkEdit, WM_KEYDOWN, VK_ESCAPE, 0);
        PumpFor (60);

        SetWindowTextW (children.linkEdit, L"subclass");
        SendMessageW (children.linkEdit, EM_SETSEL, 0, 0);
        setCtrlModifier (true);
        SendMessageW (children.linkEdit, WM_KEYDOWN, 'A', 0);
        setCtrlModifier (false);
        SendMessageW (children.linkEdit, EM_GETSEL, reinterpret_cast<WPARAM> (&selS),
                      reinterpret_cast<LPARAM> (&selE));
        check (selS == 0 && selE == 8, "T11: subclass WM_KEYDOWN Ctrl+A uses shared action directly");
        SendMessageW (children.linkEdit, WM_CHAR, 0x01, 0);
        SendMessageW (children.linkEdit, EM_GETSEL, reinterpret_cast<WPARAM> (&selS),
                      reinterpret_cast<LPARAM> (&selE));
        check (selS == 0 && selE == 8, "T11: WM_CHAR 0x01 fallback uses shared SelectAll action");

        SetWindowTextW (children.linkEdit, L"altkey");
        SendMessageW (children.linkEdit, EM_SETSEL, 2, 2);
        setKeyStateVk (VK_MENU, true);
        SendMessageW (children.linkEdit, WM_KEYDOWN, 'A', 0);
        setKeyStateVk (VK_MENU, false);
        SendMessageW (children.linkEdit, EM_GETSEL, reinterpret_cast<WPARAM> (&selS),
                      reinterpret_cast<LPARAM> (&selE));
        check (!(selS == 0 && selE == 6), "T11: Alt+A is not mapped to SelectAll shortcut");

        // --- D. Simulated IME composition: Backspace/Enter pass through hook without replay ---
        auto runImeCase = [&] (HWND target, const std::function<LRESULT (HWND, WPARAM, LPARAM)>& deliver) -> bool {
            HIMC himc = ImmCreateContext ();
            HIMC oldImc = himc ? ImmAssociateContext (target, himc) : nullptr;
            bool ok = false;
            if (himc)
            {
                ImmSetOpenStatus (himc, TRUE);
                wchar_t comp[] = L"ni";
                ImmSetCompositionStringW (himc, SCS_SETSTR, comp, 4, nullptr, 0);
                SendMessageW (target, WM_IME_STARTCOMPOSITION, 0, 0);
                SendMessageW (target, WM_IME_COMPOSITION, GCS_COMPSTR, 0);
                const LONG compBytes = ImmGetCompositionStringW (himc, GCS_COMPSTR, nullptr, 0);
                if (compBytes > 0)
                {
                    const std::wstring textBefore = getTextW (target);
                    gAccelHits = 0;
                    deliver (target, VK_BACK, 1);
                    PumpFor (80);
                    const std::wstring textAfterBack = getTextW (target);
                    const int backHits = gAccelHits;
                    gAccelHits = 0;
                    deliver (target, VK_RETURN, 1);
                    PumpFor (80);
                    const std::wstring textAfterEnter = getTextW (target);
                    ok = backHits > 0 && gAccelHits > 0 && textAfterBack == textBefore &&
                         textAfterEnter == textBefore;
                }
                ImmNotifyIME (himc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
                SendMessageW (target, WM_IME_ENDCOMPOSITION, 0, 0);
                ImmAssociateContext (target, oldImc);
                ImmDestroyContext (himc);
            }
            return ok;
        };
        // Candidate-window open flag must protect Backspace even when GCS_COMPSTR is empty.
        SetWindowTextW (children.linkEdit, L"cand");
        SendMessageW (children.linkEdit, EM_SETSEL, 4, 4);
        SetActiveWindow (hwnd);
        SetFocus (children.linkEdit);
        SendMessageW (children.linkEdit, WM_IME_NOTIFY, IMN_CHANGECANDIDATE, 0);
        const LRESULT candHookBack = SendMessageW (children.host, kMsgHookKeyTest, VK_BACK, 1);
        SendMessageW (children.linkEdit, WM_KEYDOWN, VK_BACK, 1); // consumes pass-through token, no text edit
        const std::wstring candDuringText = getTextW (children.linkEdit);
        SendMessageW (children.linkEdit, WM_IME_NOTIFY, IMN_CLOSECANDIDATE, 0);
        const LRESULT candClosedHookBack = SendMessageW (children.host, kMsgHookKeyTest, VK_BACK, 1);
        check (candHookBack == 0 && candDuringText == L"cand" && candClosedHookBack == 1 &&
                   getTextW (children.linkEdit) == L"can",
               "T11: open IME candidate window (empty compstr) passes Backspace through until closed");

        auto pumpClean = [&] () // pump without host TranslateAccelerator to observe WM_CHAR effects
        {
            MSG pm {};
            while (PeekMessageW (&pm, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage (&pm);
                DispatchMessageW (&pm);
            }
        };
        auto subclassKeyLoop = [&] (HWND target, WPARAM vk)
        {
            MSG m {};
            m.hwnd = target;
            m.message = WM_KEYDOWN;
            m.wParam = vk;
            m.lParam = 1;
            m.time = GetTickCount ();
            GetCursorPos (&m.pt);
            TranslateMessage (&m);
            DispatchMessageW (&m);
            pumpClean ();
        };
        SetActiveWindow (hwnd);
        SetWindowTextW (children.linkEdit, L"compose");
        SendMessageW (children.linkEdit, EM_SETSEL, 7, 7);
        SetFocus (children.linkEdit);
        check (runImeCase (children.linkEdit, deliverKey),
               "T11: IME composing Backspace/Enter on URL EDIT are not swallowed/replayed by hook");

        // Real-loop order: hook runs pre-TranslateMessage while composing; the IME consumes the key
        // during TranslateMessage (composition ends before DispatchMessage); SubclassProc must still
        // honor the hook's pass-through decision instead of re-checking IsImeComposing and replaying.
        auto runImeCommitThenDispatch = [&] (HWND target, WPARAM vk) -> bool {
            HIMC himc = ImmCreateContext ();
            HIMC emptyImc = ImmCreateContext ();
            if (! himc || ! emptyImc)
            {
                if (himc) ImmDestroyContext (himc);
                if (emptyImc) ImmDestroyContext (emptyImc);
                return false;
            }
            HIMC oldImc = ImmAssociateContext (target, himc);
            ImmSetOpenStatus (himc, TRUE);
            wchar_t comp[] = L"ni";
            ImmSetCompositionStringW (himc, SCS_SETSTR, comp, 4, nullptr, 0);
            SendMessageW (target, WM_IME_STARTCOMPOSITION, 0, 0);
            SendMessageW (target, WM_IME_COMPOSITION, GCS_COMPSTR, 0);
            SetWindowTextW (target, L"keep");
            SendMessageW (target, EM_SETSEL, 4, 4);
            SetActiveWindow (hwnd);
            SetFocus (target);
            const bool focusedOk = GetFocus () == target;
            const LONG compBeforeHook = ImmGetCompositionStringW (himc, GCS_COMPSTR, nullptr, 0);
            gAccelHits = 0;
            const size_t logBefore = readLog ().size ();
            const LRESULT hookRet = SendMessageW (children.host, kMsgHookKeyTest, vk, 1);
            ImmAssociateContext (target, emptyImc);
            ImmDestroyContext (himc);
            SendMessageW (target, WM_IME_ENDCOMPOSITION, 0, 0);
            MSG km {};
            km.hwnd = target;
            km.message = WM_KEYDOWN;
            km.wParam = vk;
            km.lParam = 1;
            DispatchMessageW (&km);
            pumpClean ();
            const std::wstring afterText = getTextW (target);
            const bool noResolve = readLog ().substr (logBefore).find ("event=resolve-start") == std::string::npos;
            const bool noNewline = target != cookieCtl || SendMessageW (target, EM_GETLINECOUNT, 0, 0) == 1;
            ImmAssociateContext (target, oldImc);
            ImmDestroyContext (emptyImc);
            return focusedOk && compBeforeHook > 0 && hookRet == 0 && afterText == L"keep" && noResolve &&
                   noNewline && gAccelHits == 0;
        };
        check (runImeCommitThenDispatch (children.linkEdit, VK_BACK) &&
                   runImeCommitThenDispatch (children.linkEdit, VK_RETURN),
               "T11: after IME consumes Backspace/Enter during TranslateMessage, URL EDIT does not replay");

        SetWindowTextW (children.linkEdit, L"abcd");
        SendMessageW (children.linkEdit, EM_SETSEL, 4, 4);
        SetActiveWindow (hwnd);
        SetFocus (children.linkEdit);
        gAccelHits = 0;
        const bool refocusedLink = GetFocus () == children.linkEdit;
        deliverKey (children.linkEdit, VK_BACK, 1);
        check (refocusedLink && getTextW (children.linkEdit) == L"abc" && gAccelHits == 0,
               "T11: after IME composition ends, non-composing Backspace protection works again");

        SetWindowTextW (children.linkEdit, L"abcd");
        SendMessageW (children.linkEdit, EM_SETSEL, 4, 4);
        SetFocus (children.linkEdit);
        subclassKeyLoop (children.linkEdit, VK_BACK);
        check (getTextW (children.linkEdit) == L"abc",
               "T11: subclass-loop non-composing Backspace deletes once (no duplicate WM_CHAR)");

        SetWindowTextW (children.linkEdit, L"abc");
        SendMessageW (children.linkEdit, EM_SETSEL, 3, 3);
        SetFocus (children.linkEdit);
        const size_t subEnterLogBefore = readLog ().size ();
        subclassKeyLoop (children.linkEdit, VK_RETURN);
        PumpFor (300);
        const std::string subEnterLog = readLog ().substr (subEnterLogBefore);
        const size_t firstResolve = subEnterLog.find ("event=resolve-start");
        check (firstResolve != std::string::npos &&
                   subEnterLog.find ("event=resolve-start", firstResolve + 1) == std::string::npos &&
                   getTextW (children.linkEdit) == L"abc",
               "T11: subclass-loop non-composing URL Enter triggers resolve once and inserts no newline");

        SendMessageW (children.host, kMsgOpenSettings, 1, 0);
        PumpFor (500);
        if (cookieCtl)
        {
            SetWindowTextW (cookieCtl, L"line1");
            SendMessageW (cookieCtl, EM_SETSEL, 5, 5);
            SetActiveWindow (hwnd);
            SetFocus (cookieCtl);
            check (runImeCase (cookieCtl, deliverKey),
                   "T11: IME composing Backspace/Enter on Cookie EDIT do not insert newline or delete char");
            check (runImeCommitThenDispatch (cookieCtl, VK_BACK) &&
                       runImeCommitThenDispatch (cookieCtl, VK_RETURN),
                   "T11: after IME consumes Backspace/Enter during TranslateMessage, Cookie EDIT does not replay");
            SetWindowTextW (cookieCtl, L"ab");
            SendMessageW (cookieCtl, EM_SETSEL, 2, 2);
            SetActiveWindow (hwnd);
            SetFocus (cookieCtl);
            subclassKeyLoop (cookieCtl, VK_RETURN);
            const bool cookieEnterOnce = SendMessageW (cookieCtl, EM_GETLINECOUNT, 0, 0) == 2 &&
                                         GetWindowTextLengthW (cookieCtl) == 4;
            subclassKeyLoop (cookieCtl, VK_BACK);
            check (cookieEnterOnce && getTextW (cookieCtl) == L"ab",
                   "T11: non-composing Cookie Enter/Backspace through subclass loop act exactly once");
            SetWindowTextW (cookieCtl, origCookieText.c_str ());
        }
        SendMessageW (children.host, kMsgOpenSettings, 0, 0);
        PumpFor (500);

        // --- E. Placeholder painting, palette token, combo constants, non-own owner-draw default ---
        SetActiveWindow (hwnd);
        SetWindowTextW (children.linkEdit, L"");
        SetFocus (children.host);
        const int phPixels = static_cast<int> (SendMessageW (children.host, kMsgLinkPlaceholderTest, 0, 0));
        const std::string phLog = LastLineFor (readLog (), "event=link-placeholder");
        const long long expectedColor = static_cast<long long> (RGB (0x6B, 0x6B, 0x68));
        SetFocus (children.linkEdit);
        const int phFocusedPixels = static_cast<int> (SendMessageW (children.host, kMsgLinkPlaceholderTest, 0, 0));
        SetFocus (children.host);
        SetWindowTextW (children.linkEdit, L"has text");
        const int phTextPixels = static_cast<int> (SendMessageW (children.host, kMsgLinkPlaceholderTest, 0, 0));
        check (phPixels > 0 && phFocusedPixels == 0 && phTextPixels == 0 &&
                   NumberFieldOf (phLog, "color=") == expectedColor,
               "T11: placeholder paints into memory DC only when empty+unfocused using Pal::TextTertiary");
        SetWindowTextW (children.linkEdit, L"");
        InvalidateRect (children.linkEdit, nullptr, TRUE);
        UpdateWindow (children.linkEdit);
        check (GetUpdateRect (children.linkEdit, nullptr, FALSE) == FALSE,
               "T11: link WM_PAINT consumes its update region via BeginPaint/EndPaint");
        {
            SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", nullptr);
            const LRESULT unhookedPixels = SendMessageW (children.host, kMsgLinkPlaceholderTest, 0, 0);
            SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", L"1");
            check (unhookedPixels == 0 && phPixels > 0,
                   "T11: link placeholder hook is ignored when NETMUSIC_EDITOR_TEST is unset");
        }

        const double scaleNow = t11Scale ();
        MEASUREITEMSTRUCT misOwn {};
        misOwn.CtlType = ODT_COMBOBOX;
        misOwn.CtlID = 103;
        const LRESULT ownMeasureR = SendMessageW (children.host, WM_MEASUREITEM, 0, reinterpret_cast<LPARAM> (&misOwn));
        MEASUREITEMSTRUCT misForeign {};
        misForeign.CtlType = ODT_LISTBOX;
        misForeign.CtlID = 9999;
        misForeign.itemHeight = 123;
        const LRESULT expectedForeignMeasure =
            DefWindowProcW (children.host, WM_MEASUREITEM, 0, reinterpret_cast<LPARAM> (&misForeign));
        misForeign.itemHeight = 123;
        const LRESULT foreignMeasureR =
            SendMessageW (children.host, WM_MEASUREITEM, 0, reinterpret_cast<LPARAM> (&misForeign));
        double qR2[4], fR2[4];
        const std::string l2 = t11LayoutLine ();
        t11Rect (l2, "qualityCombo", qR2);
        t11Rect (l2, "fontCombo", fR2);
        check (ownMeasureR == TRUE && misOwn.itemHeight == static_cast<UINT> (std::lround (26.0 * scaleNow)) &&
                   std::fabs ((qR2[3] - qR2[1]) - 34.0) < 0.05 && std::fabs ((fR2[3] - fR2[1]) - 34.0) < 0.05 &&
                   foreignMeasureR == expectedForeignMeasure && misForeign.itemHeight == 123,
               "T11: combo height constants unify layout/measure and foreign WM_MEASUREITEM uses default flow");
        {
            HDC scr = GetDC (children.host);
            HDC mem = scr ? CreateCompatibleDC (scr) : nullptr;
            HBITMAP bmp = (scr && mem) ? CreateCompatibleBitmap (scr, 32, 32) : nullptr;
            if (bmp)
            {
                HGDIOBJ oldB = SelectObject (mem, bmp);
                RECT rc {0, 0, 32, 32};
                FillRect (mem, &rc, static_cast<HBRUSH> (GetStockObject (WHITE_BRUSH)));
                DRAWITEMSTRUCT disOwn {};
                disOwn.CtlType = ODT_COMBOBOX;
                disOwn.CtlID = 103;
                disOwn.hwndItem = fontCtl;
                disOwn.itemID = 0;
                disOwn.hDC = mem;
                disOwn.rcItem = {0, 0, 32, 32};
                const LRESULT ownDrawR = SendMessageW (children.host, WM_DRAWITEM, 0, reinterpret_cast<LPARAM> (&disOwn));

                FillRect (mem, &rc, static_cast<HBRUSH> (GetStockObject (WHITE_BRUSH)));
                DRAWITEMSTRUCT disForeign = disOwn;
                disForeign.hwndItem = children.host;
                disForeign.CtlID = 9999;
                const LRESULT foreignDrawR =
                    SendMessageW (children.host, WM_DRAWITEM, 0, reinterpret_cast<LPARAM> (&disForeign));
                const LRESULT expectedForeignDraw =
                    DefWindowProcW (children.host, WM_DRAWITEM, 0, reinterpret_cast<LPARAM> (&disForeign));
                bool pixelsUntouched = true;
                for (int y = 0; y < 32 && pixelsUntouched; ++y)
                    for (int x = 0; x < 32 && pixelsUntouched; ++x)
                        if (GetPixel (mem, x, y) != RGB (255, 255, 255))
                            pixelsUntouched = false;
                check (ownDrawR == TRUE && foreignDrawR == expectedForeignDraw && pixelsUntouched,
                       "T11: own WM_DRAWITEM handled and non-own WM_DRAWITEM falls through to default flow");
                SelectObject (mem, oldB);
                DeleteObject (bmp);
            }
            else
                check (false, "T11: memory DC created for WM_DRAWITEM test");
            if (mem)
                DeleteDC (mem);
            if (scr)
                ReleaseDC (children.host, scr);
        }

        setCtrlModifier (false);
        SetKeyboardState (origKeyState);
        SendMessageW (children.host, kMsgOpenSettings, 0, 0);
        PumpFor (450);
        SendMessageW (children.host, WM_KEYDOWN, VK_ESCAPE, 0);
        SendMessageW (children.host, kMsgPage, 0, 0);
        SetWindowTextW (children.linkEdit, origLinkText.c_str ());
        if (cookieCtl)
            SetWindowTextW (cookieCtl, origCookieText.c_str ());
        resizeClient (origClientW, origClientH);
        SetActiveWindow (hwnd);
        SetFocus (children.linkEdit);
        PumpFor (150);
    }

    // ---- T12: cover resource-domain isolation, center-crop and native child real pixels ----
    if (children.host)
    {
        auto effectiveShown = [] (HWND ctl)
        {
            if (! OwnWindowShown (ctl))
                return false;
            const HWND par = GetParent (ctl);
            return ! par || ! IsWindowVisible (par) || IsWindowVisible (ctl);
        };
        auto nativeInkCheck = [&] (HWND ctl, bool fullCoverage, const char* what)
        {
            const NativeChildPixelCapture cap = CaptureNativeChildPixels (ctl);
            const bool coverageOk = ! fullCoverage || cap.sentinel * 10 < cap.w * cap.h;
            std::printf ("[editortest] native-child-pixels %s: source=%s shown=%d client=%dx%d painted=%d sentinel=%d mode=%06lX bgPixels=%d nonBgInk=%d contrastInk=%d\n",
                         what, cap.usedPrintWindow ? "PrintWindow" : "WM_PRINTCLIENT", effectiveShown (ctl) ? 1 : 0,
                         cap.w, cap.h, cap.painted, cap.sentinel, static_cast<unsigned long> (cap.modeColor),
                         cap.bg, cap.nonBg, cap.contrast);
            check (ctl && effectiveShown (ctl) && cap.ok && coverageOk && cap.contrast >= 20, what);
        };
        // Strict owner-draw closed-field check through the real parent-window WM_DRAWITEM dispatch
        // (OnDrawItem draws brushElevated #18181B fill and #F3F3EF text; chevron/border never reach >180).
        auto ownerDrawClosedComboCheck = [&] ()
        {
            HWND qc = GetDlgItem (children.host, 102);
            RECT crc {};
            if (qc)
                GetClientRect (qc, &crc);
            const int w = crc.right - crc.left, h = crc.bottom - crc.top;
            HDC winDc = qc ? GetDC (qc) : nullptr;
            HDC mem = winDc ? CreateCompatibleDC (winDc) : nullptr;
            HBITMAP bmp = (winDc && w > 0 && h > 0) ? CreateCompatibleBitmap (winDc, w, h) : nullptr;
            if (winDc)
                ReleaseDC (qc, winDc);
            bool ok = false;
            long long sentinel = -1, bright = -1;
            unsigned mode = 0;
            if (mem && bmp && w > 0 && h > 0)
            {
                HGDIOBJ oldBmp = SelectObject (mem, bmp);
                HBRUSH fill = CreateSolidBrush (RGB (255, 0, 255));
                RECT full {0, 0, w, h};
                FillRect (mem, &full, fill);
                DeleteObject (fill);
                DRAWITEMSTRUCT dis {};
                dis.CtlType = ODT_COMBOBOX;
                dis.CtlID = 102;
                dis.hwndItem = qc;
                dis.itemID = static_cast<UINT> (-1);
                dis.itemAction = ODA_DRAWENTIRE;
                dis.itemState = 0;
                dis.hDC = mem;
                dis.rcItem = full;
                const LRESULT r = SendMessageW (children.host, WM_DRAWITEM, 102, reinterpret_cast<LPARAM> (&dis));
                std::vector<uint32_t> drawn;
                sentinel = 0;
                bright = 0;
                const int arrowMargin = std::max (12, static_cast<int> (std::lround (30.0 * h / 34.0)));
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                    {
                        const COLORREF c = GetPixel (mem, x, y);
                        if (c == RGB (255, 0, 255))
                        { ++sentinel; continue; }
                        drawn.push_back (static_cast<uint32_t> (c));
                        if (x < w - arrowMargin && GetRValue (c) > 180 && GetGValue (c) > 180 && GetBValue (c) > 180)
                            ++bright;
                    }
                if (! drawn.empty ())
                {
                    std::sort (drawn.begin (), drawn.end ());
                    size_t bestLen = 1, bestStart = 0, curStart = 0;
                    for (size_t i = 1; i <= drawn.size (); ++i)
                    {
                        if (i < drawn.size () && drawn[i] == drawn[curStart])
                            continue;
                        if (i - curStart > bestLen)
                        { bestStart = curStart; bestLen = i - curStart; }
                        curStart = i;
                    }
                    mode = drawn[bestStart];
                    const COLORREF mc = static_cast<COLORREF> (mode);
                    const bool darkFill = std::abs (static_cast<int> (GetRValue (mc)) - 0x18) <= 8 &&
                                          std::abs (static_cast<int> (GetGValue (mc)) - 0x18) <= 8 &&
                                          std::abs (static_cast<int> (GetBValue (mc)) - 0x1B) <= 8;
                    ok = r == TRUE && sentinel * 20 < w * h && darkFill && bright >= 20;
                }
                SelectObject (mem, oldBmp);
                DeleteObject (bmp);
                DeleteDC (mem);
            }
            else
            {
                if (bmp) DeleteObject (bmp);
                if (mem) DeleteDC (mem);
            }
            std::printf ("[editortest] T12 owner-draw closed field: w=%d h=%d sentinel=%lld brightText=%lld mode=%06X ok=%d\n",
                         w, h, sentinel, bright, mode, ok ? 1 : 0);
            check (ok, "T12: WM_DRAWITEM closed ComboBox fills dark bg and draws bright text ink");
        };
        // Closed quality ComboBox is shown natively inside the open settings drawer.
        SendMessageW (children.host, kMsgPage, 0, 0);
        SendMessageW (children.host, kMsgOpenSettings, 1, 0);
        PumpFor (500);
        children = CollectChildren (hwnd);
        HWND qualityCombo = GetDlgItem (children.host, 102);
        if (qualityCombo && SendMessageW (qualityCombo, CB_GETCURSEL, 0, 0) < 0)
            SendMessageW (qualityCombo, CB_SETCURSEL, 1, 0);
        PumpFor (40);
        check (qualityCombo && OwnWindowShown (qualityCombo) &&
                   SendMessageW (qualityCombo, CB_GETDROPPEDSTATE, 0, 0) == FALSE,
               "T12: closed quality ComboBox is shown natively while drawer is open");
        nativeInkCheck (qualityCombo, false,
                        "T12: closed ComboBox native pixels contain non-background text/border ink");
        ownerDrawClosedComboCheck ();
        // Share-link EDIT is shown natively when the drawer is closed on the parse page.
        SendMessageW (children.host, kMsgOpenSettings, 0, 0);
        PumpFor (500);
        HWND linkCtl = GetDlgItem (children.host, 101);
        check (qualityCombo && ! OwnWindowShown (qualityCombo) && linkCtl && OwnWindowShown (linkCtl),
               "T12: drawer close hides native quality ComboBox and shows link EDIT (WS_VISIBLE)");
        wchar_t savedLinkBuf[512] {};
        if (linkCtl)
            GetWindowTextW (linkCtl, savedLinkBuf, 512);
        if (linkCtl)
            SetWindowTextW (linkCtl, L"https://music.163.com/song?id=1333340512");
        SetFocus (children.host);
        PumpFor (60);
        nativeInkCheck (linkCtl, true,
                        "T12: shown share-link EDIT native pixels contain non-background text ink");
        if (linkCtl)
            SetWindowTextW (linkCtl, savedLinkBuf);

        // Cover domain isolation and center-crop checks: real cover download+decode worker -> main target
        // and offscreen PNG snapshot, comparing actual pixels in both outputs.
        struct CoverPoint { float u, v; int r, g, b; };
        const CoverPoint expectedWide[6] = {
            {0.04f, 0.30f, 0, 220, 0}, {0.12f, 0.30f, 0, 220, 0}, {0.50f, 0.30f, 240, 220, 0},
            {0.88f, 0.30f, 0, 120, 255}, {0.96f, 0.30f, 0, 120, 255}, {0.90f, 0.85f, 0, 120, 255}};
        const CoverPoint expectedTall[6] = {
            {0.88f, 0.04f, 0, 220, 0}, {0.88f, 0.12f, 0, 220, 0}, {0.88f, 0.50f, 240, 220, 0},
            {0.88f, 0.88f, 0, 120, 255}, {0.88f, 0.92f, 0, 120, 255}, {0.88f, 0.96f, 0, 120, 255}};
        auto layoutCover = [&] (double& l, double& t, double& r, double& b, double& wDip, double& hDip)
        {
            const size_t p0 = readLog ().size ();
            SendMessageW (children.host, kMsgLayoutRects, 0, 0);
            const std::string all = readLog ();
            const std::string sub = all.size () > p0 ? all.substr (p0) : std::string ();
            const std::string line = LastLineFor (sub, "event=layout-rects");
            const std::string cr = FieldOf (line, "cover=");
            std::sscanf (cr.c_str (), "%lf,%lf,%lf,%lf", &l, &t, &r, &b);
            wDip = std::strtod (FieldOf (line, "w=").c_str (), nullptr);
            hDip = std::strtod (FieldOf (line, "h=").c_str (), nullptr);
        };
        auto mainCoverPixelsOk = [&] (const std::string& line, const CoverPoint* pts, int profile)
        {
            bool colorsOk = true;
            for (int i = 0; i < 6; ++i)
            {
                const std::string key = "s" + std::to_string (i) + "=";
                const unsigned rgb = static_cast<unsigned> (std::strtoul (FieldOf (line, key).c_str (), nullptr, 16));
                if (! RgbNear (rgb, pts[i].r, pts[i].g, pts[i].b))
                    colorsOk = false;
            }
            const long long bgPix = NumberFieldOf (line, "bgPix=");
            return FieldOf (line, "ok=") == "1" && NumberFieldOf (line, "profile=") == profile &&
                   colorsOk && bgPix == 0;
        };
        auto snapshotCoverOk = [&] (bool& wroteOk, std::string& detail, const CoverPoint* pts)
        {
            const size_t s0 = readLog ().size ();
            SendMessageW (children.host, kMsgSnapshot, 0, 0);
            const std::string all = readLog ();
            const std::string sub = all.size () > s0 ? all.substr (s0) : std::string ();
            wroteOk = FieldOf (LastLineFor (sub, "event=snapshot"), "ok=") == "1";
            std::vector<uint32_t> px;
            int pw = 0, ph = 0;
            const bool decoded = DecodePngBgra (snapshotPath, px, pw, ph);
            double l = 0, t = 0, r = 0, b = 0, wDip = 0, hDip = 0;
            layoutCover (l, t, r, b, wDip, hDip);
            bool match = decoded && wDip > 0.0 && hDip > 0.0 && r > l && b > t;
            unsigned got[6] {};
            if (match)
            {
                for (int i = 0; i < 6; ++i)
                {
                    const double dx = l + (r - l) * pts[i].u;
                    const double dy = t + (b - t) * pts[i].v;
                    const int x = static_cast<int> (std::lround (dx * pw / wDip));
                    const int y = static_cast<int> (std::lround (dy * ph / hDip));
                    if (x < 0 || y < 0 || x >= pw || y >= ph)
                    { match = false; break; }
                    const uint32_t c = px[static_cast<size_t> (y) * pw + x];
                    const unsigned rgb = (((c >> 16) & 0xFF) << 16) | (((c >> 8) & 0xFF) << 8) | (c & 0xFF);
                    got[i] = rgb;
                    if (! RgbNear (rgb, pts[i].r, pts[i].g, pts[i].b))
                        match = false;
                }
            }
            char buf[256];
            std::snprintf (buf, sizeof (buf), "wrote=%d decoded=%d size=%dx%d samples=%06X,%06X,%06X,%06X,%06X,%06X",
                           wroteOk ? 1 : 0, decoded ? 1 : 0, pw, ph, got[0], got[1], got[2], got[3], got[4], got[5]);
            detail = buf;
            return wroteOk && match;
        };

        TestHttp::Server coverSrv;
        TestHttp::Response bmpResp;
        bmpResp.status = 200;
        bmpResp.contentType = "image/bmp";
        bmpResp.body = MakeBandedWideBmp ();
        coverSrv.Route ("/t12/cover-a.bmp", bmpResp);
        coverSrv.Route ("/t12/cover-b.bmp", bmpResp);
        TestHttp::Response tallResp;
        tallResp.status = 200;
        tallResp.contentType = "image/bmp";
        tallResp.body = MakeBandedPortraitBmp ();
        coverSrv.Route ("/t12/cover-tall.bmp", tallResp);
        const bool coverSrvOk = coverSrv.Start ();
        check (coverSrvOk, "T12: local cover image HTTP server started");

        SendMessageW (children.host, kMsgPage, 0, 0);
        SendMessageW (children.host, kMsgOpenSettings, 0, 0);
        {
            const std::filesystem::path t12TrackDir = sandbox.cacheDir / L"_editortest_t12_track";
            const std::filesystem::path t12TrackWav = t12TrackDir / L"t12-track.wav";
            TestWav::Write (t12TrackWav, 120.0, 0, false, 8.0);
            applyLocalTrackOnMain (t12TrackWav);
        }
        PumpFor (80);

        // Sequence A: main window renders cover first, then offscreen snapshot must still write ok=1
        // and contain center-cropped cover pixels (no cross-resource-domain failure).
        size_t coverLogFrom = readLog ().size ();
        const std::wstring urlA = coverSrv.BaseUrl () + L"/t12/cover-a.bmp";
        SendMessageW (children.host, kMsgCoverTest, 0, reinterpret_cast<LPARAM> (urlA.c_str ()));
        const bool loadedA = PumpUntil (
            [&] () {
                const std::string full = readLog ();
                const std::string tail = full.size () > coverLogFrom ? full.substr (coverLogFrom) : std::string ();
                const std::string l = LastLineFor (tail, "event=cover ok=1");
                return FieldOf (l, "w=") == "200" && FieldOf (l, "h=") == "100";
            }, 6000);
        check (loadedA, "T12: wide 2:1 cover A decoded via cover worker");
        const LRESULT mainFirst = SendMessageW (children.host, kMsgMainFrameTest, 0, 0);
        check (mainFirst == 1, "T12: main window renders cover into main render target");
        bool snapWroteA = false;
        std::string snapDetailA;
        const bool snapOkA = snapshotCoverOk (snapWroteA, snapDetailA, expectedWide);
        std::printf ("[editortest] T12 snapshot-after-main: %s\n", snapDetailA.c_str ());
        check (snapWroteA, "T12: snapshot after main-window cover load writes ok=1 (no cross-domain failure)");
        check (snapOkA, "T12: offscreen snapshot renders center-cropped cover pixels");

        // Sequence B: new cover generation (cache reset, new token) -> snapshot FIRST (cover data
        // present), then main window displays cover; main target pixels must show cover, not empty box.
        coverLogFrom = readLog ().size ();
        const std::wstring urlB = coverSrv.BaseUrl () + L"/t12/cover-b.bmp";
        SendMessageW (children.host, kMsgCoverTest, 0, reinterpret_cast<LPARAM> (urlB.c_str ()));
        const bool loadedB = PumpUntil (
            [&] () {
                const std::string full = readLog ();
                const std::string tail = full.size () > coverLogFrom ? full.substr (coverLogFrom) : std::string ();
                const std::string l = LastLineFor (tail, "event=cover ok=1");
                return FieldOf (l, "w=") == "200" && FieldOf (l, "h=") == "100";
            }, 6000);
        check (loadedB, "T12: wide 2:1 cover B decoded via cover worker");
        bool snapWroteB = false;
        std::string snapDetailB;
        const bool snapOkB = snapshotCoverOk (snapWroteB, snapDetailB, expectedWide);
        std::printf ("[editortest] T12 snapshot-before-main: %s\n", snapDetailB.c_str ());
        check (snapWroteB && snapOkB, "T12: snapshot first with cover data renders cover and writes ok=1");

        const size_t mainLogFrom = readLog ().size ();
        const LRESULT sampleRet = SendMessageW (children.host, kMsgMainCoverSampleTest, 0, 0);
        const std::string mainFull = readLog ();
        const std::string mainTail = mainFull.size () > mainLogFrom ? mainFull.substr (mainLogFrom) : std::string ();
        const std::string mpLine = LastLineFor (mainTail, "event=main-cover-pixels");
        std::printf ("[editortest] T12 main-target pixels: %s\n", mpLine.c_str ());
        check (sampleRet == 1 && mainCoverPixelsOk (mpLine, expectedWide, 0),
               "T12: main window cover pixels match center-cropped cover (not placeholder box or stretch)");
        check (mainTail.find ("event=render-failed") == std::string::npos,
               "T12: main window cover draw has no EndDraw failure");

        // Non-recreate EndDraw failure must be logged and safely recover (release target + cover cache),
        // and a subsequent main frame rebuilds both and still renders the cover.
        const size_t failLogFrom = readLog ().size ();
        const LRESULT failRec = SendMessageW (children.host, kMsgRenderFailTest, 2, 0);
        const std::string failAll = readLog ();
        const std::string failTail = failAll.size () > failLogFrom ? failAll.substr (failLogFrom) : std::string ();
        check (failRec == 1 && failTail.find ("event=render-failed hr=0x80004005") != std::string::npos &&
                   failTail.find ("event=render-fail-test kind=2 targetReleased=1 cacheReleased=1") != std::string::npos,
               "T12: non-recreate EndDraw failure is logged and releases render target and cover cache");
        check (SendMessageW (children.host, kMsgMainFrameTest, 0, 0) == 1,
               "T12: main window render target rebuilds cleanly after non-recreate failure");
        const size_t afterFailFrom = readLog ().size ();
        SendMessageW (children.host, kMsgMainCoverSampleTest, 0, 0);
        const std::string afAll = readLog ();
        const std::string afLine = LastLineFor (afAll.size () > afterFailFrom ? afAll.substr (afterFailFrom) : std::string (),
                                               "event=main-cover-pixels");
        check (mainCoverPixelsOk (afLine, expectedWide, 0),
               "T12: cover displays normally on rebuilt target after non-recreate EndDraw failure");

        const LRESULT failRecreate = SendMessageW (children.host, kMsgRenderFailTest, 1, 0);
        check (failRecreate == 1 && SendMessageW (children.host, kMsgMainFrameTest, 0, 0) == 1,
               "T12: D2DERR_RECREATE_TARGET recovery path also rebuilds and redraws");

        // Portrait 100x200 (1:2 tall) cover exercises y0 vertical center crop (not horizontal-only math).
        coverLogFrom = readLog ().size ();
        const std::wstring urlTall = coverSrv.BaseUrl () + L"/t12/cover-tall.bmp";
        SendMessageW (children.host, kMsgCoverTest, 0, reinterpret_cast<LPARAM> (urlTall.c_str ()));
        const bool loadedTall = PumpUntil (
            [&] () {
                const std::string full = readLog ();
                const std::string tail = full.size () > coverLogFrom ? full.substr (coverLogFrom) : std::string ();
                const std::string l = LastLineFor (tail, "event=cover ok=1");
                return FieldOf (l, "w=") == "100" && FieldOf (l, "h=") == "200";
            }, 6000);
        check (loadedTall, "T12: tall 1:2 cover decoded via cover worker");
        const size_t tallLogFrom = readLog ().size ();
        const LRESULT tallRet = SendMessageW (children.host, kMsgMainCoverSampleTest, 1, 0);
        const std::string tallFull = readLog ();
        const std::string tallLine = LastLineFor (tallFull.size () > tallLogFrom ? tallFull.substr (tallLogFrom) : std::string (),
                                                  "event=main-cover-pixels");
        std::printf ("[editortest] T12 tall main-target pixels: %s\n", tallLine.c_str ());
        check (tallRet == 1 && mainCoverPixelsOk (tallLine, expectedTall, 1),
               "T12: main target portrait cover pixels match vertical center crop (y0, not vertical stretch)");
        bool tallSnapWrote = false;
        std::string tallSnapDetail;
        const bool tallSnapOk = snapshotCoverOk (tallSnapWrote, tallSnapDetail, expectedTall);
        std::printf ("[editortest] T12 tall snapshot: %s\n", tallSnapDetail.c_str ());
        check (tallSnapWrote && tallSnapOk,
               "T12: offscreen snapshot portrait cover pixels match vertical center crop");

        // Join cover worker before stopping the local HTTP server; restore neutral parse-page state.
        SendMessageW (children.host, kMsgCoverTest, 0, reinterpret_cast<LPARAM> (L""));
        clearMainTrack ();
        std::filesystem::remove_all (sandbox.cacheDir / L"_editortest_t12_track", ec);
        coverSrv.Stop ();
        if (linkCtl)
            SetWindowTextW (linkCtl, savedLinkBuf);
        PumpFor (60);
    }

    // OLE drag data object: CF_HDROP must expose the cached audio absolute path.
    const std::filesystem::path cacheRoot = sandbox.cacheDir;
    const std::filesystem::path dragDir = cacheRoot / L"_editortest";
    const std::filesystem::path dragFile = dragDir / L"editortest - drag.mp3";
    std::filesystem::remove_all (dragDir, ec);
    WriteTextFile (dragFile, "netmusic editortest dummy audio");
    const std::wstring absPath = std::filesystem::absolute (dragFile).lexically_normal ().wstring ();
    {
        IDataObject* data = Netmusic::Drag::CreateDataObject ({absPath});
        check (data != nullptr, "Drag::CreateDataObject");
        if (data)
        {
            FORMATETC fe {};
            fe.cfFormat = static_cast<CLIPFORMAT> (CF_HDROP);
            fe.dwAspect = DVASPECT_CONTENT;
            fe.lindex = -1;
            fe.tymed = TYMED_HGLOBAL;
            check (data->QueryGetData (&fe) == S_OK, "IDataObject::QueryGetData(CF_HDROP)");

            STGMEDIUM stg {};
            const HRESULT hr = data->GetData (&fe, &stg);
            check (SUCCEEDED (hr) && stg.tymed == TYMED_HGLOBAL && stg.hGlobal != nullptr,
                   "IDataObject::GetData(CF_HDROP)");
            std::wstring got;
            bool wide = false;
            if (SUCCEEDED (hr) && stg.hGlobal)
            {
                auto* df = static_cast<DROPFILES*> (GlobalLock (stg.hGlobal));
                if (df)
                {
                    wide = df->fWide != FALSE;
                    if (wide)
                    {
                        auto* files =
                            reinterpret_cast<const wchar_t*> (reinterpret_cast<const char*> (df) + df->pFiles);
                        got = files;
                    }
                    GlobalUnlock (stg.hGlobal);
                }
                ReleaseStgMedium (&stg);
            }
            check (wide, "CF_HDROP block is wide (fWide=TRUE)");
            check (got == absPath, "CF_HDROP exposes cached audio absolute path");
            std::printf ("[editortest] drag path: %s\n", WideToUtf8 (got).c_str ());

            IEnumFORMATETC* en = nullptr;
            if (SUCCEEDED (data->EnumFormatEtc (DATADIR_GET, &en)) && en)
            {
                FORMATETC out {};
                ULONG fetched = 0;
                const bool listed = en->Next (1, &out, &fetched) == S_OK && fetched == 1 && out.cfFormat == CF_HDROP;
                check (listed, "IDataObject::EnumFormatEtc lists CF_HDROP");
                en->Release ();
            }
            else
            {
                check (false, "IDataObject::EnumFormatEtc(DATADIR_GET)");
            }
            data->Release ();
        }
    }
    std::filesystem::remove_all (dragDir, ec);

    // ---- T02: lifecycle hardening (exception containment, cascade destroy, leak-free posts) ----
    if (children.host)
    {
        const std::string zhResolve = WideToUtf8 (L"后台任务异常");
        const std::string zhBeat = WideToUtf8 (L"节拍分析发生异常");
        const std::string zhQr = WideToUtf8 (L"获取二维码时发生异常");
        auto logSince = [&] (size_t from) {
            const std::string l = readLog ();
            return l.size () > from ? l.substr (from) : std::string ();
        };
        auto waitLog = [&] (size_t from, const std::string& needle, int ms) {
            return PumpUntil ([&] () { return logSince (from).find (needle) != std::string::npos; }, ms);
        };

        // 1) Resolve worker throws std::exception / unknown: caught at the thread entry.
        size_t t0 = readLog ().size ();
        SendMessageW (children.host, kMsgFaultTest, 11, 0);
        SetWindowTextW (children.linkEdit, L"https://music.163.com/song?id=1333340512");
        SendMessageW (children.host, kMsgLinkEnter, 0, 0);
        check (waitLog (t0, "event=worker-exception site=resolve kind=std", 5000),
               "resolve worker std exception is caught (host survives)");
        check (waitLog (t0, zhResolve, 5000), "resolve worker std exception shows a Chinese failure banner");
        check (waitLog (t0, "event=fetchResult ok=0", 5000),
               "resolve worker std exception resolves into a failure result");

        t0 = readLog ().size ();
        SendMessageW (children.host, kMsgFaultTest, 12, 0);
        SendMessageW (children.host, kMsgLinkEnter, 0, 0);
        check (waitLog (t0, "event=worker-exception site=resolve kind=unknown", 5000),
               "resolve worker unknown exception is caught (host survives)");
        check (waitLog (t0, zhResolve, 5000), "resolve worker unknown exception shows a Chinese failure banner");
        check (waitLog (t0, "event=fetchResult ok=0", 5000),
               "resolve worker unknown exception resolves into a failure result");
        SetWindowTextW (children.linkEdit, L"");
        SendMessageW (children.host, WM_KEYDOWN, VK_ESCAPE, 0);
        PumpFor (60);

        // 2) Beat worker throws std::exception / unknown.
        const std::filesystem::path faultDir = sandbox.cacheDir / L"_editortest_fault";
        const std::filesystem::path faultWav = faultDir / L"fault-120.wav";
        std::filesystem::remove_all (faultDir, ec);
        check (TestWav::Write (faultWav, 120.0, 0, false, 4.0), "synthetic WAV generated for exception tests");
        const std::wstring faultPath = faultWav.wstring ();
        t0 = readLog ().size ();
        SendMessageW (children.host, kMsgFaultTest, 21, 0);
        startBeatFromLocalWav (faultWav);
        check (waitLog (t0, "event=worker-exception site=beat kind=std", 5000),
               "beat worker std exception is caught (host survives)");
        check (waitLog (t0, "event=analysis ok=0 error=" + zhBeat, 5000),
               "beat worker std exception shows a Chinese analysis error");
        t0 = readLog ().size ();
        SendMessageW (children.host, kMsgFaultTest, 22, 0);
        startBeatFromLocalWav (faultWav);
        check (waitLog (t0, "event=worker-exception site=beat kind=unknown", 5000),
               "beat worker unknown exception is caught (host survives)");
        check (waitLog (t0, "event=analysis ok=0 error=" + zhBeat, 5000),
               "beat worker unknown exception shows a Chinese analysis error");
        clearMainTrack ();
        PumpFor (80);

        // 3) QR worker throws std::exception / unknown.
        t0 = readLog ().size ();
        SendMessageW (children.host, kMsgOpenSettings, 1, 0);
        PumpFor (400);
        SendMessageW (children.host, kMsgFaultTest, 41, 0);
        clickQrBtnOn (children.host);
        check (waitLog (t0, "event=worker-exception site=qr kind=std", 5000),
               "QR worker std exception is caught (host survives)");
        check (waitLog (t0, "event=qr-key ok=0 error=" + zhQr, 5000),
               "QR worker std exception shows a Chinese QR error");
        t0 = readLog ().size ();
        SendMessageW (children.host, kMsgFaultTest, 42, 0);
        clickQrBtnOn (children.host);
        check (waitLog (t0, "event=worker-exception site=qr kind=unknown", 5000),
               "QR worker unknown exception is caught (host survives)");
        check (waitLog (t0, "event=qr-key ok=0 error=" + zhQr, 5000),
               "QR worker unknown exception shows a Chinese QR error");
        SendMessageW (children.host, kMsgOpenSettings, 0, 0);
        PumpFor (450);

        // 3b) Cover worker throws std::exception / unknown.
        t0 = readLog ().size ();
        SendMessageW (children.host, kMsgFaultTest, 31, 0);
        SendMessageW (children.host, kMsgCoverTest, 0, 0);
        check (waitLog (t0, "event=worker-exception site=cover kind=std", 5000),
               "cover worker std exception is caught (host survives)");
        check (waitLog (t0, "event=cover ok=0", 5000), "cover worker std exception resolves to a failed cover");
        t0 = readLog ().size ();
        SendMessageW (children.host, kMsgFaultTest, 32, 0);
        SendMessageW (children.host, kMsgCoverTest, 0, 0);
        check (waitLog (t0, "event=worker-exception site=cover kind=unknown", 5000),
               "cover worker unknown exception is caught (host survives)");
        check (waitLog (t0, "event=cover ok=0", 5000), "cover worker unknown exception resolves to a failed cover");

        // 4) UI main dispatch entry catches std::exception and unknown exceptions.
        t0 = readLog ().size ();
        SendMessageW (children.host, kMsgFaultTest, 51, 0);
        check (waitLog (t0, "event=ui-exception kind=std", 2000), "UI dispatch std exception is caught");
        t0 = readLog ().size ();
        SendMessageW (children.host, kMsgFaultTest, 52, 0);
        check (waitLog (t0, "event=ui-exception kind=unknown", 2000), "UI dispatch unknown exception is caught");
        t0 = readLog ().size ();
        SendMessageW (children.host, kMsgSnapshot, 0, 0);
        check (waitLog (t0, "event=snapshot ok=1", 2000), "UI still renders after dispatch exceptions");
        check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
               "no posted message payload stays live after exception paths");

        auto openAuxView = [&] (HWND host, IComponent*& comp, IEditController*& ctrl, IPlugView*& view) -> bool {
            comp = nullptr;
            ctrl = nullptr;
            view = nullptr;
            if (! host)
                return false;
            if (factory->createInstance (audioUid, IComponent::iid, reinterpret_cast<void**> (&comp)) != kResultOk ||
                ! comp)
                return false;
            comp->initialize (nullptr);
            comp->queryInterface (IEditController::iid, reinterpret_cast<void**> (&ctrl));
            if (! ctrl)
            {
                comp->terminate ();
                comp->release ();
                comp = nullptr;
                return false;
            }
            view = ctrl->createView ("editor");
            if (! view)
            {
                ctrl->release ();
                ctrl = nullptr;
                comp->terminate ();
                comp->release ();
                comp = nullptr;
                return false;
            }
            if (view->attached (host, kPlatformTypeHWND) != kResultOk)
            {
                view->release ();
                view = nullptr;
                ctrl->release ();
                ctrl = nullptr;
                comp->terminate ();
                comp->release ();
                comp = nullptr;
                return false;
            }
            return true;
        };
        auto closeAuxView = [&] (IComponent*& comp, IEditController*& ctrl, IPlugView*& view) {
            if (view)
            {
                view->removed ();
                view->release ();
                view = nullptr;
            }
            if (ctrl)
            {
                ctrl->release ();
                ctrl = nullptr;
            }
            if (comp)
            {
                comp->terminate ();
                comp->release ();
                comp = nullptr;
            }
        };

        // 5) Cascade destroy of the host window while QR polling is in progress, then removed().
        {
            TestHttp::Server qrServer;
            TestHttp::Response keyResp;
            keyResp.status = 200;
            keyResp.body = "{\"code\":200,\"unikey\":\"4aa71c2e-506e-45d6-8251-a93bbaf70277\"}";
            qrServer.Route ("/api/login/qrcode/unikey", keyResp);
            TestHttp::Response pollResp;
            pollResp.status = 200;
            pollResp.body = "{\"code\":801,\"message\":\"waiting\"}";
            pollResp.delayMs = 20;
            qrServer.Route ("/api/login/qrcode/client/login", pollResp);
            const bool serverOk = qrServer.Start ();
            check (serverOk, "local QR HTTP server started for polling test");

            wchar_t prevApi[2048] {};
            const DWORD prevApiLen = GetEnvironmentVariableW (L"NETMUSIC_API_BASE", prevApi, 2048);
            const bool hadPrevApi = prevApiLen > 0 && prevApiLen < 2048;
            const std::wstring prevApiValue = hadPrevApi ? std::wstring (prevApi, prevApiLen) : std::wstring ();
            if (serverOk)
                SetEnvironmentVariableW (L"NETMUSIC_API_BASE", qrServer.BaseUrl ().c_str ());

            // 5a) QR polling-phase exception (key fetch succeeds, throw before polling).
            const std::string zhQrPoll = WideToUtf8 (L"扫码登录时发生异常");
            t0 = readLog ().size ();
            SendMessageW (children.host, kMsgOpenSettings, 1, 0);
            PumpFor (400);
            SendMessageW (children.host, kMsgFaultTest, 61, 0);
            clickQrBtnOn (children.host);
            check (waitLog (t0, "event=worker-exception site=qr kind=std", 5000),
                   "QR polling std exception is caught (host survives)");
            check (waitLog (t0, zhQrPoll, 5000), "QR polling std exception shows a Chinese polling error");
            t0 = readLog ().size ();
            SendMessageW (children.host, kMsgFaultTest, 62, 0);
            clickQrBtnOn (children.host);
            check (waitLog (t0, "event=worker-exception site=qr kind=unknown", 5000),
                   "QR polling unknown exception is caught (host survives)");
            check (waitLog (t0, zhQrPoll, 5000), "QR polling unknown exception shows a Chinese polling error");
            SendMessageW (children.host, kMsgOpenSettings, 0, 0);
            PumpFor (450);

            HWND pollHost = CreateWindowExW (0, L"NetmusicEditorTestHost", L"Netmusic poll host", WS_OVERLAPPEDWINDOW,
                                             CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr, nullptr,
                                             GetModuleHandleW (nullptr), nullptr);
            IComponent* pollComp = nullptr;
            IEditController* pollCtrl = nullptr;
            IPlugView* pollView = nullptr;
            const bool pollAttached = openAuxView (pollHost, pollComp, pollCtrl, pollView);
            check (pollAttached, "polling host: editor view attached");
            if (pollAttached)
            {
                HWND pollNative = nullptr;
                for (int i = 0; i < 60 && ! pollNative; ++i)
                {
                    PumpFor (40);
                    pollNative = CollectChildren (pollHost).host;
                }
                check (pollNative != nullptr, "polling host: native UI window created");
                if (pollNative)
                {
                    const size_t p0 = readLog ().size ();
                    SendMessageW (pollNative, kMsgOpenSettings, 1, 0);
                    PumpFor (400);
                    clickQrBtnOn (pollNative);
                    check (waitLog (p0, "event=qr-key ok=1", 5000),
                           "polling host: QR key fetched from local test server");
                    bool loginPoll = false;
                    const bool polled = PumpUntil (
                        [&] () {
                            const auto reqs = qrServer.Requests ();
                            for (const auto& req : reqs)
                                if (req.target.find ("/api/login/qrcode/client/login") == 0)
                                    loginPoll = true;
                            return loginPoll;
                        },
                        6000);
                    check (polled && loginPoll, "polling host: QR status polling is in progress");
                    DestroyWindow (pollHost); // cascades to the plugin child window, no removed() first
                    pollHost = nullptr;
                    PumpFor (60);
                    check (pollView->removed () == kResultOk,
                           "cascade destroy: removed() after host DestroyWindow returns ok");
                    check (pollView->removed () == kResultOk,
                           "cascade destroy: repeated removed() is idempotent");
                    check (logSince (p0).find ("event=shutdown") != std::string::npos,
                           "cascade destroy: WM_NCDESTROY ran the unified shutdown");
                    check (logSince (p0).find ("event=detached") != std::string::npos,
                           "cascade destroy: removed() logs detached after cascade teardown");
                }
            }
            if (pollHost)
                DestroyWindow (pollHost);
            closeAuxView (pollComp, pollCtrl, pollView);
            if (hadPrevApi)
                SetEnvironmentVariableW (L"NETMUSIC_API_BASE", prevApiValue.c_str ());
            else
                SetEnvironmentVariableW (L"NETMUSIC_API_BASE", nullptr);
            qrServer.Stop ();
            check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
                   "no posted payload leaks after cascade destroy during QR polling");
        }

        // 6) Stress: close the host while a background worker is posting messages; every failed
        // post / dropped queue payload must be released.
        HWND deadHandle = nullptr;
        for (int iteration = 0; iteration < 3; ++iteration)
        {
            HWND stressHost = CreateWindowExW (0, L"NetmusicEditorTestHost", L"Netmusic stress host",
                                               WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr,
                                               nullptr, GetModuleHandleW (nullptr), nullptr);
            IComponent* stressComp = nullptr;
            IEditController* stressCtrl = nullptr;
            IPlugView* stressView = nullptr;
            if (! openAuxView (stressHost, stressComp, stressCtrl, stressView))
            {
                check (false, "stress host: editor view attached");
                if (stressHost)
                    DestroyWindow (stressHost);
                closeAuxView (stressComp, stressCtrl, stressView);
                continue;
            }
            HWND stressNative = nullptr;
            for (int i = 0; i < 60 && ! stressNative; ++i)
            {
                PumpFor (30);
                stressNative = CollectChildren (stressHost).host;
            }
            if (stressNative)
            {
                deadHandle = stressNative;
                {
                    TestProjectTrackSpec sSpec;
                    sSpec.hasTrack = true;
                    sSpec.songId = 930000 + iteration;
                    sSpec.cacheRelPath = std::filesystem::relative (faultWav, sandbox.cacheDir, ec).generic_wstring ();
                    sSpec.fileSize = std::filesystem::file_size (faultWav, ec);
                    TestMemStream stressMs (BuildProjectStateBytes (sSpec));
                    stressComp->setState (&stressMs);
                    PumpFor (80);
                    SendMessageW (stressNative, kMsgPage, 0, 0);
                    SendMessageW (stressNative, kMsgPage, 1, 0);
                    PumpFor (30);
                }
                DestroyWindow (stressHost);
                stressHost = nullptr;
                check (stressView->removed () == kResultOk,
                       "stress host: removed() after closing during background post");
                closeAuxView (stressComp, stressCtrl, stressView);
            }
            else
            {
                check (false, "stress host: native UI window created");
                if (stressHost)
                    DestroyWindow (stressHost);
                closeAuxView (stressComp, stressCtrl, stressView);
            }
        }
        check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
               "no posted message payload leaks when closing during concurrent posts");

        // 6b) Deterministic post-failure release paths (null target + already destroyed HWND).
        auto countOf = [] (const std::string& text, const std::string& needle) {
            size_t n = 0;
            for (size_t pos = 0; (pos = text.find (needle, pos)) != std::string::npos; pos += needle.size ())
                ++n;
            return n;
        };
        t0 = readLog ().size ();
        SendMessageW (children.host, kMsgPostFailTest, 0, 0);
        check (waitLog (t0, "event=post-fail kind=worker", 1000), "null-target worker post failure frees payload");
        check (waitLog (t0, "event=post-fail kind=qr", 1000), "null-target QR post failure frees payload");
        check (countOf (logSince (t0), "event=post-fail") == 2, "null-target failures log both drops");
        check (deadHandle != nullptr, "stress test captured a destroyed native window handle");
        if (deadHandle)
        {
            t0 = readLog ().size ();
            SendMessageW (children.host, kMsgPostFailTest, 0, reinterpret_cast<LPARAM> (deadHandle));
            check (waitLog (t0, "event=post-fail kind=worker", 1000), "PostMessageW failure frees worker payload");
            check (waitLog (t0, "event=post-fail kind=qr", 1000), "PostMessageW failure frees QR payload");
            check (countOf (logSince (t0), "event=post-fail") == 2, "dead-HWND post failures log both drops");
        }
        check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
               "no payload remains live after forced post failures");

        // 7) Deferred OLE drag teardown: removed() + host release() during the modal loop.
        {
            HWND dragHost = CreateWindowExW (0, L"NetmusicEditorTestHost", L"Netmusic drag host", WS_OVERLAPPEDWINDOW,
                                             CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr, nullptr,
                                             GetModuleHandleW (nullptr), nullptr);
            IComponent* dragComp = nullptr;
            IEditController* dragCtrl = nullptr;
            IPlugView* dragView = nullptr;
            if (openAuxView (dragHost, dragComp, dragCtrl, dragView))
            {
                HWND dragNative = nullptr;
                for (int i = 0; i < 60 && ! dragNative; ++i)
                {
                    PumpFor (30);
                    dragNative = CollectChildren (dragHost).host;
                }
                check (dragNative != nullptr, "drag defer host: native UI window created");
                if (dragNative)
                {
                    const size_t d0 = readLog ().size ();
                    SendMessageW (dragNative, kMsgDragDeferBegin, 0, 0);
                    check (dragView->removed () == kResultOk, "drag defer: removed() during drag returns ok");
                    check (logSince (d0).find ("event=detached") == std::string::npos,
                           "drag defer: teardown waits while the OLE drag frame is active");
                    dragView->release (); // host release during drag; self-ref keeps the view alive
                    dragView = nullptr;
                    SendMessageW (children.host, kMsgDragDeferFinish, 0, 0);
                    check (waitLog (d0, "event=detached", 2000),
                           "drag defer: deferred teardown completes after drag returns");
                    PumpFor (40);
                    check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
                           "drag defer: no payload leak after deferred teardown");
                }
            }
            else
            {
                check (false, "drag defer host: editor view attached");
            }
            if (dragView)
            {
                dragView->removed ();
                dragView->release ();
                dragView = nullptr;
            }
            if (dragCtrl)
            {
                dragCtrl->release ();
                dragCtrl = nullptr;
            }
            if (dragComp)
            {
                dragComp->terminate ();
                dragComp->release ();
                dragComp = nullptr;
            }
            if (dragHost)
                DestroyWindow (dragHost);
        }

        // 8) Cascade DestroyWindow during drag, then removed() before the drag returns.
        {
            HWND dragHost = CreateWindowExW (0, L"NetmusicEditorTestHost", L"Netmusic drag cascade host",
                                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr,
                                             nullptr, GetModuleHandleW (nullptr), nullptr);
            IComponent* dragComp = nullptr;
            IEditController* dragCtrl = nullptr;
            IPlugView* dragView = nullptr;
            if (openAuxView (dragHost, dragComp, dragCtrl, dragView))
            {
                HWND dragNative = nullptr;
                for (int i = 0; i < 60 && ! dragNative; ++i)
                {
                    PumpFor (30);
                    dragNative = CollectChildren (dragHost).host;
                }
                check (dragNative != nullptr, "drag cascade host: native UI window created");
                if (dragNative)
                {
                    const size_t d0 = readLog ().size ();
                    SendMessageW (dragNative, kMsgDragDeferBegin, 0, 0);
                    DestroyWindow (dragHost); // cascade WM_NCDESTROY while the drag frame is active
                    dragHost = nullptr;
                    PumpFor (40);
                    check (logSince (d0).find ("event=shutdown") != std::string::npos,
                           "cascade during drag: WM_NCDESTROY runs core shutdown");
                    check (dragView->removed () == kResultOk, "cascade during drag: removed() is deferred");
                    check (logSince (d0).find ("event=detached") == std::string::npos,
                           "cascade during drag: teardown still waits for drag return");
                    SendMessageW (children.host, kMsgDragDeferFinish, 0, 0);
                    check (waitLog (d0, "event=detached", 2000),
                           "cascade during drag: deferred completion runs after drag returns");
                    PumpFor (40);
                    check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
                           "cascade during drag: no payload leak after deferred completion");
                }
            }
            else
            {
                check (false, "drag cascade host: editor view attached");
            }
            if (dragView)
            {
                dragView->release ();
                dragView = nullptr;
            }
            if (dragCtrl)
            {
                dragCtrl->release ();
                dragCtrl = nullptr;
            }
            if (dragComp)
            {
                dragComp->terminate ();
                dragComp->release ();
                dragComp = nullptr;
            }
            if (dragHost)
                DestroyWindow (dragHost);
        }

        // 9) removed() during drag, then cascade DestroyWindow before the drag returns: the
        // deferred completion callback must still run (COM uninit, UI release) exactly once.
        {
            HWND dragHost = CreateWindowExW (0, L"NetmusicEditorTestHost", L"Netmusic drag removed-first host",
                                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr,
                                             nullptr, GetModuleHandleW (nullptr), nullptr);
            IComponent* dragComp = nullptr;
            IEditController* dragCtrl = nullptr;
            IPlugView* dragView = nullptr;
            if (openAuxView (dragHost, dragComp, dragCtrl, dragView))
            {
                HWND dragNative = nullptr;
                for (int i = 0; i < 60 && ! dragNative; ++i)
                {
                    PumpFor (30);
                    dragNative = CollectChildren (dragHost).host;
                }
                check (dragNative != nullptr, "drag removed-first host: native UI window created");
                if (dragNative)
                {
                    const size_t d0 = readLog ().size ();
                    SendMessageW (dragNative, kMsgDragDeferBegin, 0, 0);
                    check (dragView->removed () == kResultOk, "drag removed-first: removed() is deferred");
                    DestroyWindow (dragHost);
                    dragHost = nullptr;
                    PumpFor (40);
                    check (logSince (d0).find ("event=shutdown") != std::string::npos,
                           "drag removed-first: cascade teardown ran core shutdown");
                    check (logSince (d0).find ("event=detached") == std::string::npos,
                           "drag removed-first: teardown still waits for drag return");
                    SendMessageW (children.host, kMsgDragDeferFinish, 0, 0);
                    check (waitLog (d0, "event=detached", 2000),
                           "drag removed-first: deferred completion still runs after drag returns");
                    PumpFor (40);
                    check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
                           "drag removed-first: no payload leak after deferred completion");
                }
            }
            else
            {
                check (false, "drag removed-first host: editor view attached");
            }
            if (dragView)
            {
                dragView->release ();
                dragView = nullptr;
            }
            if (dragCtrl)
            {
                dragCtrl->release ();
                dragCtrl = nullptr;
            }
            if (dragComp)
            {
                dragComp->terminate ();
                dragComp->release ();
                dragComp = nullptr;
            }
            if (dragHost)
                DestroyWindow (dragHost);
        }
        std::filesystem::remove_all (faultDir, ec);

        // ---- T03: request-level cancellation, converged timeouts, bounded teardown ----
        {
            auto jsonResponse = [] (const std::string& body) {
                TestHttp::Response r;
                r.status = 200;
                r.body = body;
                return r;
            };
            TestHttp::Response hangResp;
            hangResp.hang = true;

            const std::string detailBody =
                "{\"songs\":[{\"id\":778899,\"name\":\"T03 Cancel Song\",\"ar\":[{\"name\":\"T03 Artist\"}],"
                "\"al\":{\"name\":\"T03 Album\",\"picUrl\":\"\"},\"dt\":180000,\"fee\":0}],\"code\":200}";
            const std::string keyBody = "{\"code\":200,\"unikey\":\"4aa71c2e-506e-45d6-8251-a93bbaf70277\"}";

            // Server 1: first detail request hangs, the second succeeds; first QR poll hangs,
            // the next one reports 801 (waiting).
            TestHttp::Server seq;
            const bool seqOk = seq.Start ();
            check (seqOk, "T03: sequence API server started");
            if (seqOk)
            {
                const std::string urlBody =
                    "{\"code\":200,\"data\":[{\"id\":778899,\"url\":\"" + WideToUtf8 (seq.BaseUrl ()) +
                    "/t03/audio.mp3\",\"br\":128000,\"type\":\"mp3\",\"size\":12,\"md5\":\"\","
                    "\"code\":200}]}";
                seq.RouteSequence ("/weapi/v3/song/detail", {hangResp, jsonResponse (detailBody)});
                seq.RouteSequence ("/api/song/detail", {hangResp, jsonResponse (detailBody)});
                seq.Route ("/weapi/song/enhance/player/url", jsonResponse (urlBody));
                seq.Route ("/api/song/enhance/player/url", jsonResponse (urlBody));
                seq.Route ("/api/login/qrcode/unikey", jsonResponse (keyBody));
                TestHttp::Response waiting;
                waiting.status = 200;
                waiting.body = "{\"code\":801,\"message\":\"waiting\"}";
                seq.RouteSequence ("/api/login/qrcode/client/login", {hangResp, waiting});
                TestHttp::Response audio;
                audio.contentType = "audio/mpeg";
                audio.body = std::string (12, 'A');
                seq.Route ("/t03/audio.mp3", audio);
            }
            // Server 2: every route hangs; used for editing-window teardown latency.
            TestHttp::Server hang;
            const bool hangOk = hang.Start ();
            check (hangOk, "T03: hanging API server started");
            if (hangOk)
            {
                hang.Route ("/weapi/v3/song/detail", hangResp);
                hang.Route ("/api/song/detail", hangResp);
                hang.Route ("/weapi/song/enhance/player/url", hangResp);
                hang.Route ("/api/song/enhance/player/url", hangResp);
                hang.Route ("/t03/cover.png", hangResp);
                hang.Route ("/api/login/qrcode/unikey", jsonResponse (keyBody));
                hang.Route ("/api/login/qrcode/client/login", hangResp);
            }
            auto setApiBase = [&] (const std::wstring& base) {
                if (base.empty ())
                    SetEnvironmentVariableW (L"NETMUSIC_API_BASE", nullptr);
                else
                    SetEnvironmentVariableW (L"NETMUSIC_API_BASE", base.c_str ());
            };
            auto requestCount = [] (TestHttp::Server& s, const std::string& prefix) {
                size_t n = 0;
                for (const auto& req : s.Requests ())
                    if (req.target.compare (0, prefix.size (), prefix) == 0)
                        ++n;
                return n;
            };
            wchar_t prevApiT03[2048] {};
            const DWORD prevApiT03Len = GetEnvironmentVariableW (L"NETMUSIC_API_BASE", prevApiT03, 2048);
            const bool hadPrevApiT03 = prevApiT03Len > 0 && prevApiT03Len < 2048;
            const std::wstring prevApiT03Value =
                hadPrevApiT03 ? std::wstring (prevApiT03, prevApiT03Len) : std::wstring ();

            // Pre-create the T07-format cached audio (quality-tagged name + companion metadata) so
            // the post-cancel resolve is a genuine cache hit without a download.
            const std::filesystem::path t03Audio =
                sandbox.cacheDir / L"778899" / L"T03 Artist - T03 Cancel Song [128k].mp3";
            std::filesystem::create_directories (t03Audio.parent_path (), ec);
            WriteTextFile (t03Audio, std::string (12, 'A'));
            WriteTextFile (std::filesystem::path (t03Audio.wstring () + L".meta.txt"),
                           std::string ("version=1\next=mp3\nquality=128k\nbr=128000\nsize=12\n"
                                        "md5=02737e4e8c87d7466b623c1f844fdd71\n"));

            if (seqOk && hangOk)
            {
                setApiBase (seq.BaseUrl ());

                // 1) Resolve hangs on the detail endpoint; cancelling settles quickly and a new
                //    resolve afterwards completes (stale results are dropped by generation token).
                SetWindowTextW (children.linkEdit, L"https://music.163.com/song?id=778899");
                size_t c0 = readLog ().size ();
                const size_t detailBefore = requestCount (seq, "/weapi/v3/song/detail");
                SendMessageW (children.host, kMsgLinkEnter, 0, 0);
                check (waitLog (c0, "event=resolve-start", 2000), "T03: resolve started against local API");
                const bool detailReq = PumpUntil (
                    [&] () { return requestCount (seq, "/weapi/v3/song/detail") > detailBefore; }, 4000);
                check (detailReq, "T03: detail request reached the hanging route");
                const ULONGLONG cancelT0 = GetTickCount64 ();
                SendMessageW (children.host, kMsgCancelTest, 0, 0);
                const bool settled = waitLog (c0, "event=fetchResult ok=0", 3000);
                const ULONGLONG cancelMs = GetTickCount64 () - cancelT0;
                check (settled, "T03: cancel settles while the detail request hangs");
                check (cancelMs < 3000, "T03: cancel latency during a hung request is under 3 s");
                std::printf ("[editortest] T03 cancel-resolve ms=%llu\n",
                             static_cast<unsigned long long> (cancelMs));
                check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
                       "T03: no payload leak after cancelling resolve");

                size_t c1 = readLog ().size ();
                SendMessageW (children.host, kMsgLinkEnter, 0, 0);
                check (waitLog (c1, "event=fetchResult ok=1", 5000),
                       "T03: a new resolve completes after the hung request was cancelled");

                // 2) QR polling hangs; closing the drawer only signals cancellation (UI stays
                //    responsive), then a new QR attempt succeeds with the next poll response.
                const size_t q0 = readLog ().size ();
                SendMessageW (children.host, kMsgOpenSettings, 1, 0);
                PumpFor (350);
                const size_t pollBefore = requestCount (seq, "/api/login/qrcode/client/login");
                clickQrBtnOn (children.host);
                check (waitLog (q0, "event=qr-key ok=1", 5000), "T03: QR key fetched from local API");
                const bool pollReq = PumpUntil (
                    [&] () { return requestCount (seq, "/api/login/qrcode/client/login") > pollBefore; }, 4000);
                check (pollReq, "T03: QR poll reached the hanging route");
                const ULONGLONG drawerT0 = GetTickCount64 ();
                SendMessageW (children.host, kMsgOpenSettings, 0, 0);
                const ULONGLONG drawerMs = GetTickCount64 () - drawerT0;
                check (drawerMs < 3000, "T03: closing the drawer during a hung QR poll is under 3 s");
                std::printf ("[editortest] T03 close-drawer ms=%llu\n",
                             static_cast<unsigned long long> (drawerMs));
                check (logSince (q0).find ("event=qr-cancel") != std::string::npos,
                       "T03: closing the drawer cancels the QR attempt");
                PumpFor (300);
                const size_t q1 = readLog ().size ();
                SendMessageW (children.host, kMsgOpenSettings, 1, 0);
                PumpFor (350);
                clickQrBtnOn (children.host);
                check (waitLog (q1, "event=qr-key ok=1", 5000),
                       "T03: a new QR attempt fetches a key after cancellation");
                check (waitLog (q1, "event=qr-status code=801", 6000),
                       "T03: the new QR attempt gets a poll result (old task result dropped)");
                SendMessageW (children.host, kMsgOpenSettings, 0, 0);
                PumpFor (450);

                // 3) Editor teardown while HTTP work hangs stays under 3 s.
                setApiBase (hang.BaseUrl ());
                auto openHangHost = [&] (HWND& host, IComponent*& comp, IEditController*& ctrl,
                                         IPlugView*& view, ChildInfo& info) -> bool {
                    host = CreateWindowExW (0, L"NetmusicEditorTestHost", L"Netmusic T03 hang host",
                                            WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600,
                                            nullptr, nullptr, GetModuleHandleW (nullptr), nullptr);
                    if (! host || ! openAuxView (host, comp, ctrl, view))
                        return false;
                    info = ChildInfo {};
                    for (int i = 0; i < 60 && ! info.host; ++i)
                    {
                        PumpFor (30);
                        info = CollectChildren (host);
                    }
                    return info.host != nullptr;
                };
                auto closeHangHost = [&] (HWND& host, IComponent*& comp, IEditController*& ctrl, IPlugView*& view) {
                    if (view)
                    {
                        view->release ();
                        view = nullptr;
                    }
                    if (ctrl)
                    {
                        ctrl->release ();
                        ctrl = nullptr;
                    }
                    if (comp)
                    {
                        comp->terminate ();
                        comp->release ();
                        comp = nullptr;
                    }
                    if (host)
                    {
                        DestroyWindow (host);
                        host = nullptr;
                    }
                };

                // 3a) removed() while the detail request hangs.
                {
                    HWND h = nullptr;
                    IComponent* hComp = nullptr;
                    IEditController* hCtrl = nullptr;
                    IPlugView* hView = nullptr;
                    ChildInfo info {};
                    const bool opened = openHangHost (h, hComp, hCtrl, hView, info);
                    check (opened, "T03 hang host: editor view attached");
                    if (opened)
                    {
                        const size_t h0 = readLog ().size ();
                        const size_t detailBefore3 = requestCount (hang, "/weapi/v3/song/detail");
                        if (info.linkEdit)
                            SetWindowTextW (info.linkEdit, L"https://music.163.com/song?id=778899");
                        SendMessageW (info.host, kMsgLinkEnter, 0, 0);
                        check (waitLog (h0, "event=resolve-start", 2000), "T03 hang host: resolve started");
                        const bool hungReq = PumpUntil (
                            [&] () { return requestCount (hang, "/weapi/v3/song/detail") > detailBefore3; }, 4000);
                        check (hungReq, "T03 hang host: hung detail request in flight");
                        const ULONGLONG remT0 = GetTickCount64 ();
                        const Steinberg::tresult rem = hView->removed ();
                        const ULONGLONG remMs = GetTickCount64 () - remT0;
                        check (rem == kResultOk, "T03 hang host: removed() returns ok during hung resolve");
                        check (remMs < 3000, "T03 hang host: closing the editor during a hung resolve is under 3 s");
                        std::printf ("[editortest] T03 close-editor ms=%llu\n",
                                     static_cast<unsigned long long> (remMs));
                        check (logSince (h0).find ("event=detached") != std::string::npos,
                               "T03 hang host: teardown completed (detached logged)");
                        check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
                               "T03 hang host: no payload leak after closing during hung resolve");
                    }
                    closeHangHost (h, hComp, hCtrl, hView);
                }

                // 3b) cascade DestroyWindow while QR polling hangs.
                {
                    HWND h = nullptr;
                    IComponent* hComp = nullptr;
                    IEditController* hCtrl = nullptr;
                    IPlugView* hView = nullptr;
                    ChildInfo info {};
                    const bool opened = openHangHost (h, hComp, hCtrl, hView, info);
                    check (opened, "T03 QR hang host: editor view attached");
                    if (opened)
                    {
                        const size_t h0 = readLog ().size ();
                        SendMessageW (info.host, kMsgOpenSettings, 1, 0);
                        PumpFor (350);
                        const size_t pollBefore3 = requestCount (hang, "/api/login/qrcode/client/login");
                        clickQrBtnOn (info.host);
                        check (waitLog (h0, "event=qr-key ok=1", 5000), "T03 QR hang host: QR key fetched");
                        const bool hungPoll = PumpUntil (
                            [&] () { return requestCount (hang, "/api/login/qrcode/client/login") > pollBefore3; }, 4000);
                        check (hungPoll, "T03 QR hang host: hung QR poll in flight");
                        const ULONGLONG killT0 = GetTickCount64 ();
                        DestroyWindow (h);
                        h = nullptr;
                        const ULONGLONG killMs = GetTickCount64 () - killT0;
                        check (killMs < 3000, "T03 QR hang host: closing the editor during a hung QR poll is under 3 s");
                        std::printf ("[editortest] T03 close-editor-qr ms=%llu\n",
                                     static_cast<unsigned long long> (killMs));
                        check (hView->removed () == kResultOk,
                               "T03 QR hang host: removed() after cascade teardown returns ok");
                        check (logSince (h0).find ("event=shutdown") != std::string::npos,
                               "T03 QR hang host: shutdown completed");
                        check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
                               "T03 QR hang host: no payload leak after closing during hung QR poll");
                    }
                    closeHangHost (h, hComp, hCtrl, hView);
                }

                // 3c) cover download hangs: teardown still bounded by request cancellation.
                {
                    HWND h = nullptr;
                    IComponent* hComp = nullptr;
                    IEditController* hCtrl = nullptr;
                    IPlugView* hView = nullptr;
                    ChildInfo info {};
                    const bool opened = openHangHost (h, hComp, hCtrl, hView, info);
                    check (opened, "T03 cover hang host: editor view attached");
                    if (opened)
                    {
                        const size_t h0 = readLog ().size ();
                        const std::wstring coverUrl = hang.BaseUrl () + L"/t03/cover.png";
                        const size_t coverBefore = requestCount (hang, "/t03/cover.png");
                        SendMessageW (info.host, kMsgCoverTest, 0, reinterpret_cast<LPARAM> (coverUrl.c_str ()));
                        const bool hungCover = PumpUntil (
                            [&] () { return requestCount (hang, "/t03/cover.png") > coverBefore; }, 4000);
                        check (hungCover, "T03 cover hang host: hung cover request in flight");
                        const ULONGLONG remT0 = GetTickCount64 ();
                        const Steinberg::tresult rem = hView->removed ();
                        const ULONGLONG remMs = GetTickCount64 () - remT0;
                        check (rem == kResultOk, "T03 cover hang host: removed() returns ok");
                        check (remMs < 3000, "T03 cover hang host: closing the editor during a hung cover is under 3 s");
                        std::printf ("[editortest] T03 close-editor-cover ms=%llu\n",
                                     static_cast<unsigned long long> (remMs));
                        check (logSince (h0).find ("event=detached") != std::string::npos,
                               "T03 cover hang host: teardown completed");
                        check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
                               "T03 cover hang host: no payload leak after closing during hung cover");
                    }
                    closeHangHost (h, hComp, hCtrl, hView);
                }
                // 4) Stress: repeated start + cancel of hung requests must not crash or leak.
                SetWindowTextW (children.linkEdit, L"https://music.163.com/song?id=778899");
                for (int burst = 0; burst < 6; ++burst)
                {
                    const size_t s0 = readLog ().size ();
                    SendMessageW (children.host, kMsgLinkEnter, 0, 0);
                    PumpFor (15 + burst * 5);
                    SendMessageW (children.host, kMsgCancelTest, 0, 0);
                    const bool burstSettled = PumpUntil (
                        [&] () { return logSince (s0).find ("event=fetchResult") != std::string::npos; }, 4000);
                    check (burstSettled, "T03: cancelled burst settles without hanging");
                }
                PumpFor (150);
                check (static_cast<long long> (SendMessageW (children.host, kMsgMsgStats, 0, 0)) == 0,
                       "T03: no payload leak after repeated cancel stress");
                SetWindowTextW (children.linkEdit, L"");
            }

            if (hadPrevApiT03)
                setApiBase (prevApiT03Value);
            else
                setApiBase (std::wstring ());
            std::filesystem::remove_all (t03Audio.parent_path (), ec);
            seq.Stop ();
            hang.Stop ();
        }
    }

    // T04: corrupt config on disk -> readable banner + timestamped backup; a UI zoom save must go
    // through the field-merge path and keep the salvaged login cookie instead of wiping it.
    {
        const std::filesystem::path cfgT04 = sandbox.dataDir / L"config.json";
        const std::string cfgT04Before = ReadFileBytes (cfgT04);
        const std::wstring t04Cookie =
            std::wstring (L"MUSIC_U") + L"=" + L"cfgtest-ui; __csrf=csrf-ui";
        const std::string corrupt = std::string ("{\n  \"cookie\": \"") + WideToUtf8 (t04Cookie) +
                                    "\",\n  \"quality\": \"exhigh\",\n  \"zoom\": 120,\n  \"extra\": [1, 2";
        WriteTextFile (cfgT04, corrupt);
        const size_t t04LogStart = readLog ().size ();

        HWND t04Host = CreateWindowExW (0, L"NetmusicEditorTestHost", L"Netmusic T04 host",
                                        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr,
                                        nullptr, GetModuleHandleW (nullptr), nullptr);
        IComponent* t04Comp = nullptr;
        IEditController* t04Ctrl = nullptr;
        IPlugView* t04View = nullptr;
        bool t04Attached = false;
        if (t04Host &&
            factory->createInstance (audioUid, IComponent::iid, reinterpret_cast<void**> (&t04Comp)) == kResultOk &&
            t04Comp)
        {
            t04Comp->initialize (nullptr);
            t04Comp->queryInterface (IEditController::iid, reinterpret_cast<void**> (&t04Ctrl));
            if (t04Ctrl)
                t04View = t04Ctrl->createView ("editor");
            if (t04View && t04View->attached (t04Host, kPlatformTypeHWND) == kResultOk)
                t04Attached = true;
        }
        check (t04Attached, "T04 corrupt host: editor view attached");
        if (t04Attached)
        {
            ChildInfo info {};
            for (int i = 0; i < 60 && ! info.host; ++i)
            {
                PumpFor (30);
                info = CollectChildren (t04Host);
            }
            check (info.host != nullptr, "T04 corrupt host: native UI host window created");
            if (info.host)
            {
                PumpFor (150);
                const std::string t04Log = readLog ().substr (t04LogStart);
                const std::string corruptLine = LastLineFor (t04Log, "event=config-corrupt");
                check (! corruptLine.empty (), "T04 corrupt config logs event=config-corrupt");
                const std::string bannerLine = LastLineFor (t04Log, "event=banner level=0");
                check (bannerLine.find ("config.json") != std::string::npos,
                       "T04 corrupt config shows a readable banner mentioning config.json");
                std::printf ("[editortest] T04 banner: %s\n", bannerLine.c_str ());

                const std::string backupName = FieldOf (corruptLine, "backup=");
                check (! backupName.empty () &&
                           ReadFileBytes (sandbox.dataDir / std::filesystem::path (backupName)) == corrupt,
                       "T04 corrupt config backup holds the original bytes");

                // A corrupt config loads with defaults (zoom 100), not the user's initial zoom.
                const int delta = 1;
                const int expectedZoom = 100 + delta * 10;
                SendMessageW (info.host, kMsgZoomPersist, delta, 0);
                PumpFor (150);
                const std::string zoomLine = LastLineFor (readLog ().substr (t04LogStart), "event=zoom value=");
                check (NumberFieldOf (zoomLine, "value=") == expectedZoom,
                       "T04 zoom save changes the zoom through the UI persistence path");
                const std::string cfgAfter = ReadFileBytes (cfgT04);
                check (cfgAfter.find ("\"zoom\": " + std::to_string (expectedZoom)) != std::string::npos,
                       "T04 zoom save persists the new zoom value");
                check (cfgAfter.find ("\"quality\": \"exhigh\"") != std::string::npos,
                       "T04 zoom save keeps the salvaged quality");
                const std::string cookieNeedle = WideToUtf8 (t04Cookie);
                check (cfgAfter.find (cookieNeedle) != std::string::npos,
                       "T04 zoom save keeps the salvaged login cookie in config.json");
                int backups = 0;
                std::error_code bEc;
                for (std::filesystem::directory_iterator it (sandbox.dataDir, bEc), end; ! bEc && it != end;
                     it.increment (bEc))
                    if (it->path ().filename ().wstring ().rfind (L"config.json.corrupt-", 0) == 0)
                        ++backups;
                check (backups == 1, "T04 corrupt backup is created exactly once");
            }
        }
        if (t04View)
            t04View->release ();
        if (t04Ctrl)
            t04Ctrl->release ();
        if (t04Comp)
        {
            t04Comp->terminate ();
            t04Comp->release ();
        }
        if (t04Host)
            DestroyWindow (t04Host);
        WriteTextFile (cfgT04, cfgT04Before);
        std::error_code bEc;
        for (std::filesystem::directory_iterator it (sandbox.dataDir, bEc), end; ! bEc && it != end;
             it.increment (bEc))
            if (it->path ().filename ().wstring ().rfind (L"config.json.corrupt-", 0) == 0)
                std::filesystem::remove (it->path (), bEc);
    }
    // T05: two editors attached on the same UI thread. Each instance must measure/lay out text with
    // its own DirectWrite factory, so closing either one (including the one that initialised last)
    // leaves the survivor's brand width, tab widths, drawer hint heights and Measure probe intact.
    {
        const std::wstring t05OriginalFont =
            Utf8ToWide (ReadConfigJsonString (sandbox.dataDir / L"config.json", "font"));
        const std::vector<std::wstring> t05Fonts = Netmusic::Fonts::List ();
        std::wstring t05Font;
        for (const wchar_t* preferred : {L"Microsoft YaHei", L"Arial", L"Segoe UI"})
        {
            if (std::wstring (preferred) != t05OriginalFont &&
                std::find (t05Fonts.begin (), t05Fonts.end (), preferred) != t05Fonts.end ())
            {
                t05Font = preferred;
                break;
            }
        }
        for (size_t i = 0; t05Font.empty () && i < t05Fonts.size (); ++i)
            if (t05Fonts[i] != t05OriginalFont)
                t05Font = t05Fonts[i];

        struct T05Editor
        {
            HWND host = nullptr;
            IComponent* comp = nullptr;
            IEditController* ctrl = nullptr;
            IPlugView* view = nullptr;
            HWND nativeHost = nullptr;
        };
        auto openEditor = [&] (T05Editor& e, const wchar_t* title) -> bool
        {
            e.host = CreateWindowExW (0, L"NetmusicEditorTestHost", title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                      CW_USEDEFAULT, 800, 600, nullptr, nullptr, GetModuleHandleW (nullptr), nullptr);
            if (! e.host)
                return false;
            if (factory->createInstance (audioUid, IComponent::iid, reinterpret_cast<void**> (&e.comp)) != kResultOk ||
                ! e.comp)
                return false;
            e.comp->initialize (nullptr);
            e.comp->queryInterface (IEditController::iid, reinterpret_cast<void**> (&e.ctrl));
            if (e.ctrl)
                e.view = e.ctrl->createView ("editor");
            if (! e.view || e.view->attached (e.host, kPlatformTypeHWND) != kResultOk)
                return false;
            ChildInfo info {};
            for (int i = 0; i < 60 && ! info.host; ++i)
            {
                PumpFor (30);
                info = CollectChildren (e.host);
            }
            e.nativeHost = info.host;
            return e.nativeHost != nullptr;
        };
        auto closeEditor = [&] (T05Editor& e)
        {
            if (e.view)
            {
                e.view->removed ();
                e.view->release ();
                e.view = nullptr;
            }
            PumpFor (120);
            if (e.ctrl)
            {
                e.ctrl->release ();
                e.ctrl = nullptr;
            }
            if (e.comp)
            {
                e.comp->terminate ();
                e.comp->release ();
                e.comp = nullptr;
            }
            if (e.host)
            {
                DestroyWindow (e.host);
                e.host = nullptr;
            }
            e.nativeHost = nullptr;
            PumpFor (120);
        };
        auto metricsFor = [&] (HWND nativeHost) -> std::string
        {
            const size_t before = readLog ().size ();
            SendMessageW (nativeHost, kMsgLayoutMetrics, 0, 0);
            const std::string full = readLog ();
            const std::string tail = full.size () > before ? full.substr (before) : std::string ();
            return LastLineFor (tail, "event=layout-metrics");
        };
        static const char* kMetricKeys[] = {"brand=", "tabParse=", "tabBeat=", "tabParseText=",
                                            "tabBeatText=", "cookieHint=", "qualityHint=", "fontHint=",
                                            "probeW=", "probeH="};
        auto metricsPositive = [&] (const std::string& line) -> bool
        {
            if (line.empty ())
                return false;
            for (const char* key : kMetricKeys)
                if (std::atof (FieldOf (line, key).c_str ()) <= 0.0)
                    return false;
            return true;
        };
        auto sameMetrics = [&] (const std::string& a, const std::string& b) -> bool
        {
            if (a.empty () || b.empty ())
                return false;
            for (const char* key : kMetricKeys)
                if (FieldOf (a, key) != FieldOf (b, key))
                    return false;
            return true;
        };
        auto runT05 = [&] (bool closeFirst)
        {
            T05Editor first;
            T05Editor second;
            const size_t t05LogStart = readLog ().size ();
            const bool okFirst = openEditor (first, L"Netmusic T05 A");
            const bool okSecond = openEditor (second, L"Netmusic T05 B");
            check (okFirst && okSecond, "T05: two editors attach on the same UI thread");
            if (okFirst && okSecond)
            {
                T05Editor& survivor = closeFirst ? second : first;
                T05Editor& closing = closeFirst ? first : second;
                const std::string before = metricsFor (survivor.nativeHost);
                check (metricsPositive (before), "T05: surviving instance measures text before the close");
                closeEditor (closing);
                const std::string after = metricsFor (survivor.nativeHost);
                check (metricsPositive (after) && sameMetrics (before, after),
                       closeFirst ? "T05: closing A keeps instance B's brand/tab/hint/Measure results identical"
                                  : "T05: closing B keeps instance A's brand/tab/hint/Measure results identical");
                {
                    // The survivor still renders through the rewritten DrawUiText path (clip + shifted
                    // layout box) without raising a UI exception.
                    const size_t snapStart = readLog ().size ();
                    SendMessageW (survivor.nativeHost, kMsgSnapshot, 0, 0);
                    const std::string full = readLog ();
                    const std::string tail = full.size () > snapStart ? full.substr (snapStart) : std::string ();
                    check (tail.find ("event=snapshot ok=1") != std::string::npos &&
                               tail.find ("event=ui-exception") == std::string::npos,
                           "T05: surviving instance renders a snapshot after the close");
                }
                if (! t05Font.empty ())
                {
                    SendMessageW (survivor.nativeHost, kMsgFontTest, 0, reinterpret_cast<LPARAM> (t05Font.c_str ()));
                    PumpFor (150);
                    check (metricsPositive (metricsFor (survivor.nativeHost)),
                           "T05: surviving instance keeps measuring after a font switch");
                    SendMessageW (survivor.nativeHost, kMsgFontTest, 0,
                                  reinterpret_cast<LPARAM> (t05OriginalFont.c_str ()));
                    PumpFor (150);
                    check (sameMetrics (before, metricsFor (survivor.nativeHost)),
                           "T05: switching the font back restores the surviving instance's measurements");
                }
                SendMessageW (survivor.nativeHost, kMsgPage, 1, 0);
                PumpFor (120);
                SendMessageW (survivor.nativeHost, kMsgPage, 0, 0);
                PumpFor (120);
                check (metricsPositive (metricsFor (survivor.nativeHost)),
                       "T05: surviving instance keeps measuring after page switches");
                SendMessageW (survivor.nativeHost, kMsgOpenSettings, 1, 0);
                PumpFor (200);
                check (metricsPositive (metricsFor (survivor.nativeHost)),
                       "T05: surviving instance keeps measuring with the drawer open");
                SendMessageW (survivor.nativeHost, kMsgOpenSettings, 0, 0);
                PumpFor (200);
                check (sameMetrics (before, metricsFor (survivor.nativeHost)),
                       "T05: surviving instance restores its measurements after the drawer closes");
                {
                    const std::string full = readLog ();
                    const std::string tail = full.size () > t05LogStart ? full.substr (t05LogStart) : std::string ();
                    check (tail.find ("event=measure-fallback") == std::string::npos,
                           "T05: surviving instance never fell back to the estimated text size");
                }
            }
            closeEditor (first);
            closeEditor (second);
        };
        runT05 (true);
        runT05 (false);
    }

    // ---- T07: VIP preview clips are rejected before any cache file or drop-zone activation ----
    {
        TestHttp::Server t07Server;
        const bool t07ServerOk = t07Server.Start ();
        check (t07ServerOk, "T07: local API server started");
        if (t07ServerOk)
        {
            auto t07LogSince = [&] (size_t from) {
                const std::string l = readLog ();
                return l.size () > from ? l.substr (from) : std::string ();
            };
            auto t07WaitLog = [&] (size_t from, const std::string& needle, int ms) {
                return PumpUntil ([&] () { return t07LogSince (from).find (needle) != std::string::npos; }, ms);
            };
            auto jsonResp = [] (const std::string& body) {
                TestHttp::Response resp;
                resp.body = body;
                return resp;
            };
            const std::string detailBody =
                "{\"songs\":[{\"id\":7901,\"name\":\"T07 Song\",\"ar\":[{\"name\":\"T07 Artist\"}],"
                "\"al\":{\"name\":\"T07 Album\",\"picUrl\":\"\"},\"dt\":180000,\"fee\":1}],\"code\":200}";
            const std::string playBody (512, 'P');
            const std::string trialBody (256, 'T');
            const std::string serverBase = WideToUtf8 (t07Server.BaseUrl ());
            auto urlBody = [&] (const std::string& path, const std::string& md5, size_t size,
                                const std::string& extra = std::string ()) {
                return "{\"code\":200,\"data\":[{\"id\":7901,\"url\":\"" + serverBase + path +
                       "\",\"br\":320000,\"type\":\"mp3\",\"size\":" + std::to_string (size) +
                       ",\"md5\":\"" + md5 + "\",\"code\":200" + extra + "}]}";
            };
            const std::string playableUrlBody = urlBody ("/t07/play.mp3", "", playBody.size ());
            const std::string trialUrlBody =
                urlBody ("/t07/preview.mp3", "", trialBody.size (), ",\"freeTrialInfo\":{\"start\":0,\"end\":30}");
            const std::string badMd5UrlBody = urlBody ("/t07/play.mp3", std::string (32, '0'), playBody.size ());
            const std::string riskBody = "{\"code\":-462,\"message\":\"风控测试拦截\"}";
            t07Server.RouteSequence ("/weapi/v3/song/detail", {jsonResp (detailBody)});
            t07Server.RouteSequence ("/api/song/detail", {jsonResp (detailBody)});
            t07Server.RouteSequence ("/weapi/song/enhance/player/url",
                                     {jsonResp (playableUrlBody), jsonResp (trialUrlBody), jsonResp (riskBody),
                                      jsonResp (badMd5UrlBody)});
            t07Server.RouteSequence ("/api/song/enhance/player/url", {jsonResp (riskBody)});
            TestHttp::Response playAudio;
            playAudio.contentType = "audio/mpeg";
            playAudio.body = playBody;
            t07Server.RouteSequence ("/t07/play.mp3", {playAudio});
            TestHttp::Response previewAudio;
            previewAudio.contentType = "audio/mpeg";
            previewAudio.body = trialBody;
            t07Server.RouteSequence ("/t07/preview.mp3", {previewAudio});

            // Deterministic sandbox config with a known fake login cookie and the same font as the
            // running editor (so the drop-zone click coordinates stay identical). The original
            // config.json is restored after the test.
            const std::filesystem::path t07Cfg = sandbox.dataDir / L"config.json";
            const std::string t07CfgBefore = ReadFileBytes (t07Cfg);
            const std::string t07Font = ReadConfigJsonString (t07Cfg, "font");
            const std::wstring t07Cookie = L"MUSIC_U=t07-secret-cookie; __csrf=t07-csrf";
            const std::string t07CfgJson = std::string ("{\n  \"cookie\": \"") + WideToUtf8 (t07Cookie) +
                                           "\",\n  \"quality\": \"exhigh\",\n  \"font\": \"" + t07Font +
                                           "\",\n  \"zoom\": 100\n}\n";
            WriteTextFile (t07Cfg, t07CfgJson);

            wchar_t prevApiT07[2048] {};
            const DWORD prevApiT07Len = GetEnvironmentVariableW (L"NETMUSIC_API_BASE", prevApiT07, 2048);
            const bool hadPrevApiT07 = prevApiT07Len > 0 && prevApiT07Len < 2048;
            const std::wstring prevApiT07Value =
                hadPrevApiT07 ? std::wstring (prevApiT07, prevApiT07Len) : std::wstring ();
            auto setApiBaseT07 = [&] (const std::wstring& value) {
                if (value.empty ())
                    SetEnvironmentVariableW (L"NETMUSIC_API_BASE", nullptr);
                else
                    SetEnvironmentVariableW (L"NETMUSIC_API_BASE", value.c_str ());
            };
            setApiBaseT07 (t07Server.BaseUrl ());

            HWND t07Host = CreateWindowExW (0, L"NetmusicEditorTestHost", L"Netmusic T07 host", WS_OVERLAPPEDWINDOW,
                                            CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr, nullptr,
                                            GetModuleHandleW (nullptr), nullptr);
            IComponent* t07Comp = nullptr;
            IEditController* t07Ctrl = nullptr;
            IPlugView* t07View = nullptr;
            bool t07Attached = false;
            if (t07Host &&
                factory->createInstance (audioUid, IComponent::iid, reinterpret_cast<void**> (&t07Comp)) ==
                    kResultOk &&
                t07Comp)
            {
                t07Comp->initialize (nullptr);
                t07Comp->queryInterface (IEditController::iid, reinterpret_cast<void**> (&t07Ctrl));
                if (t07Ctrl)
                    t07View = t07Ctrl->createView ("editor");
                if (t07View && t07View->attached (t07Host, kPlatformTypeHWND) == kResultOk)
                    t07Attached = true;
            }
            check (t07Attached, "T07: editor view attached");
            if (t07Attached)
            {
                ChildInfo info {};
                for (int i = 0; i < 60 && ! info.host; ++i)
                {
                    PumpFor (30);
                    info = CollectChildren (t07Host);
                }
                check (info.host != nullptr && info.linkEdit != nullptr, "T07: native UI host and link EDIT created");
                if (info.host && info.linkEdit)
                {
                    PumpFor (120);
                    auto redacted = [] (const std::string& line) {
                        return line.find ("t07-secret-cookie") == std::string::npos &&
                               line.find ("t07-csrf") == std::string::npos;
                    };
                    auto readClipboardHdropPaths = [] () {
                        std::vector<std::wstring> paths;
                        if (IsClipboardFormatAvailable (CF_HDROP) && OpenClipboard (nullptr))
                        {
                            if (HDROP drop = static_cast<HDROP> (GetClipboardData (CF_HDROP)))
                            {
                                const UINT count = DragQueryFileW (drop, 0xFFFFFFFF, nullptr, 0);
                                for (UINT i = 0; i < count; ++i)
                                {
                                    wchar_t buf[MAX_PATH * 4] {};
                                    if (DragQueryFileW (drop, i, buf, static_cast<UINT> (std::size (buf))) > 0)
                                        paths.emplace_back (buf);
                                }
                            }
                            CloseClipboard ();
                        }
                        return paths;
                    };
                    const LPARAM dropPoint = MAKELPARAM (392, 393);

                    // 1) A playable track resolves and the drop-zone click point is proven to lie
                    //    inside the active drop zone (positive control): clicking copies the file.
                    SetWindowTextW (info.linkEdit, L"https://music.163.com/song?id=7901");
                    const size_t playStart = readLog ().size ();
                    SendMessageW (info.host, kMsgLinkEnter, 0, 0);
                    const bool playSettled = t07WaitLog (playStart, "event=fetchResult ok=1", 8000);
                    check (playSettled, "T07: playable track resolves against the local API");
                    const std::string playLog = t07LogSince (playStart);
                    check (playLog.find ("event=fetchResult ok=1 cached=0 quality=320k") != std::string::npos,
                           "T07: resolve log records the delivered quality tier (320k)");
                    const std::filesystem::path cachedPlay =
                        sandbox.cacheDir / L"7901" / L"T07 Artist - T07 Song [320k].mp3";
                    std::error_code playEc;
                    const bool cachedOk = std::filesystem::is_regular_file (cachedPlay, playEc) &&
                                          std::filesystem::file_size (cachedPlay, playEc) == playBody.size ();
                    check (cachedOk, "T07: cached audio uses the quality-tagged file name");
                    const size_t clickStart = readLog ().size ();
                    SendMessageW (info.host, WM_LBUTTONDOWN, MK_LBUTTON, dropPoint);
                    SendMessageW (info.host, WM_LBUTTONUP, 0, dropPoint);
                    PumpFor (100);
                    check (t07LogSince (clickStart).find ("event=copy-file ok=1") != std::string::npos,
                           "T07: drop-zone click copies the cached track (positive control)");

                    // 2) Preview-only response for the same song: VIP failure, the clip is never
                    //    downloaded, no new cache file, and the previously active drop zone is cleared.
                    const size_t trialStart = readLog ().size ();
                    SendMessageW (info.host, kMsgLinkEnter, 0, 0);
                    const bool settled = t07WaitLog (trialStart, "event=fetchResult ok=0", 6000);
                    check (settled, "T07: preview-only resolve reports a failure");
                    const std::string trialLog = t07LogSince (trialStart);
                    const std::string trialResult = LastLineFor (trialLog, "event=fetchResult ok=0");
                    check (trialResult.find ("kind=vip") != std::string::npos &&
                               trialResult.find ("category=vip-trial") != std::string::npos &&
                               trialResult.find ("detail=freeTrial") != std::string::npos,
                           "T07: failure log records kind=vip category=vip-trial detail=freeTrial");
                    check (redacted (trialResult), "T07: failure log never contains cookie or csrf values");
                    check (trialLog.find ("event=track-cleared reason=vip") != std::string::npos,
                           "T07: preview failure clears the previously active track");
                    const std::string trialBanner = LastLineFor (trialLog, "event=banner");
                    check (trialBanner.find ("试听") != std::string::npos &&
                               trialBanner.find ("黑胶 VIP") != std::string::npos,
                           "T07: preview banner explains the VIP preview limitation");
                    check (trialLog.find ("event=fetchResult ok=1") == std::string::npos,
                           "T07: preview clip is never reported as a completed resolve");
                    bool previewRequested = false;
                    for (const auto& req : t07Server.Requests ())
                        if (req.target.compare (0, 16, "/t07/preview.mp3") == 0)
                            previewRequested = true;
                    check (! previewRequested, "T07: preview clip URL is never downloaded");
                    std::error_code t07Ec;
                    int t07CacheFiles = 0;
                    for (std::filesystem::directory_iterator it (sandbox.cacheDir / L"7901", t07Ec), end;
                         ! t07Ec && it != end; it.increment (t07Ec))
                        if (it->is_regular_file (t07Ec))
                            ++t07CacheFiles;
                    check (t07CacheFiles == 2, "T07: no new cache file is written for the preview-only resolve");
                    check (ReadFileBytes (cachedPlay) == playBody,
                           "T07: preview failure leaves the previously cached audio untouched");
                    const size_t inertStart = readLog ().size ();
                    SendMessageW (info.host, WM_LBUTTONDOWN, MK_LBUTTON, dropPoint);
                    SendMessageW (info.host, WM_LBUTTONUP, 0, dropPoint);
                    PumpFor (100);
                    const std::string inertLog = t07LogSince (inertStart);
                    check (inertLog.find ("event=copy-file") == std::string::npos &&
                               inertLog.find ("event=drag-start") == std::string::npos,
                           "T07: drop zone is inert after a preview-only failure");
                    const std::wstring expectedClip =
                        std::filesystem::weakly_canonical (cachedPlay, t07Ec).wstring ();
                    bool clipOnlyCached = true;
                    for (const auto& path : readClipboardHdropPaths ())
                        if (path.find (L"7901") != std::wstring::npos &&
                            _wcsicmp (path.c_str (), expectedClip.c_str ()) != 0)
                            clipOnlyCached = false;
                    check (clipOnlyCached, "T07: clipboard still holds only the previously copied track");

                    // 3) Root-level -462: readable Chinese reason; the log keeps code and no cookie.
                    const size_t riskStart = readLog ().size ();
                    SendMessageW (info.host, kMsgLinkEnter, 0, 0);
                    const bool riskSettled = t07WaitLog (riskStart, "event=fetchResult ok=0", 6000);
                    check (riskSettled, "T07: -462 resolve reports a failure");
                    const std::string riskLog = t07LogSince (riskStart);
                    const std::string riskResult = LastLineFor (riskLog, "event=fetchResult ok=0");
                    check (riskResult.find ("kind=api") != std::string::npos &&
                               riskResult.find ("category=api-code") != std::string::npos &&
                               riskResult.find ("detail=code=-462") != std::string::npos,
                           "T07: -462 failure log records category=api-code detail=code=-462");
                    check (redacted (riskResult), "T07: -462 failure log never contains cookie or csrf values");
                    const std::string riskBanner = LastLineFor (riskLog, "event=banner");
                    check (riskBanner.find ("风控") != std::string::npos &&
                               riskBanner.find ("风控测试拦截") != std::string::npos,
                           "T07: -462 banner carries the readable risk-control reason");
                    check (riskLog.find ("event=copy-file") == std::string::npos &&
                               riskLog.find ("event=drag-start") == std::string::npos,
                           "T07: -462 failure does not copy or drag");

                    // 4) Wrong server MD5: download failure keeps the code in the log, leaks no
                    //    cookie and leaves no ".part" fragment.
                    const size_t md5Start = readLog ().size ();
                    SendMessageW (info.host, kMsgLinkEnter, 0, 0);
                    const bool md5Settled = t07WaitLog (md5Start, "event=fetchResult ok=0", 6000);
                    check (md5Settled, "T07: wrong server MD5 reports a failure");
                    const std::string md5Log = t07LogSince (md5Start);
                    const std::string md5Result = LastLineFor (md5Log, "event=fetchResult ok=0");
                    check (md5Result.find ("kind=download") != std::string::npos &&
                               md5Result.find ("category=md5") != std::string::npos &&
                               md5Result.find ("detail=md5=") != std::string::npos,
                           "T07: MD5 failure log records category=md5 and the mismatch detail");
                    check (redacted (md5Result), "T07: MD5 failure log never contains cookie or csrf values");
                    int partFiles = 0;
                    for (std::filesystem::directory_iterator it (sandbox.cacheDir / L"7901", t07Ec), end;
                         ! t07Ec && it != end; it.increment (t07Ec))
                        if (it->path ().filename ().wstring ().find (L".part") != std::wstring::npos)
                            ++partFiles;
                    check (partFiles == 0, "T07: failed MD5 download leaves no .part fragment");
                    SetWindowTextW (info.linkEdit, L"");
                    PumpFor (40);
                }
            }
            if (t07View)
            {
                t07View->removed ();
                t07View->release ();
                t07View = nullptr;
            }
            PumpFor (120);
            if (t07Ctrl)
            {
                t07Ctrl->release ();
                t07Ctrl = nullptr;
            }
            if (t07Comp)
            {
                t07Comp->terminate ();
                t07Comp->release ();
                t07Comp = nullptr;
            }
            if (t07Host)
            {
                DestroyWindow (t07Host);
                t07Host = nullptr;
            }
            WriteTextFile (t07Cfg, t07CfgBefore);
            setApiBaseT07 (hadPrevApiT07 ? prevApiT07Value : std::wstring ());
            t07Server.Stop ();
        }
    }

    check (view->removed () == kResultOk, "view->removed()");
    view->release ();
    PumpFor (250);
    ctrl->release ();
    comp->terminate ();
    comp->release ();

    // ---- T13: VST3 project state persistence & UI restore (with/without cached audio) ----
    {
        std::printf ("[editortest] T13 project state checks\n");
        auto hexOf = [&] (const std::wstring& w) {
            const std::string u8 = WideToUtf8 (w);
            static const char* d = "0123456789abcdef";
            std::string out;
            for (unsigned char c : u8)
            {
                out.push_back (d[c >> 4]);
                out.push_back (d[c & 0xF]);
            }
            return out;
        };
        auto unhexW = [] (const std::string& hex) -> std::wstring {
            std::string bytes;
            auto nib = [] (char c) -> int { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
            for (size_t i = 0; i + 1 < hex.size (); i += 2)
                bytes.push_back (static_cast<char> ((nib (hex[i]) << 4) | nib (hex[i + 1])));
            if (bytes.empty ())
                return {};
            const int n = MultiByteToWideChar (CP_UTF8, 0, bytes.data (), static_cast<int> (bytes.size ()), nullptr, 0);
            if (n <= 0)
                return {};
            std::wstring out (static_cast<size_t> (n), L'\0');
            MultiByteToWideChar (CP_UTF8, 0, bytes.data (), static_cast<int> (bytes.size ()), out.data (), n);
            return out;
        };
        auto bytesContainAscii = [] (const std::vector<uint8_t>& b, const std::string& needle) {
            return std::search (b.begin (), b.end (), needle.begin (), needle.end ()) != b.end ();
        };
        auto bytesContainUtf16 = [] (const std::vector<uint8_t>& b, const std::wstring& needle) {
            std::vector<uint8_t> pat;
            for (wchar_t ch : needle)
            {
                pat.push_back (static_cast<uint8_t> (ch & 0xFF));
                pat.push_back (static_cast<uint8_t> ((ch >> 8) & 0xFF));
            }
            return std::search (b.begin (), b.end (), pat.begin (), pat.end ()) != pat.end ();
        };
        auto noSecretsInState = [&] (const std::vector<uint8_t>& b) {
            struct Pat { std::string label; std::vector<uint8_t> pat; };
            auto asciiPat = [] (const std::string& s) { return std::vector<uint8_t> (s.begin (), s.end ()); };
            auto widePat = [] (const std::wstring& w) {
                std::vector<uint8_t> p;
                for (wchar_t ch : w)
                {
                    p.push_back (static_cast<uint8_t> (ch & 0xFF));
                    p.push_back (static_cast<uint8_t> ((ch >> 8) & 0xFF));
                }
                return p;
            };
            const Pat pats[] = {
                {"ascii MUSIC_U", asciiPat ("MUSIC" "_U")}, {"ascii Cookie", asciiPat ("Cookie")},
                {"ascii cookie", asciiPat ("cookie")}, {"utf16 MUSIC_U", widePat (L"MUSIC" L"_U")},
                {"utf16 Cookie", widePat (L"Cookie")}, {"utf16 cookie", widePat (L"cookie")},
                {"ascii sentinel", asciiPat ("t13-secret-cookie-sentinel")},
                {"utf16 sentinel", widePat (L"t13-secret-cookie-sentinel")},
            };
            for (const auto& p : pats)
            {
                const auto it = std::search (b.begin (), b.end (), p.pat.begin (), p.pat.end ());
                if (it != b.end ())
                {
                    std::printf ("    T13 secret-pattern hit: %s at byte %zu\n", p.label.c_str (),
                                 static_cast<size_t> (it - b.begin ()));
                    return false;
                }
            }
            return true;
        };
        auto stateWithoutSecretsLabel = [&] (const char* suffix) {
            return std::string ("T13: serialized bytes contain no MUSIC_U/Cookie substrings ") + suffix;
        };

        TestHttp::Server t13Server;
        check (t13Server.Start (), "T13: local API server started");
        const std::filesystem::path wavPath = sandbox.dataDir / L"t13-120bpm-source.wav";
        const bool wavWritten = TestWav::Write (wavPath, 120.0, 0, false, 8.0);
        check (wavWritten, "T13: synthetic 120 BPM WAV fixture generated");
        const std::string wavBytes = ReadFileBytes (wavPath);
        check (! wavBytes.empty (), "T13: WAV fixture bytes readable");

        const std::string detailBody =
            "{\"songs\":[{\"id\":1313,\"name\":\"T13 Restore Song\",\"ar\":[{\"name\":\"T13 Artist\"}],"
            "\"al\":{\"name\":\"T13 Album\",\"picUrl\":\"\"},\"dt\":180000,\"fee\":0}],\"code\":200}";
        const std::string serverBase = WideToUtf8 (t13Server.BaseUrl ());
        const std::string urlBody =
            "{\"code\":200,\"data\":[{\"id\":1313,\"url\":\"" + serverBase + "/t13/audio.wav\","
            "\"br\":320000,\"type\":\"wav\",\"size\":" + std::to_string (wavBytes.size ()) +
            ",\"md5\":\"\",\"code\":200}]}";
        TestHttp::Response detailResp, urlResp, audioResp;
        detailResp.body = detailBody;
        urlResp.body = urlBody;
        audioResp.contentType = "audio/wav";
        audioResp.body = wavBytes;
        t13Server.Route ("/weapi/v3/song/detail", detailResp);
        t13Server.Route ("/api/song/detail", detailResp);
        t13Server.Route ("/weapi/song/enhance/player/url", urlResp);
        t13Server.Route ("/api/song/enhance/player/url", urlResp);
        t13Server.Route ("/t13/audio.wav", audioResp);

        const std::filesystem::path t13CfgPath = sandbox.dataDir / L"config.json";
        const std::string t13CfgBefore = ReadFileBytes (t13CfgPath);
        const std::string t13Font = ReadConfigJsonString (t13CfgPath, "font");
        const std::wstring t13Cookie = std::wstring (L"MUSIC" L"_U") + L"=t13-secret-cookie-sentinel-7788; __csrf=t13-csrf-7788";
        const std::string t13CfgJson = std::string ("{\n  \"cookie\": \"") + WideToUtf8 (t13Cookie) +
            "\",\n  \"quality\": \"lossless\",\n  \"font\": \"" + t13Font + "\",\n  \"zoom\": 100\n}\n";
        WriteTextFile (t13CfgPath, t13CfgJson);
        wchar_t prevApiT13[2048] {};
        const DWORD prevApiT13Len = GetEnvironmentVariableW (L"NETMUSIC_API_BASE", prevApiT13, 2048);
        const bool hadPrevApiT13 = prevApiT13Len > 0 && prevApiT13Len < 2048;
        const std::wstring prevApiT13Value =
            hadPrevApiT13 ? std::wstring (prevApiT13, prevApiT13Len) : std::wstring ();
        SetEnvironmentVariableW (L"NETMUSIC_API_BASE", t13Server.BaseUrl ().c_str ());

        struct T13Ed
        {
            HWND host = nullptr;
            HWND native = nullptr;
            HWND link = nullptr;
            IComponent* comp = nullptr;
            IEditController* ctrl = nullptr;
            IPlugView* view = nullptr;
        };
        auto makeComp = [&] (T13Ed& e) -> bool {
            if (factory->createInstance (audioUid, IComponent::iid, reinterpret_cast<void**> (&e.comp)) !=
                    kResultOk ||
                ! e.comp)
                return false;
            if (e.comp->initialize (nullptr) != kResultOk)
                return false;
            e.comp->queryInterface (IEditController::iid, reinterpret_cast<void**> (&e.ctrl));
            return e.ctrl != nullptr;
        };
        auto attachView = [&] (T13Ed& e, const wchar_t* title) -> bool {
            e.host = CreateWindowExW (0, L"NetmusicEditorTestHost", title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                      CW_USEDEFAULT, 800, 600, nullptr, nullptr, GetModuleHandleW (nullptr), nullptr);
            if (! e.host || ! e.ctrl)
                return false;
            e.view = e.ctrl->createView ("editor");
            if (! e.view || e.view->attached (e.host, kPlatformTypeHWND) != kResultOk)
                return false;
            ChildInfo info {};
            for (int i = 0; i < 60 && ! info.host; ++i)
            {
                PumpFor (30);
                info = CollectChildren (e.host);
            }
            e.native = info.host;
            e.link = info.linkEdit;
            PumpFor (80);
            return e.native != nullptr;
        };
        auto openEd = [&] (T13Ed& e, const wchar_t* title) -> bool {
            return makeComp (e) && attachView (e, title);
        };
        auto closeEd = [&] (T13Ed& e) {
            if (e.view)
            {
                e.view->removed ();
                e.view->release ();
                e.view = nullptr;
            }
            PumpFor (80);
            if (e.ctrl)
            {
                e.ctrl->release ();
                e.ctrl = nullptr;
            }
            if (e.comp)
            {
                e.comp->terminate ();
                e.comp->release ();
                e.comp = nullptr;
            }
            if (e.host)
            {
                DestroyWindow (e.host);
                e.host = nullptr;
            }
            e.native = nullptr;
            e.link = nullptr;
            PumpFor (40);
        };
        auto infoLine = [&] (HWND native) {
            const size_t before = readLog ().size ();
            SendMessageW (native, kMsgProjectStateInfo, 0, 0);
            const std::string full = readLog ();
            return LastLineFor (full.size () > before ? full.substr (before) : std::string (),
                                "event=project-state-info");
        };
        auto dropCenter = [&] (const std::string& info) -> DWORD {
            const std::string d = FieldOf (info, "drop=");
            int l = 0, t = 0, r = 0, b = 0;
            if (std::sscanf (d.c_str (), "%d,%d,%d,%d", &l, &t, &r, &b) != 4)
                return MAKELPARAM (0, 0);
            return MAKELPARAM ((l + r) / 2, (t + b) / 2);
        };
        auto clickDrop = [&] (HWND native, const std::string& info) {
            const DWORD pt = dropCenter (info);
            SendMessageW (native, WM_LBUTTONDOWN, MK_LBUTTON, pt);
            SendMessageW (native, WM_LBUTTONUP, 0, pt);
            PumpFor (120);
        };
        auto clickDropRectValid = [&] (const std::string& info) {
            int l = 0, t = 0, r = 0, b = 0;
            const std::string d = FieldOf (info, "drop=");
            return std::sscanf (d.c_str (), "%d,%d,%d,%d", &l, &t, &r, &b) == 4 && r > l + 10 && b > t + 10;
        };

        T13Ed a;
        const bool openedA = openEd (a, L"Netmusic T13 A");
        check (openedA && a.link != nullptr, "T13: source editor A created and attached");
        if (openedA && a.link)
        {
            SetWindowTextW (a.link, L"https://music.163.com/song?id=1313");
            const size_t aStart = readLog ().size ();
            SendMessageW (a.native, kMsgLinkEnter, 0, 0);
            const bool fetchOk = PumpUntil (
                [&] () { return readLog ().find ("event=fetchResult ok=1", aStart) != std::string::npos; },
                15000);
            check (fetchOk, "T13: source track resolves and downloads through local API");
            const bool analysisOk = PumpUntil (
                [&] () { return readLog ().find ("event=analysis ok=1", aStart) != std::string::npos; },
                60000);
            check (analysisOk, "T13: beat analysis completes on the parsed track before export");
            PumpFor (100);

            const std::string infoA = infoLine (a.native);
            check (NumberFieldOf (infoA, "hasTrack=") == 1 && NumberFieldOf (infoA, "cacheReady=") == 1 &&
                       NumberFieldOf (infoA, "dropOk=") == 1 &&
                       FieldOf (infoA, "titleHex=") == hexOf (L"T13 Restore Song") &&
                       FieldOf (infoA, "artistsHex=") == hexOf (L"T13 Artist") &&
                       FieldOf (infoA, "albumHex=") == hexOf (L"T13 Album") &&
                       FieldOf (infoA, "typeHex=") == hexOf (L"wav") &&
                       NumberFieldOf (infoA, "br=") == 320000 && NumberFieldOf (infoA, "dur=") == 180000 &&
                       NumberFieldOf (infoA, "size=") == static_cast<long long> (wavBytes.size ()),
                   "T13: parsed track card and audio metadata present before export");
            check (NumberFieldOf (infoA, "beatState=") == 2 && NumberFieldOf (infoA, "tonic=") >= 0 &&
                       NumberFieldOf (infoA, "tonic=") <= 11 && FieldOf (infoA, "bpm=") != "0.0000" &&
                       ! FieldOf (infoA, "keyHex=").empty (),
                   "T13: beat BPM/key analysis-completed fields present before export");

            TestMemStream exported;
            const tresult getR = a.comp->getState (&exported);
            check (getR == kResultOk && exported.bytes.size () > 60 &&
                       exported.bytes[0] == 'N' && exported.bytes[1] == 'M',
                   "T13: getState exports versioned magic+version header");
            check (noSecretsInState (exported.bytes),
                   stateWithoutSecretsLabel ("(despite configured MUSIC_U login state)").c_str ());
            TestMemStream exportedViaCtrl;
            check (a.ctrl->getState (&exportedViaCtrl) == kResultOk &&
                       exportedViaCtrl.bytes == exported.bytes,
                   "T13: controller getState and component getState produce identical streams");

            // B: restore into an already-open new instance via IComponent::setState.
            T13Ed b;
            check (openEd (b, L"Netmusic T13 B"), "T13: target editor B created before setState");
            if (b.native)
            {
                const std::string beforeInfoB = infoLine (b.native);
                check (NumberFieldOf (beforeInfoB, "hasTrack=") == 0,
                       "T13: new instance B starts with no track before state restore");
                const size_t reqBefore = t13Server.Requests ().size ();
                const size_t logBeforeB = readLog ().size ();
                TestMemStream inB (exported.bytes);
                check (b.comp->setState (&inB) == kResultOk,
                       "T13: setState returns kResultOk for valid track state stream");
                const bool restoredB = PumpUntil (
                    [&] () {
                        const std::string l = readLog ();
                        return l.size () > logBeforeB &&
                               l.find ("event=state-restore ok=1 cache=1", logBeforeB) != std::string::npos;
                    },
                    3000);
                PumpFor (100);
                check (restoredB, "T13: open UI safely notified and applied restored state");
                const std::string infoB = infoLine (b.native);
                check (NumberFieldOf (infoB, "hasTrack=") == 1 && NumberFieldOf (infoB, "cacheReady=") == 1 &&
                           NumberFieldOf (infoB, "cached=") == 1 && NumberFieldOf (infoB, "dropOk=") == 1,
                       "T13: restored card and drop zone active when cache file exists");
                check (FieldOf (infoB, "titleHex=") == FieldOf (infoA, "titleHex=") &&
                           FieldOf (infoB, "artistsHex=") == FieldOf (infoA, "artistsHex=") &&
                           FieldOf (infoB, "albumHex=") == FieldOf (infoA, "albumHex=") &&
                           FieldOf (infoB, "typeHex=") == FieldOf (infoA, "typeHex=") &&
                           FieldOf (infoB, "br=") == FieldOf (infoA, "br=") &&
                           FieldOf (infoB, "dur=") == FieldOf (infoA, "dur=") &&
                           FieldOf (infoB, "size=") == FieldOf (infoA, "size=") &&
                           FieldOf (infoB, "downgraded=") == FieldOf (infoA, "downgraded=") &&
                           FieldOf (infoB, "noteHex=") == FieldOf (infoA, "noteHex="),
                       "T13: restored metadata (title/artists/album/ext/br/duration/size/note/downgrade) matches");
                check (NumberFieldOf (infoB, "beatState=") == 2 &&
                           FieldOf (infoB, "bpm=") == FieldOf (infoA, "bpm=") &&
                           FieldOf (infoB, "tonic=") == FieldOf (infoA, "tonic=") &&
                           FieldOf (infoB, "minor=") == FieldOf (infoA, "minor=") &&
                           FieldOf (infoB, "keyHex=") == FieldOf (infoA, "keyHex="),
                       "T13: restored beat BPM/key values and completion state match source");
                TestMemStream reExported;
                check (b.comp->getState (&reExported) == kResultOk && reExported.bytes == exported.bytes,
                       "T13: re-exported state after restore is byte-identical (full metadata round-trip)");

                const std::string tailB = readLog ().substr (logBeforeB);
                check (t13Server.Requests ().size () == reqBefore &&
                           tailB.find ("event=analysis-start") == std::string::npos &&
                           tailB.find ("event=resolve-start") == std::string::npos,
                       "T13: restore triggers neither re-download nor forced re-analysis");

                const size_t rectStart = readLog ().size ();
                SendMessageW (b.native, kMsgPage, 1, 0);
                PumpFor (80);
                SendMessageW (b.native, kMsgLayoutRects, 0, 0);
                const std::string rectLog = readLog ().substr (rectStart);
                const std::string rectsLine = LastLineFor (rectLog, "event=layout-rects");
                check (! FieldOf (infoB, "bpm1=").empty () &&
                           FieldOf (infoB, "bpm1=") == FieldOf (infoA, "bpm1=") &&
                           FieldOf (rectsLine, "bpmDisplay=") == FieldOf (infoB, "bpm1=") &&
                           tailB.find ("event=analysis-start") == std::string::npos,
                       "T13: beat page renders restored BPM without starting analysis");
                SendMessageW (b.native, kMsgPage, 0, 0);
                PumpFor (60);
                const std::string infoBPage0 = infoLine (b.native);
                const size_t clickLogStart = readLog ().size ();
                clickDrop (b.native, infoBPage0);
                check (clickDropRectValid (infoBPage0) &&
                           readLog ().find ("event=copy-file ok=1", clickLogStart) != std::string::npos,
                       "T13: restored drop zone click copies cached audio (drag/copy enabled)");
            }
            closeEd (b);

            // C: host restores component state via IEditController::setComponentState BEFORE opening UI.
            T13Ed c;
            check (makeComp (c), "T13: controller-path instance C component created");
            if (c.ctrl)
            {
                TestMemStream inC (exported.bytes);
                check (c.ctrl->setComponentState (&inC) == kResultOk,
                       "T13: IEditController::setComponentState accepts state before view exists");
            }
            check (attachView (c, L"Netmusic T13 C"), "T13: editor C view attaches after pre-UI restore");
            if (c.native)
            {
                const std::string infoC = infoLine (c.native);
                check (NumberFieldOf (infoC, "hasTrack=") == 1 &&
                           NumberFieldOf (infoC, "cacheReady=") == 1 &&
                           NumberFieldOf (infoC, "dropOk=") == 1 &&
                           NumberFieldOf (infoC, "beatState=") == 2 &&
                           FieldOf (infoC, "titleHex=") == FieldOf (infoA, "titleHex=") &&
                           FieldOf (infoC, "bpm=") == FieldOf (infoA, "bpm="),
                       "T13: state restored before view creation appears on attach (card + beat + drag)");
            }
            closeEd (c);
            closeEd (a);
            const std::wstring cachedWavPath = unhexW (FieldOf (infoA, "filePathHex="));
            const std::string cachedAudioBackup = ReadFileBytes (cachedWavPath);
            check (! cachedWavPath.empty () && ! cachedAudioBackup.empty (),
                   "T13: cached audio bytes backed up for 0-byte/replacement restore checks");

            // Clear the isolated cache directory and restore again: metadata stays, drag disabled.
            std::error_code rmEc;
            std::filesystem::remove_all (sandbox.cacheDir, rmEc);
            std::filesystem::create_directories (sandbox.cacheDir, rmEc);
            size_t remainingCacheItems = 0;
            for (std::filesystem::directory_iterator it (sandbox.cacheDir, rmEc), end;
                 ! rmEc && it != end; it.increment (rmEc))
                ++remainingCacheItems;
            check (remainingCacheItems == 0, "T13: isolated cache directory emptied for cache-loss case");

            T13Ed d;
            check (openEd (d, L"Netmusic T13 D"), "T13: fresh instance D opened after cache clear");
            if (d.native)
            {
                const size_t reqBeforeD = t13Server.Requests ().size ();
                TestMemStream inD (exported.bytes);
                check (d.comp->setState (&inD) == kResultOk,
                       "T13: state import still succeeds when cached audio file is gone");
                PumpFor (250);
                const size_t dInfoLogStart = readLog ().size ();
                const std::string infoD = infoLine (d.native);
                const std::string dInfoTail = readLog ().substr (dInfoLogStart);
                check (NumberFieldOf (infoD, "hasTrack=") == 1 && NumberFieldOf (infoD, "cacheReady=") == 0 &&
                           NumberFieldOf (infoD, "cached=") == 0 && NumberFieldOf (infoD, "dropOk=") == 0,
                       "T13: cache-deleted restore keeps track card but disables drop/drag readiness");
                check (FieldOf (infoD, "titleHex=") == FieldOf (infoA, "titleHex=") &&
                           FieldOf (infoD, "artistsHex=") == FieldOf (infoA, "artistsHex=") &&
                           FieldOf (infoD, "albumHex=") == FieldOf (infoA, "albumHex=") &&
                           FieldOf (infoD, "br=") == FieldOf (infoA, "br=") &&
                           FieldOf (infoD, "dur=") == FieldOf (infoA, "dur="),
                       "T13: cache-deleted restore still displays track metadata");
                check (FieldOf (infoD, "footerHex=") == hexOf (L"缓存已清理，请重新解析") &&
                           FieldOf (infoD, "bannerHex=") == hexOf (L"曲目缓存已清理，请重新解析该曲目后再拖拽"),
                       "T13: cache-deleted restore prompts cache cleaned and re-parse required");
                check (dInfoTail.find ("event=drag-rejected reason=cache-missing") != std::string::npos,
                       "T13: drag validator explicitly rejects drag for missing cache");

                const size_t clickDStart = readLog ().size ();
                clickDrop (d.native, infoD);
                const std::string afterClickD = readLog ().substr (clickDStart);
                check (afterClickD.find ("event=drag-start") == std::string::npos &&
                           afterClickD.find ("event=copy-file ok=1") == std::string::npos &&
                           afterClickD.find ("event=drag-end") == std::string::npos,
                       "T13: clicking drop zone with deleted cache neither drags nor copies files");

                const size_t beatDStart = readLog ().size ();
                SendMessageW (d.native, kMsgPage, 1, 0);
                PumpFor (100);
                SendMessageW (d.native, kMsgLayoutRects, 0, 0);
                const std::string beatDTail = readLog ().substr (beatDStart);
                check (beatDTail.find ("event=analysis-start") == std::string::npos &&
                           FieldOf (LastLineFor (beatDTail, "event=layout-rects"), "bpmDisplay=") == "--" &&
                           t13Server.Requests ().size () == reqBeforeD,
                       "T13: missing-cache beat page shows -- and never auto-reanalyzes or re-downloads");
                TestMemStream exportedMissing;
                check (d.comp->getState (&exportedMissing) == kResultOk &&
                           noSecretsInState (exportedMissing.bytes),
                       "T13: state re-exported after cache loss also contains no Cookie/MUSIC_U");

                // Bad / empty / truncated / version-mismatch streams must all fail cleanly and not clobber UI.
                check (d.comp->setState (nullptr) == kInvalidArgument &&
                           d.comp->getState (nullptr) != kResultOk,
                       "T13: null state stream returns explicit kInvalidArgument");
                TestMemStream zeroStream;
                check (d.comp->setState (&zeroStream) == kResultFalse,
                       "T13: empty stream returns explicit kResultFalse");
                const size_t fullSize = exported.bytes.size ();
                const size_t cuts[] = {1, 4, 16, 51, 52, 60, fullSize / 2, fullSize - 1};
                int failedCuts = 0;
                for (size_t cut : cuts)
                {
                    std::vector<uint8_t> sub (exported.bytes.begin (),
                                              exported.bytes.begin () + std::min (cut, fullSize));
                    TestMemStream ms (sub);
                    if (d.comp->setState (&ms) != kResultOk)
                        ++failedCuts;
                }
                check (failedCuts == 8, "T13: all 8 truncated stream lengths return failure codes");
                std::vector<uint8_t> wrongVer = exported.bytes;
                wrongVer[4] = 99;
                TestMemStream wrongVerMs (wrongVer);
                check (d.comp->setState (&wrongVerMs) == kResultFalse,
                       "T13: state version mismatch returns explicit kResultFalse");
                TestMemStream shortWrite;
                shortWrite.maxWriteBytes = 12;
                check (d.comp->getState (&shortWrite) != kResultOk,
                       "T13: getState propagates short stream write as failure");
                TestMemStream truncCtrl (std::vector<uint8_t> (exported.bytes.begin (),
                                                             exported.bytes.begin () + 40));
                check (d.ctrl->setComponentState (&truncCtrl) != kResultOk,
                       "T13: controller setComponentState also rejects truncated stream");
                PumpFor (100);
                const std::string infoDAfter = infoLine (d.native);
                check (FieldOf (infoDAfter, "titleHex=") == FieldOf (infoD, "titleHex=") &&
                           FieldOf (infoDAfter, "hasTrack=") == FieldOf (infoD, "hasTrack=") &&
                           FieldOf (infoDAfter, "cacheReady=") == FieldOf (infoD, "cacheReady="),
                       "T13: rejected state streams leave existing UI state unchanged");
            }
            closeEd (d);
            if (! cachedWavPath.empty () && ! cachedAudioBackup.empty ())
            {
                std::error_code cacheEc;
                std::filesystem::create_directories (std::filesystem::path (cachedWavPath).parent_path (), cacheEc);
                WriteTextFile (cachedWavPath, "");
                check (std::filesystem::file_size (cachedWavPath, cacheEc) == 0,
                       "T13: zero-byte cache placeholder written");
                T13Ed e;
                check (openEd (e, L"Netmusic T13 E"), "T13: fresh instance E opened for zero-byte/controller tests");
                if (e.native)
                {
                    TestMemStream inZeroCache (exported.bytes);
                    check (e.comp->setState (&inZeroCache) == kResultOk, "T13: setState ok for zero-byte cache case");
                    PumpFor (250);
                    const std::string infoEZero = infoLine (e.native);
                    check (NumberFieldOf (infoEZero, "hasTrack=") == 1 &&
                               NumberFieldOf (infoEZero, "cacheReady=") == 0 &&
                               NumberFieldOf (infoEZero, "dropOk=") == 0,
                           "T13: existing but 0-byte cache file is treated as cache missing and drag disabled");
                    WriteTextFile (cachedWavPath, cachedAudioBackup);
                    const size_t ctrlRestoreStart = readLog ().size ();
                    TestMemStream inCtrlOnline (exported.bytes);
                    check (e.ctrl->setState (&inCtrlOnline) == kResultOk,
                           "T13: IEditController::setState (setEditorState slot) returns kResultOk on open UI");
                    const bool ctrlRestored = PumpUntil (
                        [&] () {
                            const std::string l = readLog ();
                            return l.find ("event=state-restore ok=1 cache=1", ctrlRestoreStart) != std::string::npos;
                        },
                        3000);
                    PumpFor (120);
                    check (ctrlRestored, "T13: online IEditController::setState notified UI refresh");
                    const std::string infoE = infoLine (e.native);
                    check (NumberFieldOf (infoE, "hasTrack=") == 1 && NumberFieldOf (infoE, "cacheReady=") == 1 &&
                               NumberFieldOf (infoE, "dropOk=") == 1 && NumberFieldOf (infoE, "beatState=") == 2 &&
                               FieldOf (infoE, "titleHex=") == FieldOf (infoA, "titleHex=") &&
                               FieldOf (infoE, "bpm=") == FieldOf (infoA, "bpm=") &&
                               FieldOf (infoE, "keyHex=") == FieldOf (infoA, "keyHex="),
                           "T13: online IEditController::setState restores card, BPM/key and drag readiness");
                    const size_t eClickStart = readLog ().size ();
                    clickDrop (e.native, infoE);
                    check (readLog ().find ("event=copy-file ok=1", eClickStart) != std::string::npos,
                           "T13: after online IEditController::setState drop-zone click copies cached file");
                    check (FieldOf (infoA, "bpm=") != "97.5000",
                           "T13: source BPM differs from injected stale BPM fixture");
                    const size_t raceStart = readLog ().size ();
                    const LRESULT qPost = SendMessageW (e.native, kMsgQueueBeatResultTest, 0, 0);
                    TestMemStream raceStream (exported.bytes);
                    const tresult raceSet = e.comp->setState (&raceStream);
                    const bool staleDispatched = PumpUntil (
                        [&] () {
                            const std::string l = readLog ();
                            return l.find ("event=analysis ok=1 bpm=97.50", raceStart) != std::string::npos;
                        },
                        5000);
                    PumpFor (350);
                    const std::string infoRace = infoLine (e.native);
                    TestMemStream raceReExport;
                    check (qPost == 1 && raceSet == kResultOk && staleDispatched,
                           "T13: P1 setup confirmed stale worker message queued before kMsgProjectState and dispatched");
                    check (FieldOf (infoRace, "bpm=") == FieldOf (infoA, "bpm=") &&
                               FieldOf (infoRace, "tonic=") == FieldOf (infoA, "tonic=") &&
                               FieldOf (infoRace, "keyHex=") == FieldOf (infoA, "keyHex=") &&
                               NumberFieldOf (infoRace, "cacheReady=") == 1 &&
                               e.comp->getState (&raceReExport) == kResultOk &&
                               raceReExport.bytes == exported.bytes,
                           "T13: P1 race resolved in host state favor for UI and subsequent getState");
                }
                closeEd (e);
        {
            auto openViewOn = [&] (IEditController* ctrl, IPlugView*& outView, HWND& outHost, HWND& outNative,
                                   const wchar_t* title) -> bool {
                outHost = CreateWindowExW (0, L"NetmusicEditorTestHost", title, WS_OVERLAPPEDWINDOW,
                                           CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr, nullptr,
                                           GetModuleHandleW (nullptr), nullptr);
                outView = ctrl ? ctrl->createView ("editor") : nullptr;
                if (! outView || ! outHost || outView->attached (outHost, kPlatformTypeHWND) != kResultOk)
                    return false;
                ChildInfo info {};
                for (int i = 0; i < 60 && ! info.host; ++i)
                {
                    PumpFor (30);
                    info = CollectChildren (outHost);
                }
                outNative = info.host;
                PumpFor (60);
                return outNative != nullptr;
            };
            auto closeViewOnly = [&] (IPlugView*& view, HWND& host, HWND& native) {
                if (view)
                {
                    view->removed ();
                    view->release ();
                    view = nullptr;
                }
                PumpFor (80);
                if (host)
                {
                    DestroyWindow (host);
                    host = nullptr;
                }
                native = nullptr;
                PumpFor (40);
            };
            T13Ed f;
            check (makeComp (f), "T13: reopen-regression component F created");
            if (f.comp && f.ctrl)
            {
                TestMemStream inF (exported.bytes);
                check (f.comp->setState (&inF) == kResultOk, "T13: setState(A) applied before view 1");
                IPlugView* view1 = nullptr;
                HWND host1 = nullptr, native1 = nullptr;
                const bool v1Ok = openViewOn (f.ctrl, view1, host1, native1, L"Netmusic T13 reopen v1");
                check (v1Ok, "T13: view 1 attached on same component after setState(A)");
                const std::string infoV1 = native1 ? infoLine (native1) : std::string ();
                check (NumberFieldOf (infoV1, "hasTrack=") == 1 &&
                           FieldOf (infoV1, "bpm=") == FieldOf (infoA, "bpm="),
                       "T13: view 1 shows host-restored A before newer UI state update");
                const size_t bStart = readLog ().size ();
                if (native1)
                    SendMessageW (native1, kMsgQueueBeatResultTest, 0, 0);
                PumpUntil (
                    [&] () {
                        const std::string l = readLog ();
                        return l.find ("event=analysis ok=1 bpm=97.50", bStart) != std::string::npos;
                    },
                    5000);
                PumpFor (80);
                const std::string infoSnapB = native1 ? infoLine (native1) : std::string ();
                TestMemStream snapshotB;
                f.comp->getState (&snapshotB);
                check (FieldOf (infoSnapB, "bpm=") == "97.5000" &&
                           snapshotB.bytes != exported.bytes,
                       "T13: newer UI-originated state B updated snapshot after setState(A)");
                closeViewOnly (view1, host1, native1);
                IPlugView* view2 = nullptr;
                HWND host2 = nullptr, native2 = nullptr;
                const bool v2Ok = openViewOn (f.ctrl, view2, host2, native2, L"Netmusic T13 reopen v2");
                check (v2Ok, "T13: view 2 recreated on same component instance");
                const std::string infoV2 = native2 ? infoLine (native2) : std::string ();
                TestMemStream exportAfterReopen;
                f.comp->getState (&exportAfterReopen);
                check (NumberFieldOf (infoV2, "hasTrack=") == 1 &&
                           FieldOf (infoV2, "bpm=") == "97.5000" &&
                           FieldOf (infoV2, "titleHex=") == FieldOf (infoA, "titleHex=") &&
                           exportAfterReopen.bytes == snapshotB.bytes,
                       "T13: reopened view keeps newer snapshot B instead of stale hostState_ A");
                IPlugView* view3 = nullptr;
                HWND host3 = nullptr, native3 = nullptr;
                const bool v3Ok = openViewOn (f.ctrl, view3, host3, native3, L"Netmusic T13 multi view");
                const std::string infoV3 = native3 ? infoLine (native3) : std::string ();
                check (v3Ok && FieldOf (infoV3, "bpm=") == "97.5000",
                       "T13: concurrent second view also shows current snapshot B");
                closeViewOnly (view3, host3, native3);
                closeViewOnly (view2, host2, native2);
            }
            if (f.ctrl)
                f.ctrl->release ();
            if (f.comp)
            {
                f.comp->terminate ();
                f.comp->release ();
            }
            f.ctrl = nullptr;
            f.comp = nullptr;
            PumpFor (60);
        }
            }
        }
        SetEnvironmentVariableW (L"NETMUSIC_API_BASE",
                                 hadPrevApiT13 ? prevApiT13Value.c_str () : nullptr);
        WriteTextFile (t13CfgPath, t13CfgBefore);
        t13Server.Stop ();
    }

    // Production-mode gate: without NETMUSIC_EDITOR_TEST the test-only window messages must be
    // ignored (config untouched, no UI state change, malformed payloads rejected safely).
    {
        SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", nullptr);
        const std::filesystem::path prodCfgPath = sandbox.dataDir / L"config.json";
        const std::string prodConfig =
            "{\n  \"cookie\": \"MUSIC_U=music-u-editor-real; __csrf=real-csrf\",\n  \"quality\": \"lossless\",\n"
            "  \"font\": \"\",\n  \"zoom\": 100\n}\n";
        WriteTextFile (prodCfgPath, prodConfig);
        const std::string snapBeforeProd = ReadFileBytes (snapshotPath);
        const size_t logBeforeProd = readLog ().size ();

        HWND prodHost = CreateWindowExW (0, L"NetmusicEditorTestHost", L"Netmusic prod gate", WS_OVERLAPPEDWINDOW,
                                         CW_USEDEFAULT, CW_USEDEFAULT, 800, 600, nullptr, nullptr,
                                         GetModuleHandleW (nullptr), nullptr);
        IComponent* prodComp = nullptr;
        if (prodHost)
            factory->createInstance (audioUid, IComponent::iid, reinterpret_cast<void**> (&prodComp));
        IEditController* prodCtrl = nullptr;
        IPlugView* prodView = nullptr;
        if (prodComp)
        {
            prodComp->initialize (nullptr);
            prodComp->queryInterface (IEditController::iid, reinterpret_cast<void**> (&prodCtrl));
            if (prodCtrl)
                prodView = prodCtrl->createView ("editor");
        }
        const bool prodAttached =
            prodHost && prodView && prodView->attached (prodHost, kPlatformTypeHWND) == kResultOk;
        check (prodAttached, "production-gate: editor view attaches without test mode");
        if (prodAttached)
        {
            PumpFor (400);
            ChildInfo prodChildren = CollectChildren (prodHost);
            check (prodChildren.host != nullptr, "production-gate: native UI host window created");
            if (prodChildren.host)
            {
                const LRESULT prodRmA = SendMessageW (prodChildren.host, kRemovedMsgQrTest, 4, 0);
                const LRESULT prodRmB = SendMessageW (prodChildren.host, kRemovedMsgQrTest, 1,
                                                      reinterpret_cast<LPARAM> (L"4aa71c2e-506e-45d6-8251-a93bbaf70277"));
                SendMessageW (prodChildren.host, kMsgZoom, 1, 0);
                SendMessageW (prodChildren.host, kMsgPage, 1, 0);
                const LRESULT prodRmC = SendMessageW (prodChildren.host, kRemovedMsgPreviewTrack, 1, 0);
                const LRESULT prodRmD = SendMessageW (prodChildren.host, kRemovedMsgBeatTest, 1, 0);
                SendMessageW (prodChildren.host, kMsgOpenSettings, 1, 0);
                SendMessageW (prodChildren.host, kMsgSnapshot, 0, 0);
                SendMessageW (prodChildren.host, kMsgWorker, 0, 0); // malformed: null payload
                SendMessageW (prodChildren.host, kMsgQr, 0, 0);     // malformed: null payload
                SendMessageW (prodChildren.host, kMsgWorker, 0, 0x1234); // malformed: bogus pointer
                SendMessageW (prodChildren.host, kMsgQr, 0, 0x1234);     // malformed: bogus pointer
                SendMessageW (prodChildren.host, kMsgFaultTest, 51, 0);  // would throw if not gated
                const LRESULT prodRmE = SendMessageW (prodChildren.host, kRemovedMsgQrStart, 0, 0);
                SendMessageW (prodChildren.host, kMsgMsgStats, 0, 0);
                SendMessageW (prodChildren.host, kMsgDragDeferBegin, 0, 0);
                SendMessageW (prodChildren.host, kMsgPostFailTest, 0, 0);
                SendMessageW (prodChildren.host, kMsgCoverTest, 0, 0);
                SendMessageW (prodChildren.host, kMsgZoomPersist, 1, 0);
                SendMessageW (prodChildren.host, kMsgLayoutMetrics, 0, 0);
                SendMessageW (prodChildren.host, kMsgLayoutRects, 0, 0);
                SendMessageW (prodChildren.host, kMsgDropAnimStats, 0, 0);
                SendMessageW (prodChildren.host, kMsgLinkPlaceholderTest, 0, 0);
                const LRESULT prodT12a = SendMessageW (prodChildren.host, kMsgMainFrameTest, 0, 0);
                const LRESULT prodT12b = SendMessageW (prodChildren.host, kMsgMainCoverSampleTest, 0, 0);
                const LRESULT prodT12c = SendMessageW (prodChildren.host, kMsgRenderFailTest, 2, 0);
                check (prodT12a == 0 && prodT12b == 0 && prodT12c == 0,
                       "production-gate: T12 main-frame/pixel/fail hooks are ignored outside test mode");
                check (prodRmA == 0 && prodRmB == 0 && prodRmC == 0 && prodRmD == 0 && prodRmE == 0,
                       "production-gate: removed preview/beat/QR message IDs return 0 outside test mode");
                check (SendMessageW (prodChildren.host, kMsgProjectStateInfo, 0, 0) == 0,
                       "production-gate: T13 project state info hook returns 0 outside test mode");
                {
                    HWND prodLink = GetDlgItem (prodChildren.host, 101);
                    if (prodLink)
                    {
                        SetActiveWindow (prodHost);
                        SetFocus (prodLink);
                        SetWindowTextW (prodLink, L"abc");
                        SendMessageW (prodLink, EM_SETSEL, 0, 0);
                        BYTE ks[256] {};
                        GetKeyboardState (ks);
                        BYTE savedKs[256];
                        std::memcpy (savedKs, ks, sizeof (ks));
                        ks[VK_CONTROL] = ks[VK_LCONTROL] = 0x80;
                        SetKeyboardState (ks);
                        const LRESULT prodHookR = SendMessageW (prodChildren.host, kMsgHookKeyTest, 'A', 1);
                        SetKeyboardState (savedKs);
                        DWORD ps = 1, pe = 2;
                        SendMessageW (prodLink, EM_GETSEL, reinterpret_cast<WPARAM> (&ps), reinterpret_cast<LPARAM> (&pe));
                        check (prodHookR == 0 && ps == 0 && pe == 0,
                               "production-gate: hook key test hook is ignored outside test mode (non-zero baseline)");
                    }
                }
                SendMessageW (prodChildren.host, kMsgFontTest, 0,
                              reinterpret_cast<LPARAM> (L"Microsoft YaHei"));
                PumpFor (200);
                const std::string prodCfgAfter = ReadFileBytes (prodCfgPath);
                check (prodCfgAfter == prodConfig,
                       "production-gate: test hooks leave config.json untouched (no fake cookie)");
                check (ReadFileBytes (snapshotPath) == snapBeforeProd,
                       "production-gate: snapshot message ignored (no side effects)");
                std::string prodTail;
                {
                    const std::string fullLog = readLog ();
                    if (fullLog.size () > logBeforeProd)
                        prodTail = fullLog.substr (logBeforeProd);
                }
                check (prodTail.find ("event=qr-login") == std::string::npos,
                       "production-gate: QR test hook does not log a login");
                check (prodTail.find ("event=page value=1") == std::string::npos,
                       "production-gate: page hook does not switch pages");
                check (prodTail.find ("event=zoom") == std::string::npos,
                       "production-gate: zoom hook does not change zoom");
                check (prodTail.find ("event=snapshot") == std::string::npos,
                       "production-gate: snapshot hook does not write a snapshot");
                check (prodTail.find ("event=ui-exception") == std::string::npos,
                       "production-gate: fault hook does not throw in UI dispatch");
                check (prodTail.find ("event=post-fail") == std::string::npos,
                       "production-gate: post-fail hook is ignored");
                check (prodTail.find ("event=cover") == std::string::npos,
                       "production-gate: cover hook is ignored");
                check (prodTail.find ("event=layout-metrics") == std::string::npos,
                       "production-gate: layout metrics hook is ignored");
                check (prodTail.find ("event=layout-rects") == std::string::npos,
                       "production-gate: layout rectangles hook is ignored");
                check (prodTail.find ("event=link-placeholder") == std::string::npos,
                       "production-gate: link placeholder hook is ignored");
                check (prodTail.find ("event=main-cover-pixels") == std::string::npos &&
                           prodTail.find ("event=render-fail-test") == std::string::npos &&
                           prodTail.find ("event=main-frame") == std::string::npos,
                       "production-gate: T12 hooks produce no side-effect logs outside test mode");
                check (prodTail.find ("event=project-state-info") == std::string::npos &&
                           prodTail.find ("event=state-restore") == std::string::npos,
                       "production-gate: T13 project state info hook produces no logs outside test mode");
                const size_t prodQLogStart = readLog ().size ();
                check (SendMessageW (prodChildren.host, kMsgQueueBeatResultTest, 0, 0) == 0 &&
                           SendMessageW (prodChildren.host, kMsgMsgStats, 0, 0) == 0,
                       "production-gate: T13 queue-beat-result hook returns 0 and posts nothing outside test mode");
                PumpFor (60);
                const std::string prodQLog = readLog ().substr (prodQLogStart);
                check (prodQLog.find ("event=queue-beat-test") == std::string::npos &&
                           prodQLog.find ("bpm=97.50") == std::string::npos,
                       "production-gate: T13 queue-beat-result hook produces no worker logs outside test mode");
                check (prodTail.find ("event=font-test") == std::string::npos,
                       "production-gate: font test hook is ignored");
                check (SendMessageW (prodChildren.host, kMsgMsgStats, 0, 0) == 0,
                       "production-gate: stats hook reports zero outside test mode");
                ChildInfo prodChildrenAfter = CollectChildren (prodHost);
                check (prodChildrenAfter.visibleCookieEdits == 0,
                       "production-gate: settings drawer did not open");
            }
        }
        if (prodView)
        {
            prodView->removed ();
            prodView->release ();
        }
        if (prodCtrl)
            prodCtrl->release ();
        if (prodComp)
        {
            prodComp->terminate ();
            prodComp->release ();
        }
        if (prodHost)
            DestroyWindow (prodHost);
        std::error_code prodEc;
        std::filesystem::remove (prodCfgPath, prodEc);
        SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", L"1");
    }

    // The real user data (config.json + cache tree) must be byte-identical after the isolated run.
    check (ReadFileBytes (repoRoot / L".runtime" / L"config.json") == sandbox.realConfigBefore,
           "real .runtime/config.json is unchanged by the isolated test run");
    check (CacheFingerprint (repoRoot / L".runtime" / L"cache") == sandbox.realCacheBefore,
           "real .runtime/cache is unchanged by the isolated test run");

    // T09: the models ran from the staged copy (T08 analysis); while the runtime is loaded the
    // process holds onnxruntime.dll open, so an exclusive open must still fail here.
    check (t09CopyOk && ! t09ExclusiveOpen (t09Dll),
           "T09: onnxruntime.dll copy is locked while the plugin runtime is loaded");

    factory->release ();
    exitDll ();
    // T09 acceptance: all views were closed (analysis threads joined) and ExitDll ran the module
    // deinit, which released the OrtEnv and FreeLibrary'd onnxruntime.dll: the copy can now be
    // opened exclusively, moved and deleted.
    check (t09CopyOk && t09ExclusiveOpen (t09Dll),
           "T09: ExitDll unloaded the onnxruntime.dll copy (exclusive open succeeds)");
    if (t09CopyOk)
    {
        const std::filesystem::path t09Moved = t09RuntimeDir / L"onnxruntime-moved.dll";
        std::error_code moveEc;
        std::filesystem::rename (t09Dll, t09Moved, moveEc);
        check (! moveEc && std::filesystem::exists (t09Moved, t09Ec),
               "T09: onnxruntime.dll copy can be moved after ExitDll");
        std::error_code delEc;
        const bool deleted = std::filesystem::remove (t09Moved, delEc);
        check (deleted && ! delEc, "T09: onnxruntime.dll copy can be deleted after ExitDll");
    }
    else
    {
        check (false, "T09: onnxruntime.dll copy can be moved after ExitDll");
        check (false, "T09: onnxruntime.dll copy can be deleted after ExitDll");
    }
    DestroyWindow (hwnd);
    OleUninitialize ();

    if (gFailures == 0)
        std::printf ("[editortest] SUCCESS (native UI)\n");
    else
        std::printf ("[editortest] %d check(s) FAILED\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
