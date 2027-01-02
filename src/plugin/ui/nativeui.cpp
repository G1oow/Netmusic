#include "nativeui.h"

#include "analysis.h"
#include "drag.h"
#include "fetch.h"
#include "http.h"
#include "netease.h"
#include "qrcode.h"
#include "update.h"
#include "runtime.h"
#include "text.h"
#include "projectstate.h"
#include "netmusic_version.h"

#include <objbase.h>
#include <mmsystem.h>
#include <imm.h>
#ifdef DrawText
#undef DrawText
#endif
#include <d2d1.h>
#include <dwrite.h>
#include <dwrite_3.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <exception>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Netmusic {

namespace {

constexpr UINT kMsgWorker = WM_APP + 0x40;
constexpr UINT kMsgOpenSettings = WM_APP + 0x60;
constexpr UINT kMsgSnapshot = WM_APP + 0x62;    // test hook: render a side-effect-free diagnostic PNG snapshot
constexpr UINT kMsgZoom = WM_APP + 0x64;
constexpr UINT kMsgLinkEnter = WM_APP + 0x65;
constexpr UINT kMsgPage = WM_APP + 0x66;      // test hook: wp = page index (0 = parse, 1 = beat)
constexpr UINT kMsgQr = WM_APP + 0x68;        // worker -> UI: QR wake-up (lp = 0) or registered QrMsg* payload
constexpr UINT kMsgFaultTest = WM_APP + 0x6A; // test hook: wp = site*10 + kind (1 std, 2 unknown); site 5 = UI dispatch
constexpr UINT kMsgMsgStats = WM_APP + 0x6C;  // test hook: live posted-message payload count
constexpr UINT kMsgDragDeferBegin = WM_APP + 0x6D; // test hook: simulate an active OLE drag modal loop
constexpr UINT kMsgDragDeferFinish = WM_APP + 0x6E; // test hook: finish the simulated drag and run deferred teardown
constexpr UINT kMsgPostFailTest = WM_APP + 0x6F;   // test hook: force a worker/QR post failure (lp = target HWND, 0 = null)
constexpr UINT kMsgCoverTest = WM_APP + 0x70;      // test hook: start the cover thread (lp = optional URL)
constexpr UINT kMsgCancelTest = WM_APP + 0x71;     // test hook: trigger the cancel button action
constexpr UINT kMsgZoomPersist = WM_APP + 0x72;    // test hook: wp = delta zoom steps, persisted (T04)
constexpr UINT kMsgLayoutMetrics = WM_APP + 0x73;  // test hook: log measured layout metrics (T05)
constexpr UINT kMsgFontTest = WM_APP + 0x74;       // test hook: lp = font family request (logged, ignored: font is fixed)
constexpr UINT kMsgLayoutRects = WM_APP + 0x75;    // test hook: log layout rectangles + beat hint (T10)
constexpr UINT kMsgDropAnimStats = WM_APP + 0x76;  // test hook: drop-stripe timer tick counter (T10)
constexpr UINT kMsgLinkPlaceholderTest = WM_APP + 0x77; // test hook: render link placeholder to memory DC (T11)
constexpr UINT kMsgHookKeyTest = WM_APP + 0x78;     // test hook: invoke thread WH_KEYBOARD decision (T11)
constexpr UINT kMsgMainFrameTest = WM_APP + 0x79;     // test hook: render one main-window target frame (T12)
constexpr UINT kMsgMainCoverSampleTest = WM_APP + 0x7A; // test hook: main-target cover pixel readback (T12)
constexpr UINT kMsgRenderFailTest = WM_APP + 0x7B;     // test hook: simulate non-recreate/recreate EndDraw failure (T12)
constexpr UINT kMsgUpdate = WM_APP + 0x80;             // updater worker -> UI wake-up (payloads live in UpdateContext)
constexpr float kComboClosedHeightDip = 34.f;
constexpr float kComboItemHeightDip = 26.f;
constexpr float kComboDropExtraHeightDip = 280.f;
constexpr int kComboMinVisibleItems = 9;
// Closed ComboBox field geometry (DIP). The GDI owner-draw field (WM_DRAWITEM / WM_PAINT) and the
// Direct2D preview painted while the native control is hidden must use the exact same insets so the
// switch between preview and native never shifts the text or the single chevron.
constexpr float kComboTextInsetDip = 10.f;
constexpr float kComboArrowZoneDip = 26.f;
constexpr float kComboArrowCenterDip = 15.f;
constexpr float kComboArrowHalfDip = 4.f;
constexpr float kComboChevronStrokeDip = 1.3f;
// DirectWrite size of the D2D preview that stands in for a native EDIT/COMBOBOX control (URL box,
// Cookie box, both combos). Empirically tuned against the native GDI rendering of `fontUi`
// (MakeFont 13px cell): 13 DIP reproduces its line pitch (17px) and latin advance (7px), so the
// preview and the native control overlap pixel-for-pixel instead of jumping at the handover.
constexpr float kNativeStandInTextDip = 13.f;
constexpr float kCookieTextInsetDip = 8.f;
constexpr UINT_PTR kTimerDrawer = 1;
constexpr UINT_PTR kTimerProgress = 2;
constexpr UINT_PTR kTimerSync = 3;
constexpr UINT_PTR kTimerDropAnim = 4;
constexpr float kStripePeriodY = 28.f;
// The 16 ms stripe timer advances the phase on every tick, but the main window is invalidated at
// most once per this interval (~25 fps). Each invalidation costs a synchronous EndDraw/Present on
// the host's UI thread (D2D1_PRESENT_OPTIONS_NONE), so repainting at 60 Hz just to scroll stripes
// at 28 px/s (~1.1 DIP per step at 25 fps) starved the host's own frame loop (Issue #24).
constexpr double kStripePaintIntervalSec = 0.04;
// The cover is drawn into a ~112 DIP square (a few hundred px at 150% zoom). A 3000x3000
// cover would otherwise keep 36 MB of decoded pixels alive and build a 36 MB GPU bitmap that is
// minified 20+ times per frame with plain bilinear sampling, so covers whose longer side exceeds
// this are downscaled on the worker thread right after decoding.
constexpr UINT kCoverDecodeMaxSide = 512;
const wchar_t* const kPropName = L"NetmusicNativeUi";
const wchar_t* const kPropComboCtl = L"NetmusicNativeCombo";
const wchar_t* const kLinkPlaceholder = L"粘贴网易云音乐分享链接或整段分享文案";
// Beat page hint: must match docs/frontend-design.md §4.8 verbatim.
const wchar_t* const kBeatHintText =
    L"按钮把 BPM（1 位小数）写入剪贴板：FL Studio 速度显示处双击 → Ctrl+V → 回车。";
constexpr int kIdLink = 101;
constexpr int kIdQuality = 102;
constexpr int kIdCookie = 104;

constexpr UINT kCbSetMinVisible = 0x1701;

template <typename T>
class Com
{
public:
    Com () = default;
    ~Com () { Reset (); }
    Com (const Com&) = delete;
    Com& operator= (const Com&) = delete;

    T* Get () const { return p_; }
    T* operator-> () const { return p_; }
    explicit operator bool () const { return p_ != nullptr; }

    void Reset (T* p = nullptr)
    {
        if (p_)
            p_->Release ();
        p_ = p;
    }
    T** Put ()
    {
        Reset ();
        return &p_;
    }
    T* Detach ()
    {
        T* t = p_;
        p_ = nullptr;
        return t;
    }

private:
    T* p_ = nullptr;
};

class CoInitGuard
{
public:
    explicit CoInitGuard (DWORD model)
    {
        initialized_ = SUCCEEDED (CoInitializeEx (nullptr, model));
    }
    ~CoInitGuard ()
    {
        if (initialized_)
            CoUninitialize ();
    }
    CoInitGuard (const CoInitGuard&) = delete;
    CoInitGuard& operator= (const CoInitGuard&) = delete;

private:
    bool initialized_ = false;
};

D2D1_COLOR_F Hex (unsigned rgb, float alpha = 1.0f)
{
    return D2D1_COLOR_F { ((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, alpha };
}

D2D1_COLOR_F WithAlpha (const D2D1_COLOR_F& c, float alpha)
{
    return D2D1_COLOR_F { c.r, c.g, c.b, c.a * alpha };
}

namespace Pal {
const D2D1_COLOR_F Bg = Hex (0x0C0C0D);
const D2D1_COLOR_F Surface = Hex (0x141416);
const D2D1_COLOR_F Elevated = Hex (0x1B1B1F);
const D2D1_COLOR_F InputWell = Hex (0x09090A);
const D2D1_COLOR_F Border = Hex (0x2A2A2E);
const D2D1_COLOR_F BorderStrong = Hex (0x4A4A52);
const D2D1_COLOR_F TextPrimary = Hex (0xF3F3EF);
const D2D1_COLOR_F TextSecondary = Hex (0xA4A4A0);
const D2D1_COLOR_F TextTertiary = Hex (0x6B6B68);
const D2D1_COLOR_F Accent = Hex (0xE63B2E);
const D2D1_COLOR_F AccentStrong = Hex (0xFF4F42);
const D2D1_COLOR_F AccentMuted = Hex (0xE63B2E, 0.14f);
const D2D1_COLOR_F OnAccent = Hex (0xFFFFFF);
const D2D1_COLOR_F StripeDark = Hex (0x0B0B0C);
const D2D1_COLOR_F StripeLight = Hex (0xECECE7);
const D2D1_COLOR_F Success = Hex (0x34D399);
const D2D1_COLOR_F Warning = Hex (0xF5A623);
const D2D1_COLOR_F Danger = Hex (0xEF4444);
} // namespace Pal

COLORREF ToColorRef (const D2D1_COLOR_F& c)
{
    const auto channel = [] (float v) {
        return static_cast<int> (std::lround (std::clamp (v, 0.f, 1.f) * 255.f));
    };
    return RGB (channel (c.r), channel (c.g), channel (c.b));
}
std::wstring FormatBytes (uint64_t n)
{
    if (n == 0)
        return L"—";
    if (n < 1024)
        return std::to_wstring (n) + L" B";
    double value = static_cast<double> (n);
    const wchar_t* units[] = {L"KB", L"MB", L"GB"};
    const wchar_t* unit = L"B";
    for (int i = 0; i < 3; ++i)
    {
        value /= 1024.0;
        unit = units[i];
        if (value < 1024.0)
            break;
    }
    wchar_t buf[64];
    if (value >= 100.0)
        std::swprintf (buf, 64, L"%.0f %ls", value, unit);
    else
        std::swprintf (buf, 64, L"%.1f %ls", value, unit);
    return std::wstring (buf);
}

std::wstring FormatDuration (int64_t ms)
{
    if (ms <= 0)
        return L"--:--";
    const int64_t total = (ms + 500) / 1000;
    if (total <= 0)
        return L"--:--";
    const int64_t m = total / 60;
    const int64_t s = total % 60;
    wchar_t buf[32];
    std::swprintf (buf, 32, L"%02lld:%02lld", static_cast<long long> (m), static_cast<long long> (s));
    return std::wstring (buf);
}

std::wstring QualityBadge (const Netease::UrlInfo& url)
{
    const std::wstring type = Text::ToLower (url.type);
    if (type == L"flac")
        return L"FLAC";
    if (url.br >= 300000)
        return L"320K MP3";
    if (url.br >= 180000)
        return std::to_wstring ((url.br + 500) / 1000) + L"K MP3";
    if (url.br >= 120000)
        return L"128K MP3";
    if (! type.empty ())
    {
        std::wstring upper = type;
        for (auto& ch : upper)
            if (ch >= L'a' && ch <= L'z')
                ch = static_cast<wchar_t> (ch - L'a' + L'A');
        return upper;
    }
    return L"MP3";
}

std::wstring QualitySettingLabel (const std::wstring& quality)
{
    if (quality == L"lossless")
        return L"无损 FLAC";
    if (quality == L"exhigh")
        return L"320k MP3";
    if (quality == L"standard")
        return L"128k MP3";
    return quality.empty () ? L"默认" : quality;
}

std::wstring StageLabel (const std::wstring& stage)
{
    if (stage == L"parse")
        return L"解析链接";
    if (stage == L"detail")
        return L"获取曲目详情";
    if (stage == L"url")
        return L"获取音频地址";
    if (stage == L"download")
        return L"下载音频";
    return L"处理中…";
}

std::wstring BaseName (const std::wstring& path)
{
    const size_t pos = path.find_last_of (L"\\/");
    return pos == std::wstring::npos ? path : path.substr (pos + 1);
}

UINT QueryWindowDpi (HWND hwnd)
{
    using GetDpiForWindowFn = UINT (WINAPI*) (HWND);
    static GetDpiForWindowFn fn = nullptr;
    static bool tried = false;
    if (! tried)
    {
        tried = true;
        HMODULE user32 = GetModuleHandleW (L"user32.dll");
        if (user32)
            fn = reinterpret_cast<GetDpiForWindowFn> (reinterpret_cast<void*> (GetProcAddress (user32, "GetDpiForWindow")));
    }
    if (fn && hwnd)
    {
        const UINT dpi = fn (hwnd);
        if (dpi >= 48)
            return dpi;
    }
    HDC dc = GetDC (nullptr);
    UINT dpi = 96;
    if (dc)
    {
        const int px = GetDeviceCaps (dc, LOGPIXELSX);
        if (px >= 48)
            dpi = static_cast<UINT> (px);
        ReleaseDC (nullptr, dc);
    }
    return dpi;
}

HMODULE ModuleForCode (const void* address)
{
    HMODULE mod = nullptr;
    GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                        reinterpret_cast<LPCWSTR> (address), &mod);
    return mod;
}

double NowSeconds ()
{
    static const double invFreq = [] () {
        LARGE_INTEGER f {};
        QueryPerformanceFrequency (&f);
        return f.QuadPart > 0 ? 1.0 / static_cast<double> (f.QuadPart) : 0.0;
    } ();
    if (invFreq > 0.0)
    {
        LARGE_INTEGER c {};
        QueryPerformanceCounter (&c);
        return static_cast<double> (c.QuadPart) * invFreq;
    }
    return static_cast<double> (GetTickCount64 ()) / 1000.0;
}

std::wstring ReadClipboardText (HWND owner)
{
    if (! IsClipboardFormatAvailable (CF_UNICODETEXT))
        return {};
    if (! OpenClipboard (owner))
        return {};
    std::wstring out;
    HANDLE hData = GetClipboardData (CF_UNICODETEXT);
    if (hData)
    {
        const wchar_t* ptr = static_cast<const wchar_t*> (GlobalLock (hData));
        if (ptr)
        {
            out.assign (ptr);
            GlobalUnlock (hData);
        }
    }
    CloseClipboard ();
    return out;
}

bool WriteClipboardText (HWND owner, const std::wstring& text)
{
    if (! OpenClipboard (owner))
        return false;
    EmptyClipboard ();
    const size_t bytes = (text.size () + 1) * sizeof (wchar_t);
    bool ok = false;
    HGLOBAL hMem = GlobalAlloc (GMEM_MOVEABLE, bytes);
    if (hMem)
    {
        void* dst = GlobalLock (hMem);
        if (dst)
        {
            std::memcpy (dst, text.c_str (), bytes);
            GlobalUnlock (hMem);
            if (SetClipboardData (CF_UNICODETEXT, hMem))
                ok = true;
            else
                GlobalFree (hMem);
        }
        else
        {
            GlobalFree (hMem);
        }
    }
    CloseClipboard ();
    return ok;
}

std::wstring SanitizeSingleLine (const std::wstring& s)
{
    std::wstring out;
    out.reserve (s.size ());
    bool prevSpace = false;
    for (wchar_t ch : s)
    {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t')
        {
            if (! prevSpace && ! out.empty ())
            {
                out.push_back (L' ');
                prevSpace = true;
            }
        }
        else
        {
            out.push_back (ch);
            prevSpace = (ch == L' ');
        }
    }
    return Text::Trim (out);
}

// --- Direct2D / DirectWrite / WIC -----------------------------------------------------

thread_local ID2D1RenderTarget* gActiveBrushRt = nullptr;
thread_local ID2D1SolidColorBrush* gActiveBrush = nullptr;

// DirectWrite text layouts are immutable and independent of the render target, so cache them
// per thread across frames. Recreating a layout (shaping + line breaking) for every text run
// on every animation frame made the drawer slide re-lay-out / re-rasterize all UI text each tick.
//
// The cache is shared by every plugin instance on the same UI thread, so entries are keyed by the
// instance-owned IDWriteTextFormat pointer and created with the calling instance's own factory
// (T05: no shared global factory pointer). Layouts always use the same unbounded height, so
// Measure and DrawUiText share one entry per (format, width, text); vertical centring and clipping
// are applied at draw time instead of through the layout box.
constexpr float kTextLayoutUnboundedHeight = 10000.f;

struct TextLayoutKey
{
    IDWriteTextFormat* fmt = nullptr;
    std::wstring text;
    int width64 = 0;
    bool operator< (const TextLayoutKey& o) const
    {
        if (fmt != o.fmt)
            return fmt < o.fmt;
        if (width64 != o.width64)
            return width64 < o.width64;
        return text < o.text;
    }
};

thread_local std::map<TextLayoutKey, IDWriteTextLayout*> gTextLayouts;

// Drops the cached layouts built from one instance's formats. Runs before those formats are
// released: a later instance can be handed the same address for a new format, and a stale layout
// under that key would measure/draw with the wrong font.
void ForgetTextLayouts (const std::vector<IDWriteTextFormat*>& fmts)
{
    if (fmts.empty () || gTextLayouts.empty ())
        return;
    for (auto it = gTextLayouts.begin (); it != gTextLayouts.end ();)
    {
        if (std::find (fmts.begin (), fmts.end (), it->first.fmt) != fmts.end ())
        {
            if (it->second)
                it->second->Release ();
            it = gTextLayouts.erase (it);
        }
        else
        {
            ++it;
        }
    }
}

// Frees a batch of cached layouts instead of emptying the whole cache. Clearing all 512 entries
// forced the very next frame to re-run CreateTextLayout (shaping + line breaking) for every text
// run on screen, a periodic hitch on the host UI thread; evicting a quarter keeps the rest warm.
// Callers only use a returned layout for the duration of one Draw/Measure call, so evicting a
// partial batch of map entries never frees a layout that is still being read.
void EvictSomeTextLayouts (size_t count)
{
    while (count > 0 && ! gTextLayouts.empty ())
    {
        auto it = gTextLayouts.begin ();
        if (it->second)
            it->second->Release ();
        gTextLayouts.erase (it);
        --count;
    }
}

// factory: the calling instance's own IDWriteFactory (never a thread-global, T05).
IDWriteTextLayout* AcquireTextLayout (IDWriteFactory* factory, IDWriteTextFormat* fmt, const std::wstring& text,
                                      float maxWidth)
{
    if (! factory || ! fmt || text.empty () || maxWidth <= 0.f)
        return nullptr;
    TextLayoutKey key;
    key.fmt = fmt;
    key.width64 = std::max (1, static_cast<int> (std::lround (maxWidth * 64.f)));
    key.text = text;
    auto it = gTextLayouts.find (key);
    if (it != gTextLayouts.end ())
        return it->second;
    if (gTextLayouts.size () >= 512)
        EvictSomeTextLayouts (128);
    IDWriteTextLayout* layout = nullptr;
    if (FAILED (factory->CreateTextLayout (text.c_str (), static_cast<UINT32> (text.size ()), fmt,
                                           static_cast<float> (key.width64) / 64.f, kTextLayoutUnboundedHeight,
                                           &layout)) ||
        ! layout)
        return nullptr;
    gTextLayouts.emplace (std::move (key), layout);
    return layout;
}

class ScopedSolidBrush
{
public:
    ScopedSolidBrush (ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush)
        : prevRt_ (gActiveBrushRt), prevBrush_ (gActiveBrush)
    {
        gActiveBrushRt = rt;
        gActiveBrush = brush;
    }
    ~ScopedSolidBrush ()
    {
        gActiveBrushRt = prevRt_;
        gActiveBrush = prevBrush_;
    }
    ScopedSolidBrush (const ScopedSolidBrush&) = delete;
    ScopedSolidBrush& operator= (const ScopedSolidBrush&) = delete;

private:
    ID2D1RenderTarget* prevRt_;
    ID2D1SolidColorBrush* prevBrush_;
};

ID2D1SolidColorBrush* AcquireBrush (ID2D1RenderTarget* rt, const D2D1_COLOR_F& c, Com<ID2D1SolidColorBrush>& fallback)
{
    if (gActiveBrush && gActiveBrushRt == rt)
    {
        gActiveBrush->SetColor (c);
        return gActiveBrush;
    }
    if (FAILED (rt->CreateSolidColorBrush (c, fallback.Put ())) || ! fallback)
        return nullptr;
    return fallback.Get ();
}

void FillRect (ID2D1RenderTarget* rt, const D2D1_RECT_F& r, const D2D1_COLOR_F& c)
{
    if (! rt || r.right <= r.left || r.bottom <= r.top)
        return;
    Com<ID2D1SolidColorBrush> fallback;
    ID2D1SolidColorBrush* brush = AcquireBrush (rt, c, fallback);
    if (! brush)
        return;
    rt->FillRectangle (&r, brush);
}

void FillRound (ID2D1RenderTarget* rt, const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c)
{
    if (! rt || r.right <= r.left || r.bottom <= r.top)
        return;
    if (radius <= 0.1f)
    {
        FillRect (rt, r, c);
        return;
    }
    Com<ID2D1SolidColorBrush> fallback;
    ID2D1SolidColorBrush* brush = AcquireBrush (rt, c, fallback);
    if (! brush)
        return;
    const D2D1_ROUNDED_RECT rr {r, radius, radius};
    rt->FillRoundedRectangle (&rr, brush);
}

void StrokeRect (ID2D1RenderTarget* rt, const D2D1_RECT_F& r, const D2D1_COLOR_F& c, float strokeWidth = 1.0f,
                 ID2D1StrokeStyle* style = nullptr)
{
    if (! rt || r.right <= r.left || r.bottom <= r.top)
        return;
    Com<ID2D1SolidColorBrush> fallback;
    ID2D1SolidColorBrush* brush = AcquireBrush (rt, c, fallback);
    if (! brush)
        return;
    const float half = strokeWidth * 0.5f;
    const D2D1_RECT_F inset {r.left + half, r.top + half, r.right - half, r.bottom - half};
    if (inset.right <= inset.left || inset.bottom <= inset.top)
        return;
    rt->DrawRectangle (&inset, brush, strokeWidth, style);
}

void StrokeRound (ID2D1RenderTarget* rt, const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c,
                  float strokeWidth = 1.0f, ID2D1StrokeStyle* style = nullptr)
{
    if (! rt || r.right <= r.left || r.bottom <= r.top)
        return;
    if (radius <= 0.1f)
    {
        StrokeRect (rt, r, c, strokeWidth, style);
        return;
    }
    Com<ID2D1SolidColorBrush> fallback;
    ID2D1SolidColorBrush* brush = AcquireBrush (rt, c, fallback);
    if (! brush)
        return;
    const float half = strokeWidth * 0.5f;
    const D2D1_RECT_F inset {r.left + half, r.top + half, r.right - half, r.bottom - half};
    if (inset.right <= inset.left || inset.bottom <= inset.top)
        return;
    const D2D1_ROUNDED_RECT rr {inset, radius, radius};
    rt->DrawRoundedRectangle (&rr, brush, strokeWidth, style);
}

void DrawCornerTicks (ID2D1RenderTarget* rt, const D2D1_RECT_F& r, float len, const D2D1_COLOR_F& c,
                      float strokeWidth = 1.0f)
{
    if (! rt || r.right - r.left < len * 2.f || r.bottom - r.top < len * 2.f)
        return;
    Com<ID2D1SolidColorBrush> fallback;
    ID2D1SolidColorBrush* brush = AcquireBrush (rt, c, fallback);
    if (! brush)
        return;
    const float h = strokeWidth * 0.5f;
    const float l = r.left + h;
    const float t = r.top + h;
    const float ri = r.right - h;
    const float b = r.bottom - h;
    rt->DrawLine (D2D1_POINT_2F {l, t + len}, D2D1_POINT_2F {l, t}, brush, strokeWidth);
    rt->DrawLine (D2D1_POINT_2F {l, t}, D2D1_POINT_2F {l + len, t}, brush, strokeWidth);
    rt->DrawLine (D2D1_POINT_2F {ri - len, t}, D2D1_POINT_2F {ri, t}, brush, strokeWidth);
    rt->DrawLine (D2D1_POINT_2F {ri, t}, D2D1_POINT_2F {ri, t + len}, brush, strokeWidth);
    rt->DrawLine (D2D1_POINT_2F {l, b - len}, D2D1_POINT_2F {l, b}, brush, strokeWidth);
    rt->DrawLine (D2D1_POINT_2F {l, b}, D2D1_POINT_2F {l + len, b}, brush, strokeWidth);
    rt->DrawLine (D2D1_POINT_2F {ri - len, b}, D2D1_POINT_2F {ri, b}, brush, strokeWidth);
    rt->DrawLine (D2D1_POINT_2F {ri, b}, D2D1_POINT_2F {ri, b - len}, brush, strokeWidth);
}

void DrawDiagonalStripes (ID2D1RenderTarget* rt, const D2D1_RECT_F& r, float phaseY, float periodY,
                          const D2D1_COLOR_F& darkColor, const D2D1_COLOR_F& lightColor)
{
    if (! rt || r.right <= r.left || r.bottom <= r.top || periodY < 4.f)
        return;
    rt->PushAxisAlignedClip (&r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    FillRect (rt, r, darkColor);
    Com<ID2D1SolidColorBrush> fallback;
    ID2D1SolidColorBrush* lightBrush = AcquireBrush (rt, lightColor, fallback);
    if (lightBrush)
    {
        const float w = r.right - r.left;
        const float h = r.bottom - r.top;
        float off = std::fmod (phaseY, periodY);
        if (off < 0.f)
            off += periodY;
        // 45-degree "\" stripes: y - (x - left) = top + c; increasing off scrolls smoothly top-to-bottom.
        const float strokeW = periodY * 0.5f * 0.70710678f;
        const int minK = -static_cast<int> (std::ceil (w / periodY)) - 2;
        const int maxK = static_cast<int> (std::ceil (h / periodY)) + 2;
        const float pad = periodY;
        for (int k = minK; k <= maxK; ++k)
        {
            const float c = static_cast<float> (k) * periodY + off;
            const D2D1_POINT_2F p0 {r.left - pad, r.top + c - pad};
            const D2D1_POINT_2F p1 {r.right + pad, r.top + c + w + pad};
            rt->DrawLine (p0, p1, lightBrush, strokeW);
        }
    }
    rt->PopAxisAlignedClip ();
}

void FillEllipse (ID2D1RenderTarget* rt, float cx, float cy, float rx, float ry, const D2D1_COLOR_F& c)
{
    if (! rt || rx <= 0.f || ry <= 0.f)
        return;
    Com<ID2D1SolidColorBrush> fallback;
    ID2D1SolidColorBrush* brush = AcquireBrush (rt, c, fallback);
    if (! brush)
        return;
    const D2D1_ELLIPSE e {D2D1_POINT_2F {cx, cy}, rx, ry};
    rt->FillEllipse (&e, brush);
}

class UiGraphics;

// Resolves the calling instance's own DirectWrite factory through gfx (T05); the definition
// follows the UiGraphics class below.
IDWriteTextLayout* AcquireUiTextLayout (UiGraphics& gfx, IDWriteTextFormat* fmt, const std::wstring& text,
                                        float maxWidth);

void DrawUiText (UiGraphics& gfx, ID2D1RenderTarget* rt, const std::wstring& text, const D2D1_RECT_F& r,
                 IDWriteTextFormat* fmt, const D2D1_COLOR_F& c)
{
    if (! rt || ! fmt || text.empty () || r.right <= r.left || r.bottom <= r.top)
        return;
    Com<ID2D1SolidColorBrush> fallback;
    ID2D1SolidColorBrush* brush = AcquireBrush (rt, c, fallback);
    if (! brush)
        return;
    if (IDWriteTextLayout* layout = AcquireUiTextLayout (gfx, fmt, text, r.right - r.left))
    {
        // The cached layout is unbounded in height (shared with Measure) and DirectWrite centres a
        // centre-aligned paragraph inside that layout box, so shift the box up to centre it on the
        // target rect instead; the clip rect replaces the old layout-box clipping.
        float y = r.top;
        if (fmt->GetParagraphAlignment () == DWRITE_PARAGRAPH_ALIGNMENT_CENTER)
            y += (r.bottom - r.top - kTextLayoutUnboundedHeight) * 0.5f;
        rt->PushAxisAlignedClip (r, D2D1_ANTIALIAS_MODE_ALIASED);
        rt->DrawTextLayout (D2D1_POINT_2F {r.left, y}, layout, brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
        rt->PopAxisAlignedClip ();
        return;
    }
    rt->DrawText (text.c_str (), static_cast<UINT32> (text.size ()), fmt, &r, brush,
                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

ID2D1Bitmap* CreateBitmapFromPixels (ID2D1RenderTarget* rt, const std::vector<uint32_t>& pixels, int w, int h)
{
    if (! rt || pixels.empty () || w <= 0 || h <= 0)
        return nullptr;
    D2D1_BITMAP_PROPERTIES props {};
    props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    props.dpiX = 96.f;
    props.dpiY = 96.f;
    ID2D1Bitmap* bmp = nullptr;
    const D2D1_SIZE_U size {static_cast<UINT32> (w), static_cast<UINT32> (h)};
    if (FAILED (rt->CreateBitmap (size, pixels.data (), static_cast<UINT32> (w * 4), &props, &bmp)))
        return nullptr;
    return bmp;
}

bool DecodeImageBytes (const std::string& bytes, std::vector<uint32_t>& pixels, int& outW, int& outH)
{
    if (bytes.empty ())
        return false;
    CoInitGuard co (COINIT_MULTITHREADED);
    Com<IWICImagingFactory> wic;
    Com<IWICStream> stream;
    Com<IWICBitmapDecoder> decoder;
    Com<IWICBitmapFrameDecode> frame;
    Com<IWICBitmapScaler> scaler;
    Com<IWICFormatConverter> converter;
    bool ok = false;
    do
    {
        if (FAILED (CoCreateInstance (CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      __uuidof (IWICImagingFactory), reinterpret_cast<void**> (wic.Put ()))) ||
            ! wic)
            break;
        if (FAILED (wic->CreateStream (stream.Put ())) || ! stream)
            break;
        if (FAILED (stream->InitializeFromMemory (reinterpret_cast<BYTE*> (const_cast<char*> (bytes.data ())),
                                                  static_cast<DWORD> (bytes.size ()))))
            break;
        if (FAILED (wic->CreateDecoderFromStream (stream.Get (), nullptr, WICDecodeMetadataCacheOnLoad, decoder.Put ())) ||
            ! decoder)
            break;
        if (FAILED (decoder->GetFrame (0, frame.Put ())) || ! frame)
            break;
        UINT sw = 0, sh = 0;
        if (FAILED (frame->GetSize (&sw, &sh)) || sw == 0 || sh == 0)
            break;
        IWICBitmapSource* source = frame.Get ();
        const UINT maxSide = std::max (sw, sh);
        // Only oversized covers are resampled here; anything up to kCoverDecodeMaxSide keeps its
        // exact original pixels (T12 asserts exact 200x100 / 100x200 colour blocks).
        if (maxSide > kCoverDecodeMaxSide)
        {
            const double ratio = static_cast<double> (kCoverDecodeMaxSide) / static_cast<double> (maxSide);
            const UINT tw = static_cast<UINT> (std::max<long> (1, std::lround (sw * ratio)));
            const UINT th = static_cast<UINT> (std::max<long> (1, std::lround (sh * ratio)));
            if (FAILED (wic->CreateBitmapScaler (scaler.Put ())) || ! scaler)
                break;
            if (FAILED (scaler->Initialize (frame.Get (), tw, th, WICBitmapInterpolationModeFant)))
                break;
            source = scaler.Get ();
        }
        if (FAILED (wic->CreateFormatConverter (converter.Put ())) || ! converter)
            break;
        if (FAILED (converter->Initialize (source, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                           0.0, WICBitmapPaletteTypeCustom)))
            break;
        UINT w = 0, h = 0;
        if (FAILED (converter->GetSize (&w, &h)) || w == 0 || h == 0 || w > 4096 || h > 4096 ||
            static_cast<uint64_t> (w) * h > 16ull * 1024ull * 1024ull)
            break;
        pixels.resize (static_cast<size_t> (w) * h);
        if (FAILED (converter->CopyPixels (nullptr, w * 4, static_cast<UINT> (pixels.size () * 4),
                                           reinterpret_cast<BYTE*> (pixels.data ()))))
        {
            pixels.clear ();
            break;
        }
        outW = static_cast<int> (w);
        outH = static_cast<int> (h);
        ok = true;
    } while (false);
    return ok;
}

bool WritePngSnapshot (const std::wstring& path, UINT pxW, UINT pxH, UINT dpi, IWICImagingFactory* wic,
                       ID2D1Factory* d2d, const std::function<void (ID2D1RenderTarget*)>& draw)
{
    if (! wic || ! d2d || pxW == 0 || pxH == 0)
        return false;
    IWICBitmap* bmp = nullptr;
    ID2D1RenderTarget* rt = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    bool ok = false;
    do
    {
        if (FAILED (wic->CreateBitmap (pxW, pxH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp)) || ! bmp)
            break;
        D2D1_RENDER_TARGET_PROPERTIES props {};
        props.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
        props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        props.dpiX = static_cast<float> (dpi);
        props.dpiY = static_cast<float> (dpi);
        props.usage = D2D1_RENDER_TARGET_USAGE_NONE;
        props.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;
        if (FAILED (d2d->CreateWicBitmapRenderTarget (bmp, &props, &rt)) || ! rt)
            break;
        rt->BeginDraw ();
        draw (rt);
        if (FAILED (rt->EndDraw ()))
            break;
        if (FAILED (wic->CreateStream (&stream)) || ! stream)
            break;
        if (FAILED (stream->InitializeFromFilename (path.c_str (), GENERIC_WRITE)))
            break;
        if (FAILED (wic->CreateEncoder (GUID_ContainerFormatPng, nullptr, &encoder)) || ! encoder)
            break;
        if (FAILED (encoder->Initialize (stream, WICBitmapEncoderNoCache)))
            break;
        if (FAILED (encoder->CreateNewFrame (&frame, nullptr)) || ! frame)
            break;
        if (FAILED (frame->Initialize (nullptr)))
            break;
        if (FAILED (frame->SetSize (pxW, pxH)))
            break;
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppPBGRA;
        if (FAILED (frame->SetPixelFormat (&format)))
            break;
        if (FAILED (frame->WriteSource (bmp, nullptr)))
            break;
        if (FAILED (frame->Commit ()))
            break;
        if (FAILED (encoder->Commit ()))
            break;
        ok = true;
    } while (false);
    if (frame)
        frame->Release ();
    if (encoder)
        encoder->Release ();
    if (stream)
        stream->Release ();
    if (rt)
        rt->Release ();
    if (bmp)
        bmp->Release ();
    return ok;
}
// --- Embedded MiSans Bold (PE resource RT_RCDATA type 10, id 101) ------------------------
// The face ships inside the plugin binary (the build embeds .toolchain/fonts/MiSans-Bold.ttf).
// Both the GDI child controls (HFONT) and the Direct2D text pipeline read the same mapped image
// bytes, which stay valid for the lifetime of the module (never FreeResource).

constexpr WORD kEmbeddedFontResourceType = 10;
constexpr int kEmbeddedFontResourceId = 101;
constexpr wchar_t kUnifiedFontFamily[] = L"MiSans";
constexpr int kUnifiedFontWeight = 700; // MiSans-Bold is the only embedded face

struct EmbeddedFontResource
{
    const void* data = nullptr;
    size_t size = 0;
};

EmbeddedFontResource EmbeddedFontResourceForModule ()
{
    static const EmbeddedFontResource res = [] () {
        EmbeddedFontResource out;
        const HMODULE mod = ModuleForCode (reinterpret_cast<const void*> (&ModuleForCode));
        if (! mod)
            return out;
        const HRSRC rs = FindResourceW (mod, MAKEINTRESOURCEW (kEmbeddedFontResourceId),
                                        MAKEINTRESOURCEW (kEmbeddedFontResourceType));
        if (! rs)
            return out;
        const HGLOBAL loaded = LoadResource (mod, rs);
        if (! loaded)
            return out;
        const void* data = LockResource (loaded);
        const DWORD size = SizeofResource (mod, rs);
        if (! data || size == 0)
            return out;
        out.data = data;
        out.size = static_cast<size_t> (size);
        return out;
    } ();
    return res;
}

// Process-wide GDI registration (AddFontMemResourceEx once). Must run before any HFONT is
// created; the returned handle is intentionally kept for the process lifetime (never removed).
bool EnsureGdiEmbeddedFont (const std::function<void (const std::wstring&)>& log)
{
    static bool done = false;
    static bool ok = false;
    if (done)
        return ok;
    done = true;
    const EmbeddedFontResource font = EmbeddedFontResourceForModule ();
    if (! font.data || font.size == 0)
    {
        if (log)
            log (L"event=font-embed ok=0 reason=resource-missing");
        return false;
    }
    DWORD faceCount = 0;
    const HANDLE handle = AddFontMemResourceEx (const_cast<void*> (font.data),
                                                static_cast<DWORD> (font.size), nullptr, &faceCount);
    ok = handle != nullptr && faceCount > 0;
    if (log)
        log (std::wstring (L"event=font-embed ok=") + (ok ? L"1" : L"0") + L" bytes=" +
             std::to_wstring (font.size) + L" faces=" + std::to_wstring (faceCount));
    return ok;
}

class UiGraphics
{
public:
    bool Init ()
    {
        if (FAILED (D2D1CreateFactory (D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof (ID2D1Factory), nullptr,
                                       reinterpret_cast<void**> (&d2d_))) ||
            ! d2d_)
            return false;
        if (FAILED (DWriteCreateFactory (DWRITE_FACTORY_TYPE_SHARED, __uuidof (IDWriteFactory5),
                                         reinterpret_cast<IUnknown**> (&dwrite_))) ||
            ! dwrite_)
            return false;
        if (FAILED (CoCreateInstance (CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      __uuidof (IWICImagingFactory), reinterpret_cast<void**> (&wic_))) ||
            ! wic_)
            return false;
        InitFontCollection ();
        return true;
    }

    void Shutdown ()
    {
        ReleaseTarget ();
        ClearFormats ();
        fontCollection_.Reset ();
        fontSet_.Reset ();
        fontFile_.Reset ();
        if (fontLoader_ && dwrite_)
            dwrite_->UnregisterFontFileLoader (fontLoader_.Get ());
        fontLoader_.Reset ();
        if (dwrite_)
        {
            dwrite_->Release ();
            dwrite_ = nullptr;
        }
        if (d2d_)
        {
            d2d_->Release ();
            d2d_ = nullptr;
        }
        if (wic_)
        {
            wic_->Release ();
            wic_ = nullptr;
        }
    }

    ID2D1Factory* Factory () const { return d2d_; }
    IWICImagingFactory* Wic () const { return wic_; }

    void ClearFormats ()
    {
        // Drop this instance's cached layouts before releasing the formats they were built from,
        // so the thread-shared cache never keeps a stale key (T05).
        std::vector<IDWriteTextFormat*> fmts;
        fmts.reserve (formats_.size ());
        for (const auto& kv : formats_)
            fmts.push_back (kv.second);
        ForgetTextLayouts (fmts);
        for (auto& kv : formats_)
            if (kv.second)
                kv.second->Release ();
        formats_.clear ();
    }

    // Text layout and measurement always go through this instance's own IDWriteFactory (T05).
    IDWriteTextLayout* AcquireLayout (IDWriteTextFormat* fmt, const std::wstring& text, float maxWidth)
    {
        return AcquireTextLayout (dwrite_, fmt, text, maxWidth);
    }

    void SetLogger (std::function<void (const std::wstring&)> logger) { logger_ = std::move (logger); }

    // flags: 1 wrap, 2 ellipsis, 4 alignCenter, 8 valignCenter, 16 alignTrailing, 32 mono (kept for
    // call-site compatibility; every run now uses the embedded MiSans Bold face and weight).
    IDWriteTextFormat* Format (float sizeDip, int /*weight*/, int flags)
    {
        const FmtKey key {static_cast<int> (std::lround (sizeDip * 10.f)), kUnifiedFontWeight, flags};
        auto it = formats_.find (key);
        if (it != formats_.end ())
            return it->second;
        if (! dwrite_)
            return nullptr;
        IDWriteTextFormat* fmt = nullptr;
        if (FAILED (dwrite_->CreateTextFormat (kUnifiedFontFamily, fontCollection_.Get (),
                                               static_cast<DWRITE_FONT_WEIGHT> (kUnifiedFontWeight),
                                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sizeDip,
                                               L"zh-CN", &fmt)) ||
            ! fmt)
            return nullptr;
        if (flags & 4)
            fmt->SetTextAlignment (DWRITE_TEXT_ALIGNMENT_CENTER);
        else if (flags & 16)
            fmt->SetTextAlignment (DWRITE_TEXT_ALIGNMENT_TRAILING);
        if (flags & 8)
            fmt->SetParagraphAlignment (DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping ((flags & 1) ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (flags & 2)
        {
            IDWriteInlineObject* sign = nullptr;
            if (SUCCEEDED (dwrite_->CreateEllipsisTrimmingSign (fmt, &sign)) && sign)
            {
                DWRITE_TRIMMING trimming {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming (&trimming, sign);
                sign->Release ();
            }
        }
        formats_[key] = fmt;
        return fmt;
    }

    D2D1_SIZE_F Measure (const std::wstring& text, IDWriteTextFormat* fmt, float maxWidth)
    {
        if (text.empty ())
            return D2D1_SIZE_F {0.f, 0.f};
        if (maxWidth < 1.f)
            maxWidth = 1.f;
        IDWriteTextLayout* layout = AcquireLayout (fmt, text, maxWidth);
        if (! layout)
        {
            // Never collapse to a silent {0,0}: callers derive heights and positions from Measure,
            // so a zero result stacks the following rows on top of each other (T05). Fall back to
            // an em-size estimate and log the fallback once per instance.
            if (! measureFallbackLogged_)
            {
                measureFallbackLogged_ = true;
                if (logger_)
                    logger_ (L"event=measure-fallback");
            }
            return EstimateTextSize (text, fmt, maxWidth);
        }
        DWRITE_TEXT_METRICS m {};
        layout->GetMetrics (&m);
        D2D1_SIZE_F s {m.widthIncludingTrailingWhitespace, m.height};
        if (s.width <= 0.f)
            s.width = m.width;
        if (s.height <= 0.f)
            s.height = (fmt ? fmt->GetFontSize () : 12.f) * 1.35f;
        return s;
    }

    D2D1_SIZE_F EstimateTextSize (const std::wstring& text, IDWriteTextFormat* fmt, float maxWidth) const
    {
        // After Shutdown the factory (and the formats it owned) are gone: never touch fmt then.
        const bool haveFmt = dwrite_ != nullptr && fmt != nullptr;
        const float em = haveFmt && fmt->GetFontSize () > 0.f ? fmt->GetFontSize () : 12.f;
        float lineW = 0.f;
        for (wchar_t ch : text)
            lineW += ch >= 0x2E80 ? em : em * 0.55f; // CJK / fullwidth glyphs are ~1 em wide
        const bool wraps = ! haveFmt || fmt->GetWordWrapping () != DWRITE_WORD_WRAPPING_NO_WRAP;
        float width = lineW;
        float lines = 1.f;
        if (wraps && lineW > maxWidth)
        {
            lines = std::ceil (lineW / maxWidth);
            width = maxWidth;
        }
        return D2D1_SIZE_F {width, lines * em * 1.35f};
    }

    bool EnsureHwndTarget (HWND hwnd, UINT pxW, UINT pxH, float dpi)
    {
        if (! d2d_ || ! hwnd || pxW == 0 || pxH == 0)
            return false;
        if (! rt_)
        {
            D2D1_RENDER_TARGET_PROPERTIES props {};
            props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
            props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
            props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
            props.dpiX = dpi;
            props.dpiY = dpi;
            props.usage = Runtime::TestMode () ? D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE : D2D1_RENDER_TARGET_USAGE_NONE;
            props.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;
            D2D1_HWND_RENDER_TARGET_PROPERTIES hp {};
            hp.hwnd = hwnd;
            hp.pixelSize.width = pxW;
            hp.pixelSize.height = pxH;
            hp.presentOptions = D2D1_PRESENT_OPTIONS_NONE;
            if (FAILED (d2d_->CreateHwndRenderTarget (&props, &hp, &rt_)) || ! rt_)
            {
                rt_ = nullptr;
                return false;
            }
            dpi_ = dpi;
            rt_->CreateSolidColorBrush (Pal::Bg, solidBrush_.Put ());
            return true;
        }
        if (dpi_ != dpi)
        {
            rt_->SetDpi (dpi, dpi);
            dpi_ = dpi;
        }
        const D2D1_SIZE_U cur = rt_->GetPixelSize ();
        if (cur.width != pxW || cur.height != pxH)
        {
            const D2D1_SIZE_U size {pxW, pxH};
            rt_->Resize (&size);
        }
        if (! solidBrush_)
            rt_->CreateSolidColorBrush (Pal::Bg, solidBrush_.Put ());
        return true;
    }

    void ReleaseTarget ()
    {
        solidBrush_.Reset ();
        if (rt_)
        {
            rt_->Release ();
            rt_ = nullptr;
        }
        dpi_ = 0.f;
    }

    ID2D1RenderTarget* Target () const { return rt_; }
    ID2D1SolidColorBrush* SolidBrush () const { return solidBrush_.Get (); }
    const std::wstring& ResolvedFamily () const
    {
        static const std::wstring kFamily = kUnifiedFontFamily;
        return kFamily;
    }
    int ResolvedWeight () const { return kUnifiedFontWeight; }

private:
    // Builds fontCollection_ from the embedded MiSans Bold image resource through an in-memory
    // DirectWrite font file loader (loader registered on this instance's shared factory). On any
    // failure the member stays null and Format() falls back to the system collection, so text still
    // renders with the system fallback face instead of failing.
    void InitFontCollection ()
    {
        fontCollection_.Reset ();
        fontSet_.Reset ();
        fontFile_.Reset ();
        fontLoader_.Reset ();
        if (! dwrite_)
            return;
        const EmbeddedFontResource font = EmbeddedFontResourceForModule ();
        if (! font.data || font.size == 0)
        {
            if (logger_)
                logger_ (L"event=font-collection ok=0 reason=resource-missing");
            return;
        }
        Com<IDWriteInMemoryFontFileLoader> loader;
        Com<IDWriteFontFile> file;
        Com<IDWriteFontSetBuilder1> builder;
        Com<IDWriteFontSet> set;
        Com<IDWriteFontCollection1> collection;
        HRESULT hr = dwrite_->CreateInMemoryFontFileLoader (loader.Put ());
        if (SUCCEEDED (hr) && ! loader)
            hr = E_FAIL;
        if (SUCCEEDED (hr))
            hr = dwrite_->RegisterFontFileLoader (loader.Get ());
        if (SUCCEEDED (hr))
            hr = loader->CreateInMemoryFontFileReference (dwrite_, font.data,
                                                          static_cast<UINT32> (font.size), nullptr,
                                                          file.Put ());
        if (SUCCEEDED (hr) && ! file)
            hr = E_FAIL;
        if (SUCCEEDED (hr))
            hr = dwrite_->CreateFontSetBuilder (builder.Put ());
        if (SUCCEEDED (hr) && ! builder)
            hr = E_FAIL;
        if (SUCCEEDED (hr))
            hr = builder->AddFontFile (file.Get ());
        if (SUCCEEDED (hr))
            hr = builder->CreateFontSet (set.Put ());
        if (SUCCEEDED (hr) && ! set)
            hr = E_FAIL;
        if (SUCCEEDED (hr))
            hr = dwrite_->CreateFontCollectionFromFontSet (set.Get (), collection.Put ());
        if (SUCCEEDED (hr) && ! collection)
            hr = E_FAIL;
        BOOL exists = FALSE;
        UINT32 familyIndex = 0;
        if (SUCCEEDED (hr))
            hr = collection->FindFamilyName (L"MiSans", &familyIndex, &exists);
        if (SUCCEEDED (hr) && exists)
        {
            fontLoader_.Reset (loader.Detach ());
            fontFile_.Reset (file.Detach ());
            fontSet_.Reset (set.Detach ());
            fontCollection_.Reset (collection.Detach ());
            if (logger_)
                logger_ (L"event=font-collection ok=1 family=MiSans bytes=" +
                         std::to_wstring (font.size));
            return;
        }
        if (loader)
            dwrite_->UnregisterFontFileLoader (loader.Get ());
        if (logger_)
        {
            wchar_t buf[80] {};
            std::swprintf (buf, 80, L"event=font-collection ok=0 hr=0x%08lX found=%d",
                           static_cast<unsigned long> (hr), exists ? 1 : 0);
            logger_ (buf);
        }
    }
    struct FmtKey
    {
        int size10;
        int weight;
        int flags;
        bool operator< (const FmtKey& o) const
        {
            if (size10 != o.size10)
                return size10 < o.size10;
            if (weight != o.weight)
                return weight < o.weight;
            return flags < o.flags;
        }
    };

    std::function<void (const std::wstring&)> logger_;
    bool measureFallbackLogged_ = false;
    ID2D1Factory* d2d_ = nullptr;
    IDWriteFactory5* dwrite_ = nullptr;
    IWICImagingFactory* wic_ = nullptr;
    ID2D1HwndRenderTarget* rt_ = nullptr;
    float dpi_ = 0.f;
    Com<ID2D1SolidColorBrush> solidBrush_;
    // Embedded MiSans Bold: in-memory font file loader registered on the shared factory plus the
    // custom collection built from it (released in Shutdown in reverse creation order).
    Com<IDWriteInMemoryFontFileLoader> fontLoader_;
    Com<IDWriteFontFile> fontFile_;
    Com<IDWriteFontSet> fontSet_;
    Com<IDWriteFontCollection> fontCollection_;
    std::map<FmtKey, IDWriteTextFormat*> formats_;
};

IDWriteTextLayout* AcquireUiTextLayout (UiGraphics& gfx, IDWriteTextFormat* fmt, const std::wstring& text,
                                        float maxWidth)
{
    return gfx.AcquireLayout (fmt, text, maxWidth);
}

// Shared closed-ComboBox face painter: the D2D drawer preview (painted while the native control is
// hidden during the drawer slide/scroll) and the native owner-draw field (WM_PAINT /
// WM_PRINTCLIENT / WM_DRAWITEM itemID == -1, rendered through an ID2D1DCRenderTarget) both call
// this with local DIP coordinates and the identical MiSans Bold format, so the handover to the
// native control shows no glyph-size or ink jump.
void DrawComboFace (ID2D1RenderTarget* rt, UiGraphics& gfx, const D2D1_RECT_F& rectDip,
                    const std::wstring& text, bool focused)
{
    if (! rt || rectDip.right <= rectDip.left || rectDip.bottom <= rectDip.top)
        return;
    FillRect (rt, rectDip, Hex (0x18181B));
    StrokeRect (rt, rectDip, focused ? Pal::Accent : Pal::Border, 1.f);
    DrawUiText (gfx, rt, text,
                D2D1_RECT_F {rectDip.left + kComboTextInsetDip, rectDip.top,
                             rectDip.right - kComboArrowZoneDip, rectDip.bottom},
                gfx.Format (kNativeStandInTextDip, kUnifiedFontWeight, 2 | 8), Pal::TextPrimary);
    const float cy = (rectDip.top + rectDip.bottom) * 0.5f;
    const float cx = rectDip.right - kComboArrowCenterDip;
    const float s = kComboArrowHalfDip;
    Com<ID2D1SolidColorBrush> chevronFallback;
    if (ID2D1SolidColorBrush* chevron =
            AcquireBrush (rt, focused ? Pal::Accent : Pal::TextSecondary, chevronFallback))
    {
        const D2D1_POINT_2F a {cx - s, cy - s * 0.5f};
        const D2D1_POINT_2F b {cx, cy + s};
        const D2D1_POINT_2F c {cx + s, cy - s * 0.5f};
        rt->DrawLine (a, b, chevron, kComboChevronStrokeDip);
        rt->DrawLine (b, c, chevron, kComboChevronStrokeDip);
    }
}

enum class WKind
{
    Stage,
    Progress,
    Result,
    Cover,
    Analysis,
};

struct WorkerMsg
{
    WKind kind = WKind::Stage;
    std::wstring stage;
    uint64_t got = 0;
    uint64_t total = 0;
    Fetch::Result result;
    uint64_t token = 0;
    bool coverOk = false;
    int coverW = 0;
    int coverH = 0;
    std::vector<uint32_t> pixels;
    // WKind::Analysis payload
    bool analysisOk = false;
    double bpm = 0.0;
    int bpmInt = 0;
    int tonic = -1;
    bool minor = false;
    bool cached = false;
    bool bpmFromModel = false;
    bool keyFromModel = false;
    std::wstring keyName;
    std::wstring analysisError;
};

enum class BeatState
{
    None,
    Running,
    Done,
    Failed,
};
enum class QrState
{
    Idle,
    Loading,
    Waiting,
    Scanned,
    Confirmed,
    Expired,
    Error,
};

enum class QrMsgKind
{
    Key,
    Status,
};

// Message produced by the QR login thread (queued in its QrContext, consumed on the UI thread).
struct QrMsg
{
    QrMsgKind kind = QrMsgKind::Key;
    uint64_t token = 0;
    bool ok = false;
    int code = 0; // API business code for key requests (e.g. 8821 risk control)
    std::wstring key;
    std::wstring error;
    std::wstring exceptionKind; // non-empty when the thread caught an exception (std / unknown)
    Netease::QrCheck check;
};

// Test-mode bookkeeping: every posted payload is allocated/freed through these helpers so the
// host test can assert that failed posts and dropped queues never leak payloads.
std::atomic<int> gLiveWorkerPayloads {0};
std::atomic<int> gLiveQrPayloads {0};

WorkerMsg* NewWorkerMsg ()
{
    WorkerMsg* m = new WorkerMsg ();
    gLiveWorkerPayloads.fetch_add (1, std::memory_order_relaxed);
    return m;
}

void FreeWorkerMsg (WorkerMsg* m) noexcept
{
    if (! m)
        return;
    delete m;
    gLiveWorkerPayloads.fetch_sub (1, std::memory_order_relaxed);
}

QrMsg* NewQrMsg ()
{
    QrMsg* m = new QrMsg ();
    gLiveQrPayloads.fetch_add (1, std::memory_order_relaxed);
    return m;
}

void FreeQrMsg (QrMsg* m) noexcept
{
    if (! m)
        return;
    delete m;
    gLiveQrPayloads.fetch_sub (1, std::memory_order_relaxed);
}

struct WorkerMsgDeleter
{
    void operator() (WorkerMsg* m) const noexcept { FreeWorkerMsg (m); }
};
struct QrMsgDeleter
{
    void operator() (QrMsg* m) const noexcept { FreeQrMsg (m); }
};
using WorkerMsgOwner = std::unique_ptr<WorkerMsg, WorkerMsgDeleter>;
using QrMsgOwner = std::unique_ptr<QrMsg, QrMsgDeleter>;

// Shared state of one QR login attempt. The worker thread only touches this context (plus a
// raw HWND for wake-up posts), never the Impl, so it may safely outlive the UI while the UI
// closes the drawer, starts a new attempt or is destroyed. Results are queued here and
// drained on the UI thread; each message carries the attempt generation token.
struct QrContext
{
    HWND target = nullptr;
    uint64_t token = 0;
    Http::CancelToken cancel;
    std::mutex mutex;
    std::condition_variable doneCv;
    std::atomic<bool> finished {false};
    std::vector<QrMsg*> pending;
    std::thread thread;

    ~QrContext ()
    {
        std::vector<QrMsg*> leftover;
        {
            std::lock_guard<std::mutex> lk (mutex);
            leftover.swap (pending);
        }
        for (QrMsg* m : leftover)
            FreeQrMsg (m);
        if (thread.joinable ())
            thread.detach ();
    }

    void Push (QrMsg* m)
    {
        if (! m)
            return;
        {
            std::lock_guard<std::mutex> lk (mutex);
            pending.push_back (m);
        }
        if (target)
            PostMessageW (target, kMsgQr, 0, 0);
    }

    std::vector<QrMsg*> TakePending ()
    {
        std::vector<QrMsg*> out;
        std::lock_guard<std::mutex> lk (mutex);
        out.swap (pending);
        return out;
    }

    void MarkFinished ()
    {
        finished.store (true);
        doneCv.notify_all ();
    }

    // Waits for the worker to exit; abortToken lets a newer attempt bail out early.
    bool WaitFinished (int timeoutMs, const Http::CancelToken* abortToken)
    {
        std::unique_lock<std::mutex> lk (mutex);
        const auto deadline = std::chrono::steady_clock::now () + std::chrono::milliseconds (timeoutMs);
        while (! finished.load ())
        {
            if (abortToken && abortToken->Cancelled ())
                return false;
            const auto now = std::chrono::steady_clock::now ();
            if (now >= deadline)
                break;
            const auto left = deadline - now;
            const auto slice = left < std::chrono::milliseconds (50) ? left : std::chrono::milliseconds (50);
            doneCv.wait_for (lk, slice);
        }
        return finished.load ();
    }
};

enum class UpdateState
{
    Idle = 0,
    Checking = 1,
    UpToDate = 2,
    Ahead = 3,
    Downloading = 4,
    Cancelling = 5,
    ReadyToInstall = 6,
    Launched = 7,
    Error = 8,
};

enum class UpdateMsgKind
{
    Found,    // check found a newer release; the download starts next
    Progress, // throttled download progress
    Done,     // terminal event of the current generation
};

enum class UpdateDoneKind
{
    CheckError,
    UpToDate,
    Ahead,
    Downloaded,
    Cancelled,
    DownloadError,
};

// Message produced by the updater worker (queued in its UpdateContext, consumed on the UI thread).
struct UpdateMsg
{
    UpdateMsgKind kind = UpdateMsgKind::Done;
    UpdateDoneKind doneKind = UpdateDoneKind::CheckError;
    uint64_t token = 0;
    uint64_t got = 0;
    uint64_t total = 0;
    uint64_t bytes = 0;
    std::wstring version;
    std::wstring setupName;
    std::wstring setupPath;
    std::wstring expectedSha256;
    std::wstring error;
};

UpdateMsg* NewUpdateMsg ()
{
    return new UpdateMsg ();
}

void FreeUpdateMsg (UpdateMsg* m) noexcept
{
    delete m;
}

struct UpdateMsgDeleter
{
    void operator() (UpdateMsg* m) const noexcept { FreeUpdateMsg (m); }
};
using UpdateMsgOwner = std::unique_ptr<UpdateMsg, UpdateMsgDeleter>;

// Shared state of one update check/download attempt. The worker only touches this context (plus a
// raw HWND for wake-up posts), never the Impl, so it may safely outlive the UI while the UI
// closes the drawer, starts a new attempt or is destroyed. Results are queued here and drained
// on the UI thread; every message carries the attempt generation token.
struct UpdateContext
{
    HWND target = nullptr;
    uint64_t token = 0;
    Http::CancelToken cancel;
    std::mutex mutex;
    std::condition_variable doneCv;
    std::atomic<bool> finished {false};
    std::vector<UpdateMsg*> pending;
    std::thread thread;

    ~UpdateContext ()
    {
        std::vector<UpdateMsg*> leftover;
        {
            std::lock_guard<std::mutex> lk (mutex);
            leftover.swap (pending);
        }
        for (UpdateMsg* m : leftover)
            FreeUpdateMsg (m);
        if (thread.joinable ())
            thread.detach ();
    }

    void Push (UpdateMsg* m)
    {
        if (! m)
            return;
        m->token = token;
        {
            std::lock_guard<std::mutex> lk (mutex);
            pending.push_back (m);
        }
        if (target)
            PostMessageW (target, kMsgUpdate, 0, 0);
    }

    std::vector<UpdateMsg*> TakePending ()
    {
        std::vector<UpdateMsg*> out;
        std::lock_guard<std::mutex> lk (mutex);
        out.swap (pending);
        return out;
    }

    void MarkFinished ()
    {
        finished.store (true);
        doneCv.notify_all ();
    }

    bool WaitFinished (int timeoutMs)
    {
        std::unique_lock<std::mutex> lk (mutex);
        const auto deadline = std::chrono::steady_clock::now () + std::chrono::milliseconds (timeoutMs);
        while (! finished.load ())
        {
            const auto now = std::chrono::steady_clock::now ();
            if (now >= deadline)
                break;
            const auto left = deadline - now;
            const auto slice = left < std::chrono::milliseconds (50) ? left : std::chrono::milliseconds (50);
            doneCv.wait_for (lk, slice);
        }
        return finished.load ();
    }
};

} // namespace

enum Widget
{
    WNone = 0,
    WZoomOut,
    WZoomIn,
    WSettings,
    WLinkBox,
    WPaste,
    WParse,
    WClear,
    WCancel,
    WBannerClose,
    WDrop,
    WScrim,
    WSettingsClose,
    WCookieBox,
    WQrLogin,
    WQrCookieGuide,
    WSave,
    WClearCache,
    WTabParse,
    WTabBeat,
    WBeatCopy,
    WBeatRetry,
    WUpdateAction,
};

struct NativeUi::Impl
{
    HWND hwnd = nullptr;
    HWND parentHwnd = nullptr;
    HWND editLink = nullptr;
    HWND editCookie = nullptr;
    HWND comboQuality = nullptr;
    WNDPROC editLinkProc = nullptr;
    WNDPROC editCookieProc = nullptr;
    WNDPROC comboQualityProc = nullptr;
    WNDPROC comboQualityListProc = nullptr;
    bool comboExpandedQuality = false;
    bool pendingLinkFocus = false; // scrim click on the URL box focuses the EDIT once the drawer is gone
    float pendingLinkX = 0.f;
    HWND imePassThroughHwnd = nullptr;
    WPARAM imePassThroughVk = 0;
    bool imeCandOpenLink = false;
    bool imeCandOpenCookie = false;
    float pendingLinkY = 0.f;
    HFONT fontUi = nullptr;
    HFONT fontMono = nullptr;
    HBRUSH brushInputWell = nullptr;
    HBRUSH brushElevated = nullptr;
    HBRUSH brushSel = nullptr;
    // Cached D2D->GDI bridge for the closed ComboBox field (see EnsureComboFieldCache).
    ID2D1DCRenderTarget* comboFieldTarget = nullptr;
    HDC comboFieldDc = nullptr;
    HBITMAP comboFieldBitmap = nullptr;
    HGDIOBJ comboFieldOldBitmap = nullptr;
    int comboFieldW = 0;
    int comboFieldH = 0;
    std::function<void (const std::wstring&)> log;
    std::function<void ()> onDestroyed;
    std::shared_ptr<ProjectStateStore> projectStore;
    HWND uiNotifyHwnd = nullptr;
    uint64_t lastAppliedHostRev = 0; // last host revision applied to this view's UI
    // Teardown state: core cleanup runs exactly once whichever path drives it (Destroy,
    // WM_NCDESTROY cascade, or the deferred completion after an OLE drag modal loop).
    bool destroying_ = false;
    bool destroyed_ = false;
    bool coreShutdownDone_ = false;
    bool destroyPending_ = false;
    // True while StartDrag's DoDragDrop modal loop is on the stack (may touch members after it
    // returns). Destroy()/removed() must defer until the drag finishes and writes state back.
    bool oleDragActive_ = false;
    static inline std::atomic<int> testFault_ {0}; // test-mode fault injection: site*10 + kind (shared with the QR thread)
    static inline Impl* testDragOwner = nullptr; // test hook only: active simulated drag owner
    UiGraphics gfx;
    ID2D1StrokeStyle* dashStyle = nullptr;

    int pxW = 0;
    int pxH = 0;
    UINT dpi = 96;
    float scale = 1.f; // effective DIP->px scale: (dpi / 96) * (config.zoom / 100)
    float W = 760.f;
    float H = 560.f;
    bool initialized = false;
    bool layoutDirty = true;
    bool ready = false;
    bool readyLogged = false;
    bool snapshotDone = false;
    std::wstring snapshotPath;

    Config config;
    bool cookieEdited = false;           // user touched the Cookie edit box since it was last filled
    bool cookieEditProgrammatic = false; // SetWindowTextW from code must not mark it dirty
    std::wstring dataDir;
    std::wstring dataDirNote;
    bool dataDirWarn = false;

    std::wstring footerStatus = L"就绪";
    bool busy = false;
    std::shared_ptr<Http::CancelToken> resolveCancel;
    uint64_t resolveToken = 0; // resolve generation token (checked on the UI thread)
    std::atomic<bool> workerDone {true};
    std::thread worker;
    std::wstring stage;
    uint64_t got = 0;
    uint64_t total = 0;
    bool indeterminate = false;
    bool cancelPending = false;

    bool hasTrack = false;
    std::wstring trFilePath;
    std::wstring trTitle;
    std::wstring trArtists;
    std::wstring trAlbum;
    std::wstring trCoverUrl;
    std::wstring trQualityNote;
    std::wstring trType;
    int64_t trDurationMs = 0;
    uint64_t trFileSize = 0;
    int64_t trUrlSize = 0;
    int trBr = 0;
    bool trCached = false;
    bool trDowngraded = false;
    bool trCacheReady = false; // cached file verified present/non-empty; gates drop zone and BPM display
    int64_t trSongId = 0;

    bool bannerVisible = false;
    int bannerLevel = 0; // 0 error, 1 warn, 2 info
    std::wstring bannerText;

    bool dragging = false;
    bool dragPending = false;         // left button down on drop zone, waiting for drag threshold
    D2D1_POINT_2F dragDownPt {};
    double copiedUntilSec = 0.0;      // brief "COPIED" plaque tag after click-to-copy
    double stripePhase = 0.0;
    double lastStripeSec = 0.0;
    double lastStripePaintSec = 0.0; // last main-window invalidation from the stripe timer (throttled)
    bool dropAnimActive = false;
    uint64_t dropAnimTicks = 0; // test observability: phase steps taken by the stripe timer (T10)

    bool settingsOpen = false;
    float drawerAnim = 0.f;
    float drawerTarget = 0.f;
    float drawerFrom = 0.f;
    double animStartSec = 0.0;
    double animDurationSec = 0.19;
    float drawerScroll = 0.f;
    float drawerScrollMax = 0.f;
    bool animating = false;
    bool timerPeriodRaised = false; // timeBeginPeriod(1) active during drawer animation
    std::wstring saveStatus;
    int saveStatusKind = 0; // 0 none, 1 ok, 2 err

    std::wstring coverUrl;
    uint64_t coverToken = 0;
    std::atomic<uint64_t> coverTokenLatest {0};
    std::thread coverThread;
    std::shared_ptr<Http::CancelToken> coverCancel;
    std::vector<uint32_t> coverPixels;
    int coverW = 0;
    int coverH = 0;
    bool coverFailed = false;
    Com<ID2D1Bitmap> coverBitmap;
    uint64_t bitmapToken = 0;
    int drawFailStreak = 0; // consecutive non-recreate EndDraw failures (bounds auto-retry invalidations)

    int hover = WNone;
    int active = WNone;
    bool trackingMouse = false;
    // beat page state
    int page = 0; // 0 = 解析 (parse), 1 = 节拍 (beat)
    BeatState beatState = BeatState::None;
    double beatBpm = 0.0;
    int beatTonic = -1;
    bool beatMinor = false;
    int beatBpmInt = 0;
    bool beatBpmFromModel = false;
    bool beatKeyFromModel = false;
    std::wstring beatKey;
    std::wstring beatError;
    std::wstring lastBeatHintRendered; // test observability: exact text last passed to DrawUiText
    uint64_t beatToken = 0;
    std::atomic<uint64_t> beatTokenLatest {0};
    std::thread beatThread;
    std::atomic<bool> beatCancel {false};
    double copyBpmUntilSec = 0.0;
    // QR login state (settings drawer): key request + 2s status polling run in qrCtx's thread.
    QrState qrState = QrState::Idle;
    std::wstring qrKey;
    std::wstring qrStatus;
    std::wstring qrDetail;
    std::wstring qrNickname;
    QrCode::Matrix qrMatrix;
    uint64_t qrToken = 0;
    std::atomic<uint64_t> qrTokenLatest {0};
    std::shared_ptr<QrContext> qrCtx; // current QR attempt; the worker holds its own reference
    int qrLoggedCode = 0;
    bool qrRiskControl = false;
    bool qrErrorLogged = false;
    // In-plugin update state (settings drawer section 05). The worker thread only touches its
    // shared UpdateContext; every field below is owned by the UI thread.
    UpdateState updateState = UpdateState::Idle;
    std::wstring updateStatus;
    std::wstring updateStatusShown; // fitted copy actually laid out and drawn
    std::wstring updateError;
    std::wstring updateVersionText;
    std::wstring updateLatestVersion;
    std::wstring updateSetupName;
    std::wstring updateSetupPath;
    std::wstring updateExpectedSha256;
    uint64_t updateGot = 0;
    uint64_t updateTotal = 0;
    uint64_t updateToken = 0;
    std::shared_ptr<UpdateContext> updateCtx;

    std::wstring cookieHint;
    std::wstring qualityHint;

    // main layout (DIPs)
    D2D1_RECT_F rSettingsBtn {};
    D2D1_RECT_F rAuthPill {};
    D2D1_RECT_F rZoomOut {};
    D2D1_RECT_F rZoomValue {};
    D2D1_RECT_F rZoomIn {};
    D2D1_RECT_F rTabParse {};
    D2D1_RECT_F rTabBeat {};
    D2D1_RECT_F rTopVersion {};
    enum class TopbarAuthMode { Full = 0, Short = 1, Dot = 2, Hidden = 3 };
    TopbarAuthMode topbarAuth = TopbarAuthMode::Full;
    bool topbarShowBrand = true;
    bool topbarTabsCompact = false;
    bool topbarSettingsCompact = false;
    bool topbarEmergency = false; // structurally disjoint proportional fallback for tiny DIP widths
    int topbarVersionMode = 0; // 0 hidden, 1 short "0.1.0", 2 full "VST3 // 0.1.0"
    std::wstring topbarAuthText;
    std::wstring topbarVersionText;
    D2D1_RECT_F rLinkBox {};
    D2D1_RECT_F rLinkEdit {};
    RECT linkFmtRectPx {0, 0, 0, 0}; // link EDIT formatting rect (px): margins + vertical centring
    D2D1_RECT_F rClearBtn {};
    D2D1_RECT_F rPasteBtn {};
    D2D1_RECT_F rParseBtn {};
    D2D1_RECT_F rStatusStrip {};
    D2D1_RECT_F rProgressTrack {};
    D2D1_RECT_F rCancelBtn {};
    D2D1_RECT_F rBanner {};
    D2D1_RECT_F rBannerText {};
    D2D1_RECT_F rBannerClose {};
    D2D1_RECT_F rEmptyPanel {};
    D2D1_RECT_F rEmptyTitle {};
    D2D1_RECT_F rEmptySub {};
    D2D1_RECT_F rCard {};
    D2D1_RECT_F rCover {};
    D2D1_RECT_F rTitle {};
    D2D1_RECT_F rArtists {};
    D2D1_RECT_F rAlbum {};
    D2D1_RECT_F rMeta {};
    D2D1_RECT_F rNote {};
    D2D1_RECT_F rDropZone {};
    D2D1_RECT_F rFooter {};
    D2D1_RECT_F rFooterStatus {};
    D2D1_RECT_F rFooterDir {};
    // beat page layout (DIPs)
    D2D1_RECT_F rBeatPanel {};
    D2D1_RECT_F rBeatIndex {};
    D2D1_RECT_F rBeatSide {};
    D2D1_RECT_F rBeatTrack {};
    D2D1_RECT_F rBeatBpm {};
    D2D1_RECT_F rBeatBpmUnit {};
    D2D1_RECT_F rBeatKeyLabel {};
    D2D1_RECT_F rBeatKeyValue {};
    D2D1_RECT_F rBeatStatus {};
    D2D1_RECT_F rBeatHint {};
    D2D1_RECT_F rBeatCopyBtn {};
    D2D1_RECT_F rBeatRetryBtn {};
    bool beatLayoutStacked = false; // narrow-width fallback: BPM row above a compact key row
    // drawer layout (DIPs, base coordinates = fully open, unscrolled)
    float drawerWidth = 342.f;
    D2D1_RECT_F rDrawerHeader {};
    D2D1_RECT_F rDrawerTitle {};
    D2D1_RECT_F rDrawerClose {};
    D2D1_RECT_F rCookieLabel {};
    D2D1_RECT_F rCookieBox {};
    D2D1_RECT_F rCookieEdit {};
    D2D1_RECT_F rCookieHint {};
    D2D1_RECT_F rQrBtn {};
    D2D1_RECT_F rQrBox {};
    D2D1_RECT_F rQrText {};
    D2D1_RECT_F rQrStatus {};
    D2D1_RECT_F rQrCookieBtn {};
    D2D1_RECT_F rQualityLabel {};
    D2D1_RECT_F rQualityCombo {};
    D2D1_RECT_F rQualityHint {};
    D2D1_RECT_F rFontHint {}; // drawer-bottom font credit line ("字体：MiSans Bold · 小米字体")
    D2D1_RECT_F rDataLabel {};
    D2D1_RECT_F rDataBox {};
    D2D1_RECT_F rDataNote {};
    D2D1_RECT_F rSaveBtn {};
    D2D1_RECT_F rClearCacheBtn {};
    D2D1_RECT_F rSaveStatus {};
    D2D1_RECT_F rUpdateLabel {};
    D2D1_RECT_F rUpdateVersion {};
    D2D1_RECT_F rUpdateStatus {};
    D2D1_RECT_F rUpdateBtn {};

    explicit Impl (std::function<void (const std::wstring&)> logger, std::function<void ()> destroyedCb = {},
                   std::shared_ptr<ProjectStateStore> store = nullptr)
        : log (std::move (logger)), onDestroyed (std::move (destroyedCb)), projectStore (std::move (store))
    {
        cookieHint = L"用于获取无损 FLAC（需黑胶 VIP）。可粘贴完整 Cookie、MUSIC_U=... 或裸 token。以明文保存在本机 .runtime\\config.json，不会上传。";
        qualityHint = L"无 VIP 时自动降级为 320k MP3；始终保留网易云原格式，不转 WAV。";
        updateVersionText = L"当前版本 v" + Update::CurrentVersion ();
        updateStatus = L"尚未检查更新";
    }
    ~Impl ()
    {
        if (testDragOwner == this)
            testDragOwner = nullptr;
        // Destructor is the last-resort entry to the same single Destroy() path: never defer
        // on a drag here, and guarantee every std::thread member is joined before destruction.
        oleDragActive_ = false;
        dragging = false;
        destroying_ = false;
        Destroy ();
    }

    void Log (const std::wstring& line)
    {
        if (log && ! line.empty ())
            log (line);
    }

    // Joins unconditionally; failures are logged and retried, and only an unrecoverable join
    // detaches so std::thread's destructor never calls std::terminate.
    void JoinThread (std::thread& t, const wchar_t* name = L"thread")
    {
        if (! t.joinable ())
            return;
        try
        {
            t.join ();
            return;
        }
        catch (...)
        {
        }
        try
        {
            Log (std::wstring (L"event=join-failed name=") + name);
        }
        catch (...)
        {
        }
        try
        {
            t.join ();
            return;
        }
        catch (...)
        {
        }
        try
        {
            t.detach ();
        }
        catch (...)
        {
        }
    }

    // Posted worker / QR reply messages carry heap pointers. Only pointers registered here by the
    // posting code are accepted, so malformed or foreign WM_APP payloads are ignored instead of
    // being dereferenced and deleted.
    std::mutex msgPtrMutex;
    std::unordered_set<const void*> liveWorkerMsgs;
    std::unordered_set<const void*> liveQrMsgs;

    // Worker threads capture their target HWND at creation and pass it in here; the mutable
    // hwnd member is never read off the UI thread. A failed post (or a null target) frees the
    // payload immediately, so nothing leaks when the window closes while work is in flight.
    void PostWorkerMsg (HWND target, WorkerMsg* m)
    {
        if (! m)
            return;
        if (target)
        {
            {
                std::lock_guard<std::mutex> lk (msgPtrMutex);
                liveWorkerMsgs.insert (m);
            }
            if (PostMessageW (target, kMsgWorker, 0, reinterpret_cast<LPARAM> (m)))
                return;
            {
                std::lock_guard<std::mutex> lk (msgPtrMutex);
                liveWorkerMsgs.erase (m);
            }
        }
        FreeWorkerMsg (m);
        try
        {
            Log (L"event=post-fail kind=worker");
        }
        catch (...)
        {
        }
    }

    void PostQrMsg (HWND target, QrMsg* m)
    {
        if (! m)
            return;
        if (target)
        {
            {
                std::lock_guard<std::mutex> lk (msgPtrMutex);
                liveQrMsgs.insert (m);
            }
            if (PostMessageW (target, kMsgQr, 0, reinterpret_cast<LPARAM> (m)))
                return;
            {
                std::lock_guard<std::mutex> lk (msgPtrMutex);
                liveQrMsgs.erase (m);
            }
        }
        FreeQrMsg (m);
        try
        {
            Log (L"event=post-fail kind=qr");
        }
        catch (...)
        {
        }
    }

    bool TakeLiveMsg (std::unordered_set<const void*>& set, const void* p)
    {
        std::lock_guard<std::mutex> lk (msgPtrMutex);
        const auto it = set.find (p);
        if (it == set.end ())
            return false;
        set.erase (it);
        return true;
    }

    void DrainLiveMsg (std::unordered_set<const void*>& set, LPARAM lp, bool workerKind)
    {
        const void* p = reinterpret_cast<const void*> (lp);
        if (! p)
            return;
        bool mine = false;
        {
            std::lock_guard<std::mutex> lk (msgPtrMutex);
            mine = set.erase (p) > 0;
        }
        if (! mine)
            return;
        if (workerKind)
            FreeWorkerMsg (reinterpret_cast<WorkerMsg*> (const_cast<void*> (p)));
        else
            FreeQrMsg (reinterpret_cast<QrMsg*> (const_cast<void*> (p)));
    }

    void ClearLiveMsgs (std::unordered_set<const void*>& set, bool workerKind)
    {
        std::vector<const void*> pending;
        {
            std::lock_guard<std::mutex> lk (msgPtrMutex);
            pending.assign (set.begin (), set.end ());
            set.clear ();
        }
        for (const void* p : pending)
        {
            if (workerKind)
                FreeWorkerMsg (reinterpret_cast<WorkerMsg*> (const_cast<void*> (p)));
            else
                FreeQrMsg (reinterpret_cast<QrMsg*> (const_cast<void*> (p)));
        }
    }

    // Test-mode fault injection (armed through kMsgFaultTest). Throws either a standard
    // exception (kind 1) or a non-std value (kind 2) so the thread entry try/catch is exercised.
    // Static so the QR worker (which holds no Impl pointer) can share the same injection state.
    static void InjectTestFault (int site)
    {
        if (! Runtime::TestMode ())
            return;
        const int code = testFault_.load ();
        if (code / 10 != site || code % 10 == 0)
            return;
        if (testFault_.exchange (0) != code)
            return;
        if (code % 10 == 1)
            throw std::runtime_error ("editortest: injected background failure");
        throw 90210;
    }

    void ReportResolveException (HWND target, uint64_t token, const wchar_t* kind) noexcept
    {
        try
        {
            Log (std::wstring (L"event=worker-exception site=resolve kind=") + kind);
            WorkerMsgOwner m (NewWorkerMsg ());
            m->kind = WKind::Result;
            m->token = token;
            m->result.ok = false;
            m->result.errorKind = L"worker";
            m->result.message = L"后台任务发生异常，请重试或查看日志。";
            PostWorkerMsg (target, m.release ());
        }
        catch (...)
        {
        }
    }

    void ReportCoverException (HWND target, uint64_t token, const wchar_t* kind) noexcept
    {
        try
        {
            Log (std::wstring (L"event=worker-exception site=cover kind=") + kind);
            if (coverTokenLatest.load () != token)
                return;
            WorkerMsgOwner m (NewWorkerMsg ());
            m->kind = WKind::Cover;
            m->token = token;
            m->coverOk = false;
            PostWorkerMsg (target, m.release ());
        }
        catch (...)
        {
        }
    }

    void ReportAnalysisException (HWND target, uint64_t token, const wchar_t* kind) noexcept
    {
        try
        {
            Log (std::wstring (L"event=worker-exception site=beat kind=") + kind);
            if (beatTokenLatest.load () != token)
                return;
            WorkerMsgOwner m (NewWorkerMsg ());
            m->kind = WKind::Analysis;
            m->token = token;
            m->analysisOk = false;
            m->analysisError = L"节拍分析发生异常，请重试。";
            PostWorkerMsg (target, m.release ());
        }
        catch (...)
        {
        }
    }

    float EffDpi () const
    {
        return static_cast<float> (dpi) * (static_cast<float> (config.zoom) / 100.f);
    }

    void SyncScale ()
    {
        scale = EffDpi () / 96.f;
    }

    // Thread-local WH_KEYBOARD hook registry: hosts such as FL Studio run a TranslateAccelerator /
    // global hotkey pass on the UI thread's message loop before dispatching keyboard messages, which
    // steals Ctrl+A (and friends) from our focused EDIT controls before their subclass sees WM_KEYDOWN.
    // The hook runs when the thread retrieves the key message, so swallowing it here keeps the chord
    // inside the plugin. Owned per UI thread; uninstalled when the last NativeUi on it is destroyed.
    static LRESULT CALLBACK KeyboardHookProc (int code, WPARAM wp, LPARAM lp);
    static std::vector<Impl*>& HookOwners ()
    {
        thread_local std::vector<Impl*> owners;
        return owners;
    }
    static HHOOK& HookHandle ()
    {
        thread_local HHOOK hook = nullptr;
        return hook;
    }
    void InstallKeyboardHook ();
    void UninstallKeyboardHook ();

    void ApplyControlMetrics ()
    {
        const int closedSel = static_cast<int> (std::lround (kComboClosedHeightDip * scale));
        const int itemH = static_cast<int> (std::lround (kComboItemHeightDip * scale));
        auto setComboHeights = [&] (HWND combo) {
            if (! combo)
                return;
            SendMessageW (combo, CB_SETITEMHEIGHT, static_cast<WPARAM> (-1), closedSel);
            SendMessageW (combo, CB_SETITEMHEIGHT, 0, itemH);
        };
        setComboHeights (comboQuality);
        const int cookieMargin = static_cast<int> (std::lround (8.f * scale));
        if (editCookie)
            SendMessageW (editCookie, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                          MAKELPARAM (cookieMargin, cookieMargin));
    }

    enum class EditShortcut { None, SelectAll, Copy, Cut, Paste, Undo, Backspace, Delete, Enter };

    static EditShortcut ShortcutForKey (WPARAM vk, bool ctrl, bool alt)
    {
        if (alt)
            return EditShortcut::None;
        if (ctrl)
        {
            switch (vk)
            {
            case 'A': return EditShortcut::SelectAll;
            case 'C': return EditShortcut::Copy;
            case 'X': return EditShortcut::Cut;
            case 'V': return EditShortcut::Paste;
            case 'Z': return EditShortcut::Undo;
            default: return EditShortcut::None;
            }
        }
        switch (vk)
        {
        case VK_BACK: return EditShortcut::Backspace;
        case VK_DELETE: return EditShortcut::Delete;
        case VK_RETURN: return EditShortcut::Enter;
        default: return EditShortcut::None;
        }
    }

    bool IsImeComposing (HWND edit) const
    {
        if (! edit)
            return false;
        bool active = (edit == editLink && imeCandOpenLink) || (edit == editCookie && imeCandOpenCookie);
        if (HIMC himc = ImmGetContext (edit))
        {
            const LONG compLen = ImmGetCompositionStringW (himc, GCS_COMPSTR, nullptr, 0);
            const LONG attrLen = ImmGetCompositionStringW (himc, GCS_COMPATTR, nullptr, 0);
            const DWORD candBytes = ImmGetCandidateListW (himc, 0, nullptr, 0);
            ImmReleaseContext (edit, himc);
            active = active || compLen > 0 || attrLen > 0 || candBytes > 0;
        }
        return active;
    }

    void ClearImePassThrough ()
    {
        imePassThroughHwnd = nullptr;
        imePassThroughVk = 0;
    }

    bool ExecuteEditShortcut (HWND target, EditShortcut action, WPARAM vk, LPARAM lp, bool fromHook)
    {
        (void) vk;
        if (! target)
            return false;
        switch (action)
        {
        case EditShortcut::SelectAll:
            SendMessageW (target, EM_SETSEL, 0, -1);
            return true;
        case EditShortcut::Copy:
            SendMessageW (target, WM_COPY, 0, 0);
            return true;
        case EditShortcut::Cut:
            SendMessageW (target, WM_CUT, 0, 0);
            return true;
        case EditShortcut::Paste:
            SendMessageW (target, WM_PASTE, 0, 0);
            return true;
        case EditShortcut::Undo:
            SendMessageW (target, WM_UNDO, 0, 0);
            return true;
        case EditShortcut::Backspace:
            // Only the hook (pre-TranslateMessage, having swallowed the key-down) may synthesize
            // WM_CHAR; on the subclass path TranslateMessage has already queued it once.
            if (! fromHook || IsImeComposing (target))
                return false;
            SendMessageW (target, WM_CHAR, L'\b', 1);
            return true;
        case EditShortcut::Delete:
            // Hook swallows the original key-down and replays it locally; inside the subclass the
            // replayed key-down falls through to the native EDIT once (no recursion, no double delete).
            if (fromHook)
            {
                SendMessageW (target, WM_KEYDOWN, VK_DELETE, lp);
                return true;
            }
            return false;
        case EditShortcut::Enter:
            if (IsImeComposing (target))
                return false;
            if (target == editCookie)
            {
                if (! fromHook)
                    return false; // native EDIT handles TranslateMessage's WM_CHAR '\r' once
                SendMessageW (target, WM_CHAR, L'\r', 1);
                return true;
            }
            if (target == editLink && hwnd)
            {
                PostMessageW (hwnd, kMsgLinkEnter, 0, 0);
                return true;
            }
            return false;
        default:
            return false;
        }
    }

    bool HandleEditShortcutForFocus (HWND focus, WPARAM vk, LPARAM lp, bool fromHook)
    {
        const bool ctrl = (GetKeyState (VK_CONTROL) & 0x8000) != 0;
        const bool alt = (GetKeyState (VK_MENU) & 0x8000) != 0;
        return ExecuteEditShortcut (focus, ShortcutForKey (vk, ctrl, alt), vk, lp, fromHook);
    }

    void PaintLinkPlaceholder (HDC dc) const
    {
        if (! dc || ! editLink || GetWindowTextLengthW (editLink) != 0 || GetFocus () == editLink ||
            linkFmtRectPx.right <= linkFmtRectPx.left)
            return;
        const int saved = SaveDC (dc);
        if (fontUi)
            SelectObject (dc, fontUi);
        SetBkMode (dc, TRANSPARENT);
        SetTextColor (dc, ToColorRef (Pal::TextTertiary));
        RECT tr = linkFmtRectPx;
        DrawTextW (dc, kLinkPlaceholder, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        RestoreDC (dc, saved);
    }

    // The link EDIT is a single-line-looking multiline control so its text can be vertically centered
    // inside the tall URL box (EM_SETRECTNP). Single-line EDIT paints text top-aligned, which used to
    // make the native cue banner and typed text look misaligned.
    void ApplyLinkEditFormatting ()
    {
        if (! editLink)
            return;
        RECT rc {};
        GetClientRect (editLink, &rc);
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0)
            return;
        int lineH = static_cast<int> (std::lround (18.f * scale));
        if (fontUi && hwnd)
        {
            HDC dc = GetDC (hwnd);
            if (dc)
            {
                HGDIOBJ oldFont = SelectObject (dc, fontUi);
                TEXTMETRICW tm {};
                if (GetTextMetricsW (dc, &tm))
                    lineH = tm.tmHeight;
                SelectObject (dc, oldFont);
                ReleaseDC (hwnd, dc);
            }
        }
        const int leftMargin = static_cast<int> (std::lround (8.f * scale));
        const int rightMargin = static_cast<int> (std::lround (6.f * scale));
        const int topPad = std::max (1, (h - lineH) / 2);
        const RECT next {leftMargin, topPad, std::max (leftMargin + 8, w - rightMargin), h};
        // UpdateChildren calls this on every tick; re-sending EM_SETRECTNP plus an erasing
        // invalidate repaints the whole URL EDIT even when its rectangle did not move at all.
        if (next.left == linkFmtRectPx.left && next.top == linkFmtRectPx.top && next.right == linkFmtRectPx.right &&
            next.bottom == linkFmtRectPx.bottom)
            return;
        linkFmtRectPx = next;
        SendMessageW (editLink, EM_SETRECTNP, 0, reinterpret_cast<LPARAM> (&linkFmtRectPx));
        InvalidateRect (editLink, nullptr, TRUE);
    }

    static bool InRect (const D2D1_RECT_F& r, float x, float y)
    {
        return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
    }

    bool LinkHasText () const
    {
        return editLink && GetWindowTextLengthW (editLink) > 0;
    }

    std::wstring GetControlText (HWND ctl) const
    {
        if (! ctl)
            return {};
        const int len = GetWindowTextLengthW (ctl);
        if (len <= 0)
            return {};
        std::wstring text (static_cast<size_t> (len) + 1, L'\0');
        const int gotLen = GetWindowTextW (ctl, text.data (), len + 1);
        text.resize (static_cast<size_t> (gotLen));
        return text;
    }

    void InvalidateUi ()
    {
        layoutDirty = true;
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
    }

    // The stripe animation only runs when the parse page is visible, a track is loaded and the
    // settings drawer is not covering the window (T10). The beat page therefore never repaints
    // every 16 ms just to scroll stripes that are not on screen.
    bool DropAnimShouldRun () const
    {
        if (! hwnd || page != 0 || ! hasTrack || ! trCacheReady || trFilePath.empty ())
            return false;
        if (animating || drawerAnim > 0.001f)
            return false;
        return true;
    }

    void SyncDropTimer ()
    {
        const bool shouldRun = DropAnimShouldRun ();
        if (shouldRun && ! dropAnimActive)
        {
            dropAnimActive = true;
            lastStripeSec = NowSeconds ();
            lastStripePaintSec = 0.0; // first tick after (re)start paints immediately
            SetTimer (hwnd, kTimerDropAnim, 16, nullptr);
            Log (L"event=drop-anim active=1 page=0 hasTrack=1 drawer=0");
        }
        else if (! shouldRun && dropAnimActive)
        {
            dropAnimActive = false;
            if (hwnd)
                KillTimer (hwnd, kTimerDropAnim);
            const bool trackReady = hasTrack && trCacheReady && ! trFilePath.empty ();
            const bool drawerCovering = animating || drawerAnim > 0.001f;
            Log (std::wstring (L"event=drop-anim active=0 page=") + std::to_wstring (page) + L" hasTrack=" +
                 (trackReady ? L"1" : L"0") + L" drawer=" + (drawerCovering ? L"1" : L"0"));
        }
    }

    void EnsureLayout ()
    {
        if (layoutDirty)
        {
            layoutDirty = false;
            ComputeLayout ();
        }
    }

    // Converts a DIP layout rect into a whole-pixel client rect (outward rounded, padded by
    // `bleedPx` and clipped to the window) so timers can invalidate only the region that actually
    // changes instead of dirtying the whole window every tick (Issue #24). Returns false when the
    // rect is empty or falls outside the window.
    bool DipRectToClientPixels (const D2D1_RECT_F& r, RECT& out, int bleedPx) const
    {
        if (! hwnd || r.right <= r.left || r.bottom <= r.top || scale <= 0.f || pxW <= 0 || pxH <= 0)
            return false;
        RECT rc {};
        rc.left = static_cast<LONG> (std::floor (r.left * scale)) - bleedPx;
        rc.top = static_cast<LONG> (std::floor (r.top * scale)) - bleedPx;
        rc.right = static_cast<LONG> (std::ceil (r.right * scale)) + bleedPx;
        rc.bottom = static_cast<LONG> (std::ceil (r.bottom * scale)) + bleedPx;
        rc.left = std::max<LONG> (0, rc.left);
        rc.top = std::max<LONG> (0, rc.top);
        rc.right = std::min<LONG> (pxW, rc.right);
        rc.bottom = std::min<LONG> (pxH, rc.bottom);
        if (rc.right <= rc.left || rc.bottom <= rc.top)
            return false;
        out = rc;
        return true;
    }

    void ComputeLayout ()
    {
        const float effDpi = EffDpi ();
        W = pxW * 96.f / effDpi;
        H = pxH * 96.f / effDpi;
        if (W < 1.f)
            W = 1.f;
        if (H < 1.f)
            H = 1.f;
        const float pad = 16.f;

        const float topH = 48.f;
        // Topbar layout (T10): the functional controls (settings, zoom stepper, page tabs) keep
        // priority while decorative items shrink in a fixed order when width is tight — version
        // label full -> short -> hidden, auth pill full -> short -> dot, gaps, brand label, tab
        // padding, settings padding. Every plan is checked with measured widths, and HitTest reads
        // the same non-overlapping rectangles, so a visible control can never be shadowed by
        // another one at the minimum 560 px window width with 150% zoom (~373 DIP).
        const bool authed = ! config.cookie.empty ();
        const std::wstring authFullText = authed ? L"已设置登录态" : L"未登录";
        const std::wstring authShortText = authed ? L"已登录" : L"未登录";
        IDWriteTextFormat* fSettings = gfx.Format (11.5f, 600, 4 | 8);
        const float settingsTextW = gfx.Measure (L"设置", fSettings, 400.f).width;
        IDWriteTextFormat* fTab = gfx.Format (11.5f, 600, 4 | 8);
        const float tabParseTextW = gfx.Measure (L"解析", fTab, 200.f).width;
        const float tabBeatTextW = gfx.Measure (L"节拍", fTab, 200.f).width;
        const float brandW = gfx.Measure (L"NETMUSIC", gfx.Format (14.5f, 800, 8), 200.f).width;
        IDWriteTextFormat* fVer = gfx.Format (10.f, 400, 8 | 32);
        const std::wstring versionShort = NETMUSIC_VERSION_STRING;
        const std::wstring versionFull = L"VST3 // " + versionShort;
        const float verFullW = gfx.Measure (versionFull, fVer, 240.f).width;
        const float verShortW = gfx.Measure (versionShort, fVer, 120.f).width;
        IDWriteTextFormat* fAuth = gfx.Format (11.f, 400, 0);
        const float authFullW = 5.f + 8.f + gfx.Measure (authFullText, fAuth, 400.f).width + 18.f;
        const float authShortW = 5.f + 8.f + gfx.Measure (authShortText, fAuth, 400.f).width + 18.f;
        const float zoomBtnW = 24.f;
        const float zoomBtnH = 24.f;
        const std::wstring zoomText = std::to_wstring (config.zoom) + L"%";
        const float zoomTextW = gfx.Measure (zoomText, gfx.Format (10.5f, 600, 4 | 8 | 32), 120.f).width;
        const float zoomValW = std::max (42.f, zoomTextW + 14.f);
        struct TopbarPlan
        {
            bool showBrand;
            bool compactTabs;
            int auth; // 0 full, 1 short, 2 dot, 3 hidden
            float authGap;
            float zoomGap;
            bool compactSettings;
            bool dense; // last-resort sub-560px fallback: tighter buttons/tabs, hidden auth pill
        };
        const TopbarPlan plans[] = {
            {true, false, 0, 8.f, 10.f, false, false},
            {true, false, 1, 8.f, 10.f, false, false},
            {true, false, 2, 8.f, 10.f, false, false},
            {true, false, 2, 6.f, 6.f, false, false},
            {false, false, 2, 6.f, 6.f, false, false},
            {false, true, 2, 6.f, 6.f, false, false},
            {false, true, 2, 6.f, 6.f, true, false},
            {false, true, 3, 6.f, 6.f, true, false},
            {false, true, 3, 4.f, 4.f, true, true},
        };
        const float tabH = 28.f;
        const float tabY = (topH - tabH) / 2.f;
        auto planSettingsW = [&] (const TopbarPlan& p) {
            if (p.dense)
                return std::max (40.f, settingsTextW + 16.f);
            return p.compactSettings ? std::max (46.f, settingsTextW + 20.f)
                                     : std::max (58.f, settingsTextW + 28.f);
        };
        auto planAuthW = [&] (const TopbarPlan& p) {
            return p.auth == 0 ? authFullW : (p.auth == 1 ? authShortW : (p.auth == 2 ? 26.f : 0.f));
        };
        auto planTabW = [&] (float textW, const TopbarPlan& p) {
            if (p.dense)
                return std::max (40.f, textW + 14.f);
            return p.compactTabs ? std::max (46.f, textW + 20.f) : std::max (58.f, textW + 28.f);
        };
        auto planZoomBtnW = [&] (const TopbarPlan& p) { return p.dense ? 20.f : zoomBtnW; };
        auto planZoomValW = [&] (const TopbarPlan& p) {
            return p.dense ? std::max (34.f, zoomTextW + 8.f) : zoomValW;
        };
        TopbarPlan chosen = plans[0];
        bool planFound = false;
        for (const TopbarPlan& plan : plans)
        {
            const float settingsLeft = W - pad - planSettingsW (plan);
            const float authLeft = plan.auth == 3 ? settingsLeft : settingsLeft - plan.authGap - planAuthW (plan);
            const float zoomBtn = planZoomBtnW (plan);
            const float zoomVal = planZoomValW (plan);
            const float zoomInLeft = authLeft - plan.zoomGap - zoomBtn;
            const float zoomValLeft = zoomInLeft - 2.f - zoomVal;
            const float zoomOutLeft = zoomValLeft - 2.f - zoomBtn;
            const float tabStart = plan.showBrand ? (pad + brandW + 12.f + 12.f) : pad;
            const float tabGap = plan.dense ? 4.f : (plan.compactTabs ? 4.f : 6.f);
            const float tabBeatRight =
                tabStart + planTabW (tabParseTextW, plan) + tabGap + planTabW (tabBeatTextW, plan);
            if (tabBeatRight + 8.f <= zoomOutLeft && zoomOutLeft >= pad && settingsLeft >= pad)
            {
                chosen = plan;
                planFound = true;
                break;
            }
        }
        topbarEmergency = ! planFound;
        if (topbarEmergency)
        {
            // Structurally disjoint emergency layout for extremely small effective DIP widths
            // (e.g. 560 px minimum window at 175%-200% OS DPI plus 150% UI zoom => W ~ 160-215).
            // Every functional control is shrunk proportionally on one row with fixed gaps, so
            // the rectangles stay pairwise disjoint for any W > 0; decorative items are hidden.
            topbarShowBrand = false;
            topbarTabsCompact = true;
            topbarSettingsCompact = true;
            topbarAuth = TopbarAuthMode::Hidden;
            topbarAuthText = authFullText;
            rAuthPill = D2D1_RECT_F {};
            topbarVersionMode = 0;
            topbarVersionText.clear ();
            rTopVersion = D2D1_RECT_F {};
            float edge = 4.f;
            float gap = 2.f;
            float innerGap = 1.f;
            if (W <= 24.f)
            {
                edge = 0.f;
                gap = 0.f;
                innerGap = 0.f;
            }
            else if (edge * 2.f + gap * 3.f + innerGap * 2.f >= W)
            {
                gap = 0.f;
                innerGap = 0.f;
                if (edge * 2.f >= W)
                    edge = 0.f;
            }
            const float remaining = std::max (0.f, W - edge * 2.f - gap * 3.f - innerGap * 2.f);
            // Preferred proportions: two tabs, zoom out, zoom value, zoom in, settings.
            const float weights[] = {40.f, 40.f, 20.f, 26.f, 20.f, 36.f};
            const float scaleW = remaining / 182.f;
            float x = edge;
            auto put = [&] (D2D1_RECT_F& r, float w, float top, float bottom) {
                r = {x, top, x + w, bottom};
                x += w;
            };
            put (rTabParse, weights[0] * scaleW, tabY, tabY + tabH);
            x += gap;
            put (rTabBeat, weights[1] * scaleW, tabY, tabY + tabH);
            x += gap;
            put (rZoomOut, weights[2] * scaleW, (topH - zoomBtnH) / 2.f, (topH + zoomBtnH) / 2.f);
            x += innerGap;
            put (rZoomValue, weights[3] * scaleW, (topH - 28.f) / 2.f, (topH + 28.f) / 2.f);
            x += innerGap;
            put (rZoomIn, weights[4] * scaleW, (topH - zoomBtnH) / 2.f, (topH + zoomBtnH) / 2.f);
            x += gap;
            put (rSettingsBtn, weights[5] * scaleW, (topH - 28.f) / 2.f, (topH + 28.f) / 2.f);
        }
        else
        {
            topbarShowBrand = chosen.showBrand;
            topbarTabsCompact = chosen.compactTabs;
            topbarSettingsCompact = chosen.compactSettings;
            topbarAuth = static_cast<TopbarAuthMode> (chosen.auth);
            topbarAuthText = chosen.auth == 1 ? authShortText : authFullText;
            const float settingsW = planSettingsW (chosen);
            rSettingsBtn = {W - pad - settingsW, (topH - 28.f) / 2.f, W - pad, (topH + 28.f) / 2.f};
            const float authW = planAuthW (chosen);
            if (chosen.auth == 3)
                rAuthPill = D2D1_RECT_F {};
            else
                rAuthPill = {rSettingsBtn.left - chosen.authGap - authW, (topH - 28.f) / 2.f,
                             rSettingsBtn.left - chosen.authGap, (topH + 28.f) / 2.f};
            const float authLeft = chosen.auth == 3 ? rSettingsBtn.left : rAuthPill.left;
            const float chosenZoomBtnW = planZoomBtnW (chosen);
            const float chosenZoomValW = planZoomValW (chosen);
            rZoomIn = {authLeft - chosen.zoomGap - chosenZoomBtnW, (topH - zoomBtnH) / 2.f,
                       authLeft - chosen.zoomGap, (topH + zoomBtnH) / 2.f};
            rZoomValue = {rZoomIn.left - 2.f - chosenZoomValW, (topH - 28.f) / 2.f, rZoomIn.left - 2.f,
                          (topH + 28.f) / 2.f};
            rZoomOut = {rZoomValue.left - 2.f - chosenZoomBtnW, (topH - zoomBtnH) / 2.f, rZoomValue.left - 2.f,
                        (topH + zoomBtnH) / 2.f};
            // Page tabs: 解析 | 节拍, sitting between the brand divider and the version label.
            const float tabStart = chosen.showBrand ? (pad + brandW + 12.f + 12.f) : pad;
            const float tabGap = chosen.compactTabs ? 4.f : 6.f;
            const float tabParseW = planTabW (tabParseTextW, chosen);
            const float tabBeatW = planTabW (tabBeatTextW, chosen);
            rTabParse = {tabStart, tabY, tabStart + tabParseW, tabY + tabH};
            rTabBeat = {rTabParse.right + tabGap, tabY, rTabParse.right + tabGap + tabBeatW, tabY + tabH};
            const float gapLeft = rTabBeat.right + (chosen.compactTabs ? 8.f : 12.f);
            const float gapRight = rZoomOut.left - 8.f;
            if (gapLeft + verFullW + 4.f <= gapRight)
            {
                topbarVersionMode = 2;
                topbarVersionText = versionFull;
                rTopVersion = {gapLeft, 0.f, gapLeft + verFullW + 4.f, topH};
            }
            else if (gapLeft + verShortW + 4.f <= gapRight)
            {
                topbarVersionMode = 1;
                topbarVersionText = versionShort;
                rTopVersion = {gapLeft, 0.f, gapLeft + verShortW + 4.f, topH};
            }
            else
            {
                topbarVersionMode = 0;
                topbarVersionText.clear ();
                rTopVersion = D2D1_RECT_F {};
            }
        }

        const float searchTop = topH + 14.f;
        const float rowH = 38.f;
        float y = searchTop + rowH + 12.f;
        if (page == 0)
        {
            IDWriteTextFormat* fPrimary = gfx.Format (12.5f, 700, 4 | 8);
            float parseW = gfx.Measure (L"解析", fPrimary, 200.f).width + 44.f;
            if (parseW < 78.f)
                parseW = 78.f;
            IDWriteTextFormat* fPaste = gfx.Format (11.5f, 600, 4 | 8);
            float pasteW = gfx.Measure (L"粘贴", fPaste, 200.f).width + 32.f;
            if (pasteW < 62.f)
                pasteW = 62.f;
            rParseBtn = {W - pad - parseW, searchTop, W - pad, searchTop + rowH};
            rPasteBtn = {rParseBtn.left - 6.f - pasteW, searchTop, rParseBtn.left - 6.f, searchTop + rowH};
            rLinkBox = {pad, searchTop, rPasteBtn.left - 6.f, searchTop + rowH};
            if (rLinkBox.right - rLinkBox.left < 110.f)
                rLinkBox.right = rLinkBox.left + 110.f;
            const float prefixW = 40.f;
            // Native EDIT fills almost the whole box so the click target is the full URL field; the
            // D2D box hit test (WLinkBox) still covers the prefix strip and the remaining padding.
            rLinkEdit = {rLinkBox.left + prefixW + 2.f, rLinkBox.top + 4.f, rLinkBox.right - 30.f, rLinkBox.bottom - 4.f};
            rClearBtn = {rLinkBox.right - 28.f, searchTop + (rowH - 24.f) / 2.f, rLinkBox.right - 6.f,
                         searchTop + (rowH + 24.f) / 2.f};
        }
        else
        {
            // Beat page has no search row: content starts right under the topbar.
            rParseBtn = rPasteBtn = rLinkBox = rLinkEdit = rClearBtn = D2D1_RECT_F {};
            y = topH + 14.f;
        }
        if (page == 0 && busy)
        {
            const float stripH = 52.f;
            rStatusStrip = {pad, y, W - pad, y + stripH};
            IDWriteTextFormat* fCancel = gfx.Format (11.f, 600, 4 | 8);
            float cancelW = gfx.Measure (L"取消中…", fCancel, 200.f).width + 22.f;
            if (cancelW < 54.f)
                cancelW = 54.f;
            rCancelBtn = {rStatusStrip.right - 12.f - cancelW, rStatusStrip.top + (stripH - 26.f) / 2.f,
                          rStatusStrip.right - 12.f, rStatusStrip.top + (stripH + 26.f) / 2.f};
            rProgressTrack = {rStatusStrip.left + 14.f, rStatusStrip.top + 35.f, rCancelBtn.left - 14.f,
                              rStatusStrip.top + 38.f};
            y += stripH + 10.f;
        }
        else
        {
            rStatusStrip = D2D1_RECT_F {};
            rProgressTrack = D2D1_RECT_F {};
            rCancelBtn = D2D1_RECT_F {};
        }

        if (bannerVisible)
        {
            IDWriteTextFormat* fBanner = gfx.Format (12.f, 400, 1);
            float textW = W - pad * 2.f - 58.f - 36.f;
            if (textW < 80.f)
                textW = 80.f;
            const float textH = bannerText.empty () ? 17.f : gfx.Measure (bannerText, fBanner, textW).height;
            float bannerH = textH + 18.f;
            if (bannerH < 36.f)
                bannerH = 36.f;
            if (bannerH > 150.f)
                bannerH = 150.f;
            rBanner = {pad, y, W - pad, y + bannerH};
            rBannerText = {rBanner.left + 58.f, rBanner.top + 9.f, rBanner.right - 36.f, rBanner.bottom - 9.f};
            rBannerClose = {rBanner.right - 30.f, rBanner.top + 8.f, rBanner.right - 8.f, rBanner.top + 28.f};
            y += bannerH + 10.f;
        }
        else
        {
            rBanner = D2D1_RECT_F {};
            rBannerText = D2D1_RECT_F {};
            rBannerClose = D2D1_RECT_F {};
        }

        const float footerH = 26.f;
        rFooter = {0.f, H - footerH, W, H};
        rFooterStatus = {pad + 12.f, rFooter.top, W * 0.56f, rFooter.bottom};
        rFooterDir = {W * 0.56f, rFooter.top, W - pad, rFooter.bottom};
        const float contentBottom = H - footerH - 12.f;
        const float contentTop = y;
        float avail = contentBottom - contentTop;
        if (avail < 120.f)
            avail = 120.f;

        beatLayoutStacked = false;
        if (page != 1)
        {
            rBeatPanel = rBeatIndex = rBeatSide = rBeatTrack = rBeatBpm = rBeatBpmUnit = rBeatKeyLabel =
                rBeatKeyValue = rBeatStatus = rBeatHint = rBeatCopyBtn = rBeatRetryBtn = D2D1_RECT_F {};
        }
        if (page == 1)
        {
            // --- 节拍页 (beat page): one deck with the BPM / key readout and the copy action ---
            rCard = rCover = rTitle = rArtists = rAlbum = rMeta = rNote = D2D1_RECT_F {};
            rEmptyPanel = rEmptyTitle = rEmptySub = rDropZone = D2D1_RECT_F {};
            // The panel never extends into the opaque footer: contentBottom already leaves a gap
            // above rFooter. Vertical tiers compact rows and finally drop the decorative header
            // (and, if there is still no room, optional rows/buttons) instead of pushing buttons
            // below the footer where they would be hidden yet still clickable (T10 review).
            const float panelBottom = std::max (contentTop + 1.f, contentBottom);
            rBeatPanel = {pad, contentTop, W - pad, panelBottom};
            const float bx0 = rBeatPanel.left + 20.f;
            const float bx1 = rBeatPanel.right - 20.f;
            const float innerW = std::max (40.f, bx1 - bx0);

            // BPM value, BPM unit and the KEY block use measured text widths instead of fixed
            // offsets, so the three areas never overlap at 560 px / 150% zoom. When even the
            // measured row would not fit, the key block moves under the BPM row (stacked).
            IDWriteTextFormat* fBpm = gfx.Format (46.f, 800, 8 | 32);
            IDWriteTextFormat* fUnit = gfx.Format (11.f, 700, 8 | 32);
            IDWriteTextFormat* fKeyLabel = gfx.Format (9.5f, 700, 8 | 32);
            IDWriteTextFormat* fKeyValue = gfx.Format (20.f, 700, 8);
            const std::wstring bpmValue = BpmText ();
            const std::wstring bpmText = bpmValue.empty () ? std::wstring (L"--") : bpmValue;
            const D2D1_SIZE_F bpmMaxM = gfx.Measure (L"888.8", fBpm, 1000.f);
            const D2D1_SIZE_F bpmCurM = gfx.Measure (bpmText, fBpm, 1000.f);
            const float bpmW = std::max (bpmMaxM.width, bpmCurM.width) + 4.f;
            const float bpmRowH = std::max (56.f, std::ceil (std::max (bpmMaxM.height, bpmCurM.height)));
            const float unitW = gfx.Measure (L"BPM", fUnit, 400.f).width + 4.f;
            const float unitH = 18.f;
            const D2D1_SIZE_F keyLabelM = gfx.Measure (L"KEY // 调性", fKeyLabel, 400.f);
            const float keyLabelW = keyLabelM.width + 4.f;
            const float keyLabelH = std::max (14.f, std::ceil (keyLabelM.height));
            const D2D1_SIZE_F keyValueMaxM = gfx.Measure (L"A# 小调", fKeyValue, 400.f);
            const D2D1_SIZE_F keyValueDummyM = gfx.Measure (L"--", fKeyValue, 400.f);
            const float keyValueW = std::max (keyValueMaxM.width, keyValueDummyM.width) + 4.f;
            const float keyValueH = std::max (22.f, std::ceil (keyValueMaxM.height));
            const float bpmUnitGap = 6.f;
            const float keyGapX = 14.f;
            const float bpmRectW = std::min (bpmW, std::max (30.f, innerW - bpmUnitGap - unitW));
            const float keyMinW = std::max (keyLabelW, keyValueW);
            beatLayoutStacked = bpmW + bpmUnitGap + unitW + keyGapX + keyMinW > innerW;

            // Button row widths always fit inside the panel (shrink proportionally on ultra-narrow
            // host windows); the row is later placed inside the visible area above the footer.
            const float btnH = 34.f;
            IDWriteTextFormat* fCopyBtn = gfx.Format (12.5f, 700, 4 | 8);
            IDWriteTextFormat* fRetryBtn = gfx.Format (11.5f, 600, 4 | 8);
            float copyW = std::max (132.f, gfx.Measure (L"已复制 BPM", fCopyBtn, 200.f).width + 44.f);
            float retryW = std::max (96.f, gfx.Measure (L"重新分析", fRetryBtn, 200.f).width + 32.f);
            const float btnGap = std::min (10.f, std::max (0.f, innerW * 0.1f));
            if (copyW + btnGap + retryW > innerW)
            {
                const float availBtn = std::max (0.f, innerW - btnGap);
                const float ratio = copyW / std::max (1.f, copyW + retryW);
                copyW = availBtn * ratio;
                retryW = std::max (0.f, availBtn - copyW);
            }

            auto layoutRows = [&] (bool withHeader, bool compact) {
                const float bpmTop = contentTop + (withHeader ? 62.f : 4.f);
                rBeatBpm = {bx0, bpmTop, bx0 + bpmRectW, bpmTop + bpmRowH};
                const float unitLeft = rBeatBpm.right + bpmUnitGap;
                rBeatBpmUnit = {unitLeft, bpmTop + bpmRowH - 8.f - unitH, std::min (bx1, unitLeft + unitW),
                                bpmTop + bpmRowH - 8.f};
                const float g1 = compact ? 1.f : 2.f;
                const float g2 = compact ? 1.f : 4.f;
                const float g3 = compact ? 1.f : 2.f;
                float keyBottom = rBeatBpm.bottom;
                if (! beatLayoutStacked)
                {
                    const float keyX = rBeatBpmUnit.right + keyGapX;
                    const float keyLabelTop = bpmTop + (compact ? 8.f : 10.f);
                    rBeatKeyLabel = {keyX, keyLabelTop, bx1, keyLabelTop + keyLabelH};
                    const float keyValueTop = rBeatKeyLabel.bottom + g1;
                    rBeatKeyValue = {keyX, keyValueTop, bx1, keyValueTop + keyValueH};
                    keyBottom = std::max (rBeatBpm.bottom, rBeatKeyValue.bottom);
                }
                else
                {
                    const float keyTop = rBeatBpm.bottom + g1;
                    const float rowH = std::max (keyValueH, keyLabelH);
                    if (innerW >= keyLabelW + 8.f + 40.f)
                    {
                        rBeatKeyLabel = {bx0, keyTop + (rowH - keyLabelH), bx0 + keyLabelW, keyTop + rowH};
                        rBeatKeyValue = {rBeatKeyLabel.right + 8.f, keyTop, bx1, keyTop + rowH};
                        keyBottom = std::max (rBeatBpm.bottom, keyTop + rowH);
                    }
                    else
                    {
                        // No room even for label + a readable value side by side: stack them.
                        rBeatKeyLabel = {bx0, keyTop, bx1, keyTop + keyLabelH};
                        const float keyValueTop = rBeatKeyLabel.bottom + g1;
                        rBeatKeyValue = {bx0, keyValueTop, bx1, keyValueTop + keyValueH};
                        keyBottom = rBeatKeyValue.bottom;
                    }
                }
                const float statusTop = keyBottom + g2;
                rBeatStatus = {bx0, statusTop, bx1, statusTop + (compact ? 15.f : 16.f)};
                const float hintTop = rBeatStatus.bottom + g3;
                rBeatHint = {bx0, hintTop, bx1, hintTop + (compact ? 14.f : 15.f)};
            };
            auto tierFits = [&] (bool withHeader, bool compact, float bottomPad) {
                layoutRows (withHeader, compact);
                const float btnTopTry = panelBottom - bottomPad - btnH;
                return rBeatHint.bottom + 4.f <= btnTopTry && rBeatBpm.bottom + 4.f <= btnTopTry;
            };
            bool showHeader = true;
            float bottomPad = 20.f;
            if (tierFits (true, false, bottomPad))
            {
                showHeader = true;
            }
            else if (tierFits (true, true, 8.f))
            {
                showHeader = true;
                bottomPad = 8.f;
            }
            else if (tierFits (false, true, 4.f))
            {
                showHeader = false;
                bottomPad = 4.f;
            }
            else
            {
                // Extremely short content area (e.g. a tall banner at minimum height): keep the
                // BPM/key readout, hide optional rows, and only keep buttons when they still fit
                // above the footer so nothing hidden under the footer can be clicked.
                showHeader = false;
                bottomPad = 4.f;
                layoutRows (false, true);
                rBeatStatus = D2D1_RECT_F {};
                rBeatHint = D2D1_RECT_F {};
            }
            if (showHeader)
            {
                const float idxW =
                    gfx.Measure (L"02 // BEAT & KEY", gfx.Format (10.f, 700, 8 | 32), 300.f).width + 4.f;
                rBeatIndex = {bx0, contentTop + 14.f, bx0 + std::min (idxW, innerW), contentTop + 30.f};
                const float sideW =
                    gfx.Measure (L"LOCAL ANALYSIS", gfx.Format (9.5f, 400, 8 | 16 | 32), 300.f).width + 4.f;
                const float sideLeft = bx1 - sideW;
                rBeatSide = sideLeft >= rBeatIndex.right + 8.f
                                ? D2D1_RECT_F {sideLeft, contentTop + 14.f, bx1, contentTop + 30.f}
                                : D2D1_RECT_F {};
                rBeatTrack = {bx0, contentTop + 34.f, bx1, contentTop + 54.f};
            }
            else
            {
                rBeatIndex = rBeatSide = rBeatTrack = D2D1_RECT_F {};
            }
            const float btnBottom = panelBottom - bottomPad;
            const float btnTop = btnBottom - btnH;
            rBeatCopyBtn = D2D1_RECT_F {};
            rBeatRetryBtn = D2D1_RECT_F {};
            if (btnTop > contentTop && rBeatBpm.bottom + 4.f <= btnTop && copyW > 0.f && retryW > 0.f)
            {
                rBeatCopyBtn = {bx0, btnTop, bx0 + copyW, btnBottom};
                rBeatRetryBtn = {rBeatCopyBtn.right + btnGap, btnTop, rBeatCopyBtn.right + btnGap + retryW,
                                 btnBottom};
            }
        }
        else if (hasTrack)
        {
            rEmptyPanel = D2D1_RECT_F {};
            rEmptyTitle = D2D1_RECT_F {};
            rEmptySub = D2D1_RECT_F {};
            const float coverSize = 112.f;
            IDWriteTextFormat* fTitle = gfx.Format (18.f, 700, 1 | 2);
            const float infoX = pad + 14.f + coverSize + 16.f;
            const float infoW = std::max (120.f, (W - pad - 14.f) - infoX);
            const std::wstring titleText = trTitle.empty () ? L"未知曲目" : trTitle;
            const D2D1_SIZE_F tm = gfx.Measure (titleText, fTitle, infoW);
            float titleH = tm.height;
            if (titleH > 46.f)
                titleH = 46.f;
            if (titleH < 22.f)
                titleH = 22.f;
            float cardH = coverSize + 28.f;
            const float infoH = 16.f + 4.f + titleH + 4.f + 19.f + 2.f + 16.f + 6.f + 20.f +
                                (trQualityNote.empty () ? 0.f : 6.f + 28.f);
            if (infoH + 26.f > cardH)
                cardH = infoH + 26.f;
            if (cardH > avail - 110.f && avail - 110.f > 124.f)
                cardH = avail - 110.f;
            if (cardH < 124.f)
                cardH = 124.f;
            rCard = {pad, contentTop, W - pad, contentTop + cardH};
            const float coverY = rCard.top + std::max (14.f, (cardH - coverSize) * 0.5f);
            rCover = {rCard.left + 14.f, coverY, rCard.left + 14.f + coverSize, coverY + coverSize};
            const float titleTop = rCard.top + 32.f;
            rTitle = {infoX, titleTop, W - pad - 14.f, titleTop + titleH};
            rArtists = {infoX, rTitle.bottom + 4.f, W - pad - 14.f, rTitle.bottom + 4.f + 19.f};
            rAlbum = {infoX, rArtists.bottom + 2.f, W - pad - 14.f, rArtists.bottom + 2.f + 16.f};
            rMeta = {infoX, rAlbum.bottom + 6.f, W - pad - 14.f, rAlbum.bottom + 6.f + 20.f};
            const float noteTop = rMeta.bottom + 5.f;
            const float noteBottom = rCard.bottom - 12.f;
            rNote = {infoX, noteTop, W - pad - 14.f, std::max (noteTop + 14.f, noteBottom)};
            rDropZone = {pad, rCard.bottom + 12.f, W - pad, contentBottom};
        }
        else
        {
            rCard = D2D1_RECT_F {};
            rCover = D2D1_RECT_F {};
            rTitle = D2D1_RECT_F {};
            rArtists = D2D1_RECT_F {};
            rAlbum = D2D1_RECT_F {};
            rMeta = D2D1_RECT_F {};
            rNote = D2D1_RECT_F {};
            const float emptyH = std::min (188.f, std::max (126.f, (avail - 12.f) * 0.47f));
            rEmptyPanel = {pad, contentTop, W - pad, contentTop + emptyH};
            const float tx = rEmptyPanel.left + 20.f;
            const float tr = rEmptyPanel.right - 20.f;
            const float midTop = rEmptyPanel.top + std::max (36.f, (emptyH - 86.f) * 0.5f);
            rEmptyTitle = {tx, midTop, tr, midTop + 26.f};
            rEmptySub = {tx, rEmptyTitle.bottom + 6.f, tr, rEmptyTitle.bottom + 42.f};
            rDropZone = {pad, rEmptyPanel.bottom + 12.f, W - pad, contentBottom};
        }
        if (page == 0 && rDropZone.bottom < rDropZone.top + 72.f)
            rDropZone.bottom = rDropZone.top + 72.f;

        // drawer (fully open base coordinates)
        drawerWidth = std::min (346.f, W * 0.88f);
        const float dx = W - drawerWidth;
        rDrawerHeader = {dx, 0.f, W, 48.f};
        rDrawerTitle = {dx + 18.f, 0.f, W - 84.f, 48.f};
        IDWriteTextFormat* fClose = gfx.Format (11.f, 600, 4 | 8);
        const float closeW = std::max (52.f, gfx.Measure (L"关闭", fClose, 100.f).width + 22.f);
        rDrawerClose = {W - 16.f - closeW, (48.f - 26.f) / 2.f, W - 16.f, (48.f + 26.f) / 2.f};

        IDWriteTextFormat* fHint = gfx.Format (10.5f, 400, 1);
        IDWriteTextFormat* fMono = gfx.Format (10.5f, 400, 1 | 32);
        const float bx = dx + 18.f;
        const float bw = drawerWidth - 36.f;
        const float labelH = 16.f;
        float by = 48.f + 16.f;

        IDWriteTextFormat* fQrBtn = gfx.Format (10.5f, 600, 4 | 8);
        const float qrBtnW = std::max (72.f, gfx.Measure (L"刷新二维码", fQrBtn, 200.f).width + 24.f);
        const float qrBtnH = 22.f;
        rQrBtn = {bx + bw - qrBtnW, by + (labelH - qrBtnH) * 0.5f, bx + bw, by + (labelH + qrBtnH) * 0.5f};
        rCookieLabel = {bx, by, rQrBtn.left - 8.f, by + labelH};
        by += labelH + 6.f;
        rCookieBox = {bx, by, bx + bw, by + 84.f};
        rCookieEdit = {bx + 10.f, by + 8.f, bx + bw - 10.f, by + 84.f - 8.f};
        by += 84.f + 6.f;
        const float ch = gfx.Measure (cookieHint, fHint, bw).height;
        rCookieHint = {bx, by, bx + bw, by + ch};
        by += ch + 12.f;

        // QR login block (only when a QR flow is active): QR image + status, or status alone.
        rQrBox = rQrText = rQrStatus = rQrCookieBtn = D2D1_RECT_F {};
        if (qrState != QrState::Idle)
        {
            IDWriteTextFormat* fQrStatus = gfx.Format (11.5f, 600, 1);
            IDWriteTextFormat* fQrDetail = gfx.Format (10.5f, 400, 1);
            if (! qrMatrix.empty ())
            {
                const float qrSize = 144.f;
                const float textW = std::max (48.f, bw - qrSize - 12.f);
                const float statusH = std::max (16.f, gfx.Measure (qrStatus, fQrStatus, textW).height);
                const float detailH = std::max (16.f, gfx.Measure (qrDetail, fQrDetail, textW).height);
                const float rowH = std::max (qrSize, statusH + 4.f + detailH);
                rQrBox = {bx, by, bx + qrSize, by + qrSize};
                rQrText = {rQrBox.right + 12.f, by, bx + bw, by + rowH};
                by += rowH + 10.f;
            }
            else
            {
                const float statusH = std::max (16.f, gfx.Measure (qrStatus, fQrStatus, bw).height);
                const float detailH = std::max (16.f, gfx.Measure (qrDetail, fQrDetail, bw).height);
                rQrStatus = {bx, by, bx + bw, by + statusH + 4.f + detailH};
                by += statusH + 4.f + detailH + 12.f;
            }
            if (qrState == QrState::Error && qrRiskControl)
            {
                IDWriteTextFormat* fQrCookie = gfx.Format (11.f, 600, 4 | 8);
                const float labelW = gfx.Measure (L"改用粘贴 Cookie", fQrCookie, bw).width;
                const float btnW = std::min (bw, std::max (140.f, labelW + 28.f));
                rQrCookieBtn = {bx, by, bx + btnW, by + 30.f};
                by += 30.f + 12.f;
            }
        }
        by += 4.f;

        rQualityLabel = {bx, by, bx + bw, by + labelH};
        by += labelH + 6.f;
        rQualityCombo = {bx, by, bx + bw, by + kComboClosedHeightDip};
        by += kComboClosedHeightDip + 6.f;
        const float qh = gfx.Measure (qualityHint, fHint, bw).height;
        rQualityHint = {bx, by, bx + bw, by + qh};
        by += qh + 16.f;

        rDataLabel = {bx, by, bx + bw, by + labelH};
        by += labelH + 6.f;
        const float dataH = std::max (30.f, gfx.Measure (dataDir, fMono, bw - 18.f).height + 14.f);
        rDataBox = {bx, by, bx + bw, by + dataH};
        by += dataH + 6.f;
        const float dataNoteH = dataDirNote.empty () ? 0.f : std::max (14.f, gfx.Measure (dataDirNote, fHint, bw).height);
        rDataNote = {bx, by, bx + bw, by + dataNoteH};
        by += dataNoteH + 16.f;

        // 04 版本与更新 (after 03 runtime dir, before the bottom Save / Clear row)
        rUpdateLabel = {bx, by, bx + bw, by + labelH};
        IDWriteTextFormat* fUpdateVer = gfx.Format (10.5f, 400, 8 | 16);
        const float verTextW = gfx.Measure (updateVersionText, fUpdateVer, bw).width + 4.f;
        rUpdateVersion = {std::max (bx, bx + bw - verTextW), by, bx + bw, by + labelH};
        by += labelH + 6.f;
        IDWriteTextFormat* fUpdateStatus = gfx.Format (10.5f, 400, 1);
        updateStatusShown = FitStatusText (updateStatus, fUpdateStatus, bw, 34.f);
        const float updStatusH = std::max (16.f, gfx.Measure (updateStatusShown, fUpdateStatus, bw).height);
        rUpdateStatus = {bx, by, bx + bw, by + updStatusH};
        by += updStatusH + 8.f;
        const float updBtnW = std::min (bw, std::max (120.f, (bw - 10.f) * 0.56f));
        rUpdateBtn = {bx, by, bx + updBtnW, by + 34.f};
        by += 34.f + 16.f;
        rSaveBtn = {bx, by, bx + (bw - 10.f) * 0.56f, by + 34.f};
        rClearCacheBtn = {rSaveBtn.right + 10.f, by, bx + bw, by + 34.f};
        by += 34.f + 10.f;
        float saveH = 16.f;
        if (! saveStatus.empty ())
            saveH = std::max (16.f, gfx.Measure (saveStatus, gfx.Format (11.f, 400, 1), bw).height);
        rSaveStatus = {bx, by, bx + bw, by + saveH};
        by += saveH + 12.f;
        // Fixed credit row at the bottom of the drawer body (scrolls with the rest of the content).
        rFontHint = {bx, by, bx + bw, by + 16.f};
        by += 16.f + 18.f;
        // Snap the scroll range and offset to whole device pixels: a fractional drawerScroll moves
        // every D2D glyph run to a new sub-pixel phase on each wheel tick (DirectWrite re-rasterizes
        // the drawer text) and puts the rounded native children out of step with the D2D preview.
        const float snapScale = scale > 0.f ? scale : 1.f;
        drawerScrollMax = std::round (std::max (0.f, by - H) * snapScale) / snapScale;
        if (drawerScroll > drawerScrollMax)
            drawerScroll = drawerScrollMax;
        if (drawerScroll < 0.f)
            drawerScroll = 0.f;
        drawerScroll = std::round (drawerScroll * snapScale) / snapScale;
    }

    // Clamps a drawer scroll offset to the scroll range and snaps it to whole device pixels (kept in
    // sync with the snapping ComputeLayout applies to drawerScrollMax).
    float DrawerScrollSnapped (float value) const
    {
        const float s = scale > 0.f ? scale : 1.f;
        return std::round (std::clamp (value, 0.f, drawerScrollMax) * s) / s;
    }

    void MoveDip (HWND ctl, const D2D1_RECT_F& r, int heightOverridePx = -1)
    {
        if (! ctl)
            return;
        const int x = static_cast<int> (std::lround (r.left * scale));
        const int y = static_cast<int> (std::lround (r.top * scale));
        int w = static_cast<int> (std::lround ((r.right - r.left) * scale));
        int h = heightOverridePx > 0 ? heightOverridePx
                                     : static_cast<int> (std::lround ((r.bottom - r.top) * scale));
        if (w < 4)
            w = 4;
        if (h < 4)
            h = 4;
        // Only touch the native child when its pixel rectangle really changes: an identical
        // SetWindowPos still sends WM_WINDOWPOSCHANGED and repaints the control, and UpdateChildren
        // runs on every status/timer/scroll/layout tick.
        if (hwnd)
        {
            RECT cur {};
            if (GetWindowRect (ctl, &cur))
            {
                int expectedOuterH = h;
                if (ctl == comboQuality &&
                    SendMessageW (ctl, CB_GETDROPPEDSTATE, 0, 0) == 0)
                {
                    // A closed ComboBox ignores SetWindowPos height and keeps its current outer
                    // height (itemH(-1) + frame, e.g. 40px for 34px itemH at 96 dpi).
                    expectedOuterH = cur.bottom - cur.top;
                }
                POINT origin {0, 0};
                if (ClientToScreen (hwnd, &origin) && cur.left - origin.x == x && cur.top - origin.y == y &&
                    cur.right - cur.left == w && cur.bottom - cur.top == expectedOuterH)
                    return;
            }
        }
        SetWindowPos (ctl, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    HFONT MakeFont (const std::wstring& family, float sizeDip, bool bold)
    {
        LOGFONTW lf {};
        lf.lfHeight = -MulDiv (static_cast<int> (std::lround (sizeDip)), static_cast<int> (std::lround (EffDpi ())), 96);
        if (lf.lfHeight == 0)
            lf.lfHeight = -12;
        lf.lfWeight = bold ? FW_BOLD : FW_NORMAL;
        lf.lfCharSet = DEFAULT_CHARSET;
        lf.lfQuality = CLEARTYPE_QUALITY;
        wcsncpy (lf.lfFaceName, family.c_str (), LF_FACESIZE - 1);
        return CreateFontIndirectW (&lf);
    }

    void ApplyFonts ()
    {
        // Every UI face is the embedded MiSans Bold (registered with GDI in Create before any
        // HFONT is created); the legacy config.font field is neither read nor written.
        if (fontUi)
            DeleteObject (fontUi);
        if (fontMono)
            DeleteObject (fontMono);
        fontUi = MakeFont (L"MiSans", 13.f, true);
        fontMono = MakeFont (L"MiSans", 11.f, true);
        if (editLink)
        {
            linkFmtRectPx = {0, 0, 0, 0}; // the measured line height changed: recompute the format rect
            SendMessageW (editLink, WM_SETFONT, reinterpret_cast<WPARAM> (fontUi), TRUE);
        }
        if (editCookie)
            SendMessageW (editCookie, WM_SETFONT, reinterpret_cast<WPARAM> (fontUi), TRUE);
        if (comboQuality)
            SendMessageW (comboQuality, WM_SETFONT, reinterpret_cast<WPARAM> (fontUi), TRUE);
        Log (L"event=font-family resolved=" + gfx.ResolvedFamily () +
             L" weight=" + std::to_wstring (gfx.ResolvedWeight ()) + L" requested=(unified)");
    }

    void PopulateCombos ()
    {
        if (comboQuality)
        {
            int sel = 0;
            if (config.quality == L"exhigh")
                sel = 1;
            else if (config.quality == L"standard")
                sel = 2;
            SendMessageW (comboQuality, CB_SETCURSEL, static_cast<WPARAM> (sel), 0);
        }
    }

    bool DrawerControlsReady () const
    {
        return settingsOpen && ! animating && drawerAnim >= 0.999f;
    }

    std::wstring ComboCurrentText (HWND ctl) const
    {
        if (! ctl)
            return {};
        const int cur = static_cast<int> (SendMessageW (ctl, CB_GETCURSEL, 0, 0));
        if (cur < 0)
            return {};
        wchar_t buf[512] {};
        const int n = static_cast<int> (
            SendMessageW (ctl, CB_GETLBTEXT, static_cast<WPARAM> (cur), reinterpret_cast<LPARAM> (buf)));
        return n > 0 ? std::wstring (buf, static_cast<size_t> (n)) : std::wstring ();
    }

    // The URL EDIT is a native child window: Windows paints it above the parent's Direct2D frame,
    // and WS_CLIPCHILDREN keeps the parent from repainting the child's window rect at all. So a
    // window region (or any clipping) left the EDIT's old pixels sitting on top of the drawer and
    // hid its content behind the URL box. Hide the control for the whole drawer lifetime instead
    // and have RenderSearch paint the same box text in Direct2D (the drawer is drawn after it).
    bool DrawerHidesLinkEdit () const
    {
        return page == 0 && (animating || drawerAnim > 0.001f);
    }

    bool FocusInControl (HWND ctl) const
    {
        if (! ctl)
            return false;
        const HWND focus = GetFocus ();
        if (! focus)
            return false;
        if (focus == ctl || IsChild (ctl, focus) || GetWindow (focus, GW_OWNER) == ctl)
            return true;
        if (ctl == comboQuality)
        {
            COMBOBOXINFO info {};
            info.cbSize = sizeof (info);
            if (SendMessageW (ctl, CB_GETCOMBOBOXINFO, 0, reinterpret_cast<LPARAM> (&info)) && info.hwndList &&
                (focus == info.hwndList || IsChild (info.hwndList, focus)))
                return true;
        }
        return false;
    }

    bool FocusInDrawerControls () const
    {
        return FocusInControl (editCookie) || FocusInControl (comboQuality);
    }

    void ReturnDrawerFocusToPlugin ()
    {
        if (page == 0 && editLink && (GetWindowLongPtrW (editLink, GWL_STYLE) & WS_VISIBLE) != 0 && ! DrawerHidesLinkEdit ())
            SetFocus (editLink);
        else if (hwnd)
            SetFocus (hwnd);
    }

    void UpdateChildren ()
    {
        if (! hwnd || ! initialized)
            return;
        EnsureLayout ();
        const bool linkVisible = page == 0 && ! DrawerHidesLinkEdit ();
        if (editLink)
        {
            if (! linkVisible)
            {
                if ((GetWindowLongPtrW (editLink, GWL_STYLE) & WS_VISIBLE) != 0)
                {
                    // Hiding the focused control would hand focus to an arbitrary window.
                    if (GetFocus () == editLink)
                        SetFocus (hwnd);
                    ShowWindow (editLink, SW_HIDE);
                }
            }
            else
            {
                MoveDip (editLink, rLinkEdit);
                ApplyLinkEditFormatting ();
                if ((GetWindowLongPtrW (editLink, GWL_STYLE) & WS_VISIBLE) == 0)
                    ShowWindow (editLink, SW_SHOW);
            }
        }
        const bool showDrawer = DrawerControlsReady ();
        auto place = [&] (HWND ctl, const D2D1_RECT_F& base, bool expanded)
        {
            if (! ctl)
                return;
            D2D1_RECT_F r = base;
            r.top -= drawerScroll;
            r.bottom -= drawerScroll;
            // Show native children only when their full base rectangle lies inside the drawer body
            // (below the header's bottom edge and above the window bottom). Partially exposed controls
            // are hidden so they can never cover the title bar / close button; D2D previews paint inside bodyClip.
            const bool visible =
                showDrawer && r.top >= rDrawerHeader.bottom - 1e-4f && r.bottom <= H + 1e-4f;
            if (! visible)
            {
                if (FocusInControl (ctl))
                    ReturnDrawerFocusToPlugin ();
                ShowWindow (ctl, SW_HIDE);
                CollapseCombo (ctl);
                return;
            }
            int hOverride = -1;
            if (expanded)
                hOverride = static_cast<int> (std::lround ((r.bottom - r.top) * scale)) +
                            static_cast<int> (std::lround (kComboDropExtraHeightDip * scale));
            MoveDip (ctl, r, hOverride);
            if ((GetWindowLongPtrW (ctl, GWL_STYLE) & WS_VISIBLE) == 0)
                ShowWindow (ctl, SW_SHOW);
        };
        place (editCookie, rCookieEdit, false);
        place (comboQuality, rQualityCombo, comboExpandedQuality);
    }

    void ExpandCombo (HWND ctl)
    {
        if (! ctl || ! hwnd)
            return;
        bool* flag = nullptr;
        if (ctl == comboQuality)
            flag = &comboExpandedQuality;
        if (! flag || *flag)
            return;
        *flag = true;
        InstallComboListHook (ctl);
        RECT rc {};
        GetWindowRect (ctl, &rc);
        const int w = rc.right - rc.left;
        const int closedH = static_cast<int> (std::lround (kComboClosedHeightDip * scale));
        SetWindowPos (ctl, nullptr, 0, 0, w, closedH + static_cast<int> (std::lround (kComboDropExtraHeightDip * scale)),
                      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // The native ComboBox dropdown does not scroll its list on WM_MOUSEWHEEL (the wheel goes to the
    // focused combo and selects in the closed field instead). Scroll the open list explicitly.
    void ScrollComboList (HWND ctl, int delta)
    {
        if (! ctl || delta == 0)
            return;
        COMBOBOXINFO info {};
        info.cbSize = sizeof (info);
        if (! SendMessageW (ctl, CB_GETCOMBOBOXINFO, 0, reinterpret_cast<LPARAM> (&info)) || ! info.hwndList)
            return;
        const int count = static_cast<int> (SendMessageW (info.hwndList, LB_GETCOUNT, 0, 0));
        if (count <= 0)
            return;
        const int top = static_cast<int> (SendMessageW (info.hwndList, LB_GETTOPINDEX, 0, 0));
        int itemH = static_cast<int> (SendMessageW (info.hwndList, LB_GETITEMHEIGHT, 0, 0));
        if (itemH <= 0)
            itemH = std::max (1, static_cast<int> (std::lround (kComboItemHeightDip * scale)));
        RECT rc {};
        GetClientRect (info.hwndList, &rc);
        const int visible = std::max (1, static_cast<int> (rc.bottom - rc.top) / itemH);
        int steps = delta / WHEEL_DELTA;
        if (steps == 0)
            steps = delta > 0 ? 1 : -1;
        const int perStep = std::max (1, std::min (3, visible / 3));
        const int maxTop = std::max (0, count - visible);
        const int next = std::clamp (top - steps * perStep, 0, maxTop);
        if (next == top)
            return;
        SendMessageW (info.hwndList, LB_SETTOPINDEX, static_cast<WPARAM> (next), 0);
        InvalidateRect (info.hwndList, nullptr, FALSE);
    }

    void InstallComboListHook (HWND combo)
    {
        if (! combo)
            return;
        WNDPROC* slot = nullptr;
        if (combo == comboQuality)
            slot = &comboQualityListProc;
        if (! slot)
            return;
        COMBOBOXINFO info {};
        info.cbSize = sizeof (info);
        if (! SendMessageW (combo, CB_GETCOMBOBOXINFO, 0, reinterpret_cast<LPARAM> (&info)) || ! info.hwndList)
            return;
        if (GetPropW (info.hwndList, kPropName) == this)
            return;
        SetPropW (info.hwndList, kPropName, this);
        SetPropW (info.hwndList, kPropComboCtl, combo);
        *slot = reinterpret_cast<WNDPROC> (
            SetWindowLongPtrW (info.hwndList, GWLP_WNDPROC, reinterpret_cast<LONG_PTR> (&Impl::ComboListProc)));
    }

    void CollapseCombo (HWND ctl)
    {
        if (! ctl || ! hwnd)
            return;
        bool* flag = nullptr;
        if (ctl == comboQuality)
            flag = &comboExpandedQuality;
        if (! flag || ! *flag)
            return;
        *flag = false;
        RECT rc {};
        GetWindowRect (ctl, &rc);
        const int w = rc.right - rc.left;
        const int closedH = static_cast<int> (std::lround (kComboClosedHeightDip * scale));
        SetWindowPos (ctl, nullptr, 0, 0, w, closedH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    bool CreateControls ()
    {
        const HINSTANCE inst = reinterpret_cast<HINSTANCE> (ModuleForCode (reinterpret_cast<const void*> (&kPropName)));
        // ES_MULTILINE + ES_AUTOHSCROLL gives a single horizontally-scrolling line whose vertical
        // position can be centered via EM_SETRECTNP (single-line EDIT always paints top-aligned).
        editLink = CreateWindowExW (0, L"EDIT", L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_AUTOHSCROLL | ES_LEFT, 0, 0, 10,
                                    10, hwnd, reinterpret_cast<HMENU> (static_cast<INT_PTR> (kIdLink)), inst, nullptr);
        // No WS_VSCROLL: the native scrollbar is the light system themed bar sitting inside the dark
        // drawer box, and the D2D preview that stands in while the box is hidden never had one.
        // ES_AUTOVSCROLL still scrolls the caret into view from the keyboard; the wheel scrolls the
        // drawer (the subclass forwards WM_MOUSEWHEEL) exactly as before.
        editCookie = CreateWindowExW (0, L"EDIT", L"",
                                      WS_CHILD | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_LEFT,
                                      0, 0, 10, 10, hwnd, reinterpret_cast<HMENU> (static_cast<INT_PTR> (kIdCookie)), inst,
                                      nullptr);
        comboQuality = CreateWindowExW (0, L"COMBOBOX", L"",
                                        WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS | CBS_DROPDOWNLIST |
                                            CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
                                        0, 0, 100, 200, hwnd, reinterpret_cast<HMENU> (static_cast<INT_PTR> (kIdQuality)),
                                        inst, nullptr);
        if (! editLink || ! editCookie || ! comboQuality)
            return false;
        SendMessageW (editCookie, EM_SETLIMITTEXT, 8192, 0);
        const wchar_t* qualityItems[] = {L"无损 FLAC（优先，需黑胶 VIP）", L"320k MP3", L"128k MP3"};
        SendMessageW (comboQuality, kCbSetMinVisible, kComboMinVisibleItems, 0);
        for (const wchar_t* item : qualityItems)
            SendMessageW (comboQuality, CB_ADDSTRING, 0, reinterpret_cast<LPARAM> (item));
        ApplyControlMetrics ();

        editLinkProc = reinterpret_cast<WNDPROC> (
            SetWindowLongPtrW (editLink, GWLP_WNDPROC, reinterpret_cast<LONG_PTR> (&Impl::SubclassProc)));
        editCookieProc = reinterpret_cast<WNDPROC> (
            SetWindowLongPtrW (editCookie, GWLP_WNDPROC, reinterpret_cast<LONG_PTR> (&Impl::SubclassProc)));
        comboQualityProc = reinterpret_cast<WNDPROC> (
            SetWindowLongPtrW (comboQuality, GWLP_WNDPROC, reinterpret_cast<LONG_PTR> (&Impl::SubclassProc)));
        SetPropW (editLink, kPropName, this);
        SetPropW (editCookie, kPropName, this);
        SetPropW (comboQuality, kPropName, this);
        return true;
    }

    int HitTest (float x, float y) const
    {
        if (drawerAnim > 0.02f)
        {
            const float dx = W - drawerWidth * drawerAnim;
            if (x < dx)
                return WScrim;
            if (InRect (D2D1_RECT_F {dx, 0.f, dx + drawerWidth, 48.f}, x, y))
            {
                D2D1_RECT_F closeR = rDrawerClose;
                const float delta = dx - (W - drawerWidth);
                closeR.left += delta;
                closeR.right += delta;
                if (InRect (closeR, x, y))
                    return WSettingsClose;
                return WNone;
            }
            const float delta = dx - (W - drawerWidth);
            auto drawerRect = [&] (const D2D1_RECT_F& base)
            {
                D2D1_RECT_F r = base;
                r.left += delta;
                r.right += delta;
                r.top -= drawerScroll;
                r.bottom -= drawerScroll;
                return r;
            };
            if (y < rDrawerHeader.bottom - 1e-4f || y > H + 1e-4f)
                return WNone;
            auto bodyBtnVisible = [&] (const D2D1_RECT_F& r) {
                const D2D1_RECT_F sr = drawerRect (r);
                return sr.right > sr.left && sr.top >= rDrawerHeader.bottom - 1e-4f && sr.bottom <= H + 1e-4f;
            };
            if (bodyBtnVisible (rUpdateBtn) && InRect (drawerRect (rUpdateBtn), x, y) && UpdateButtonEnabled ())
                return WUpdateAction;
            if (bodyBtnVisible (rSaveBtn) && InRect (drawerRect (rSaveBtn), x, y))
                return WSave;
            if (bodyBtnVisible (rClearCacheBtn) && InRect (drawerRect (rClearCacheBtn), x, y))
                return WClearCache;
            if (bodyBtnVisible (rQrBtn) && InRect (drawerRect (rQrBtn), x, y) && qrState != QrState::Loading)
                return WQrLogin;
            if (qrState == QrState::Error && qrRiskControl && rQrCookieBtn.right > rQrCookieBtn.left)
            {
                const D2D1_RECT_F cb = drawerRect (rQrCookieBtn);
                if (InRect (cb, x, y) && cb.top >= rDrawerHeader.bottom - 1e-4f && cb.bottom <= H + 1e-4f)
                    return WQrCookieGuide;
            }
            if (DrawerControlsReady () && editCookie && IsWindowVisible (editCookie) &&
                InRect (drawerRect (rCookieBox), x, y))
                return WCookieBox;
            return WNone;
        }
        // The opaque footer is painted after the page content: anything below its top edge is
        // hidden and must never trigger the button underneath it (T10 review).
        if (y >= rFooter.top)
            return WNone;
        // Hit-test order matches the topbar paint z-order (settings painted last, then zoom
        // stepper, then tabs); ComputeLayout also keeps those rectangles disjoint (T10).
        if (InRect (rSettingsBtn, x, y))
            return WSettings;
        if (InRect (rZoomIn, x, y) && config.zoom < kZoomMax)
            return WZoomIn;
        if (InRect (rZoomOut, x, y) && config.zoom > kZoomMin)
            return WZoomOut;
        if (InRect (rTabParse, x, y) && page != 0)
            return WTabParse;
        if (InRect (rTabBeat, x, y) && page != 1)
            return WTabBeat;
        if (page == 0)
        {
            if (InRect (rParseBtn, x, y) && ! busy)
                return WParse;
            if (InRect (rPasteBtn, x, y))
                return WPaste;
            if (InRect (rClearBtn, x, y) && LinkHasText ())
                return WClear;
            if (InRect (rLinkBox, x, y))
                return WLinkBox;
            if (busy && InRect (rCancelBtn, x, y) && ! cancelPending)
                return WCancel;
        }
        else
        {
            if (rBeatCopyBtn.right > rBeatCopyBtn.left && InRect (rBeatCopyBtn, x, y) &&
                beatState == BeatState::Done)
                return WBeatCopy;
            if (rBeatRetryBtn.right > rBeatRetryBtn.left && InRect (rBeatRetryBtn, x, y) && hasTrack &&
                trCacheReady && ! trFilePath.empty () && beatState != BeatState::Running)
                return WBeatRetry;
        }
        if (bannerVisible && InRect (rBannerClose, x, y))
            return WBannerClose;
        if (page == 0 && trCacheReady && hasTrack && ! trFilePath.empty () && ! dragging &&
            InRect (rDropZone, x, y))
            return WDrop;
        return WNone;
    }

    int CursorFor (float x, float y)
    {
        EnsureLayout ();
        const int w = HitTest (x, y);
        if (w == WLinkBox || w == WCookieBox)
            return 2;
        return w == WNone ? 0 : 1;
    }

    static LRESULT CALLBACK SubclassProc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK ComboListProc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK WndProc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    bool Create (HWND parent, int widthPx, int heightPx);
    bool Destroy ();
    void ShutdownCore (bool destroyWindow);
    void OnWindowDestroyed (HWND window);
    void CompleteDeferredDestroy ();
    void Resize (int widthPx, int heightPx);
    void Focus ();

    void HandleEscape ();
    void ShowBanner (int level, const std::wstring& text);
    void HideBanner ();

    void StartResolve ();
    void CancelResolve ();
    void PasteLinkAction ();
    void FocusEditAt (HWND ctl, const D2D1_RECT_F& editRect, float x, float y);
    void OnFetchStage (const std::wstring& stageName);
    void OnFetchProgress (uint64_t gotBytes, uint64_t totalBytes);
    void OnFetchResult (Fetch::Result&& result);
    // Drops the currently resolved track (used when a VIP/preview-limited resolve fails, so the
    // drop zone cannot stay active for audio the current request was not allowed to play).
    void ClearTrack (bool notifyStore = true);
    void StartCover ();
    void OnWorker (WorkerMsg* msg);
    void SyncProjectStateToStore ();
    void ApplyProjectStateToUi (const ProjectState& s);
    void ApplyProjectStateFromStore ();
    void LogProjectStateInfo ();

    void OpenSettings ();
    void CloseSettings ();
    void StartDrawerAnim (float target);
    void FinishDrawerTimer ();
    void SaveSettingsAction ();
    void ClearCacheAction ();
    void ApplyZoom (int deltaSteps, bool persist = true);
    void AdoptMergedConfig (const Config& merged);
    void SetCookieEditText (const std::wstring& text);

    void StartDrag ();
    void CompleteDrag (HRESULT hr, DWORD effect);
    bool ValidateDropFile (std::wstring& outPath);
    void CopyDropFileToClipboard ();
    void UpdateHover (float x, float y);
    void OnLButtonDown (float x, float y);
    void OnLButtonUp (float x, float y);
    void SwitchPage (int newPage);
    void CancelAnalysisAndReset ();
    void StartAnalysis (bool force);
    void CopyBpmAction ();
    std::wstring BpmText () const;
    void LogBeatPage ();
    void StartQrLogin ();
    void StopQrThread (bool waitForExit);
    static void RunQrThread (std::shared_ptr<QrContext> ctx, std::weak_ptr<QrContext> previous);
    void DrainQrPending ();
    void ResetQrState ();
    void OnQrMessage (QrMsg* msg);
    void ApplyQrConfirmed (const std::wstring& rawCookie);
    void FocusCookieFromGuide ();
    bool UpdateButtonEnabled () const;
    std::wstring UpdateButtonLabel () const;
    std::wstring UpdateStatusForProgress () const;
    std::wstring FitStatusText (const std::wstring& text, IDWriteTextFormat* fmt, float width, float maxHeight);
    void StartUpdateCheck ();
    void CancelUpdateDownload ();
    void InstallUpdateAction ();
    void UpdateButtonAction ();
    void StopUpdateThread (bool waitForExit);
    static void RunUpdateThread (std::shared_ptr<UpdateContext> ctx, std::wstring dataDir, std::wstring currentVersion);
    void DrainUpdatePending ();
    void OnUpdateMessage (UpdateMsg* msg);
    void LogLayoutMetrics ();
    void LogLayoutRects ();
    void ApplyFontTest (const std::wstring& family);
    void OnMouseMove (float x, float y);
    void OnMouseLeave ();
    void OnMouseWheel (int delta);
    void OnCommand (int id, int code, HWND ctl);
    LRESULT OnCtlColor (HDC hdc, HWND ctl, bool listBox);
    void PaintComboField (HDC hdc, const RECT& rc, HWND ctl);
    void PaintComboFieldGdi (HDC hdc, const RECT& rc, HWND ctl);
    bool EnsureComboFieldCache (int wPx, int hPx);
    void ReleaseComboFieldCache ();
    bool OnDrawItem (const DRAWITEMSTRUCT* dis);
    bool OnMeasureItem (MEASUREITEMSTRUCT* mis);
    void OnTimer (UINT_PTR id);
    void OnPaint ();
    HRESULT RenderMainFrame ();
    bool FinishMainDraw (HRESULT hr);
    void ReleaseMainRenderResources ();
    LRESULT SampleMainCoverPixelsForTest (int profile);
    void OnSize (int w, int h);
    void OnDpiChanged (UINT newDpi);

    void Render (ID2D1RenderTarget* rt);
    void RenderTopbar (ID2D1RenderTarget* rt);
    void RenderSearch (ID2D1RenderTarget* rt);
    void RenderStatus (ID2D1RenderTarget* rt);
    void RenderBanner (ID2D1RenderTarget* rt);
    void RenderEmpty (ID2D1RenderTarget* rt);
    void RenderCard (ID2D1RenderTarget* rt);
    void RenderDropZone (ID2D1RenderTarget* rt);
    void RenderFooter (ID2D1RenderTarget* rt);
    void RenderDrawer (ID2D1RenderTarget* rt);
    void WriteSnapshot ();
    void RenderBeat (ID2D1RenderTarget* rt);
};

namespace {

std::wstring Hex32 (unsigned long value)
{
    wchar_t buf[16];
    std::swprintf (buf, 16, L"%08lX", value);
    return std::wstring (buf);
}

int MouseX (LPARAM lp)
{
    return static_cast<int> (static_cast<short> (LOWORD (lp)));
}

int MouseY (LPARAM lp)
{
    return static_cast<int> (static_cast<short> (HIWORD (lp)));
}


} // namespace

LRESULT CALLBACK NativeUi::Impl::KeyboardHookProc (int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION && (lp & 0x80000000LL) == 0)
    {
        for (Impl* candidate : HookOwners ())
            if (candidate)
                candidate->ClearImePassThrough ();
        const HWND focus = GetFocus ();
        Impl* owner = nullptr;
        if (focus)
        {
            for (Impl* candidate : HookOwners ())
            {
                if (candidate && (focus == candidate->editLink || focus == candidate->editCookie))
                {
                    owner = candidate;
                    break;
                }
            }
        }
        // Shared shortcut decision/execution with SubclassProc; modifier state comes only from
        // the synchronous thread key state (GetKeyState), never from manually tracked booleans.
        if (owner)
        {
            if ((wp == VK_BACK || wp == VK_RETURN) && (GetKeyState (VK_CONTROL) & 0x8000) == 0 &&
                (GetKeyState (VK_MENU) & 0x8000) == 0 && owner->IsImeComposing (focus))
            {
                // TranslateMessage lets the IME consume the key and end composition before
                // DispatchMessage runs SubclassProc; remember the pass-through decision once.
                owner->imePassThroughHwnd = focus;
                owner->imePassThroughVk = wp;
                return CallNextHookEx (HookHandle (), code, wp, lp);
            }
            if (owner->HandleEditShortcutForFocus (focus, wp, lp, true))
                return 1; // swallow so the host's accelerator/hotkey pass never receives the key-down
        }
    }
    return CallNextHookEx (HookHandle (), code, wp, lp);
}

void NativeUi::Impl::InstallKeyboardHook ()
{
    auto& owners = HookOwners ();
    if (std::find (owners.begin (), owners.end (), this) == owners.end ())
        owners.push_back (this);
    if (! HookHandle ())
    {
        HookHandle () = SetWindowsHookExW (WH_KEYBOARD, reinterpret_cast<HOOKPROC> (&Impl::KeyboardHookProc), nullptr,
                                           GetCurrentThreadId ());
        Log (std::wstring (L"event=keyboard-hook ok=") + (HookHandle () ? L"1" : L"0") +
             (HookHandle () ? L"" : L" err=" + std::to_wstring (GetLastError ())));
    }
}

void NativeUi::Impl::UninstallKeyboardHook ()
{
    auto& owners = HookOwners ();
    owners.erase (std::remove (owners.begin (), owners.end (), this), owners.end ());
    if (owners.empty () && HookHandle ())
    {
        UnhookWindowsHookEx (HookHandle ());
        HookHandle () = nullptr;
    }
}

bool NativeUi::Impl::Create (HWND parent, int widthPx, int heightPx)
{
    if (hwnd)
        return true;
    if (! parent || widthPx <= 0 || heightPx <= 0)
        return false;
    pxW = widthPx;
    pxH = heightPx;
    config = Config::Load ();
    dataDir = Runtime::DataDir ().wstring ();
    {
        const std::wstring envDataDir = Runtime::EnvString (L"NETMUSIC_DATA_DIR");
        const bool writable = Runtime::DataDirWritable ();
        dataDirWarn = false;
        if (! writable)
        {
            dataDirNote = L"目录不可写：登录态、缓存与日志可能无法保存";
            dataDirWarn = true;
        }
        else if (! envDataDir.empty ())
            dataDirNote = L"由 NETMUSIC_DATA_DIR 指定（测试/自定义）";
        else if (Runtime::IsFallback ())
            dataDirNote = L"安装版默认数据目录（含明文登录态，请勿分享）";
        else
            dataDirNote = L"开发构建：仓库 .runtime 目录";
        const std::wstring mode = ! envDataDir.empty () ? L"override" : (Runtime::IsFallback () ? L"installed" : L"repo");
        auto wideHex = [] (const std::wstring& w) {
            const std::string u8 = Text::ToUtf8 (w);
            static const char kDigits[] = "0123456789abcdef";
            std::string hex;
            hex.reserve (u8.size () * 2);
            for (unsigned char c : u8)
            {
                hex.push_back (kDigits[c >> 4]);
                hex.push_back (kDigits[c & 0xF]);
            }
            return hex;
        };
        const std::string pathHex = wideHex (dataDir);
        const std::string noteHex = wideHex (dataDirNote);
        Log (L"event=data-dir mode=" + mode + L" writable=" + (writable ? L"1" : L"0") + L" warn=" +
             (dataDirWarn ? L"1" : L"0") + L" pathHex=" + std::wstring (pathHex.begin (), pathHex.end ()) +
             L" noteHex=" + std::wstring (noteHex.begin (), noteHex.end ()));
    }

    // Register the embedded MiSans Bold with GDI before any HFONT or child control is created.
    EnsureGdiEmbeddedFont ([this] (const std::wstring& line) { Log (line); });

    gfx.SetLogger ([this] (const std::wstring& line) { Log (line); });
    if (! gfx.Init ())
    {
        Log (L"event=native-error graphics-init-failed");
        return false;
    }
    {
        D2D1_STROKE_STYLE_PROPERTIES sp {};
        sp.startCap = D2D1_CAP_STYLE_FLAT;
        sp.endCap = D2D1_CAP_STYLE_FLAT;
        sp.dashCap = D2D1_CAP_STYLE_FLAT;
        sp.lineJoin = D2D1_LINE_JOIN_MITER;
        sp.miterLimit = 10.f;
        sp.dashStyle = D2D1_DASH_STYLE_DASH;
        sp.dashOffset = 0.f;
        gfx.Factory ()->CreateStrokeStyle (&sp, nullptr, 0, &dashStyle);
    }
    brushInputWell = CreateSolidBrush (RGB (0x09, 0x09, 0x0A));
    brushElevated = CreateSolidBrush (RGB (0x18, 0x18, 0x1B));
    brushSel = CreateSolidBrush (RGB (0x28, 0x28, 0x2E));

    static bool classRegistered = false;
    const HINSTANCE inst = reinterpret_cast<HINSTANCE> (ModuleForCode (reinterpret_cast<const void*> (&kPropName)));
    if (! classRegistered)
    {
        WNDCLASSEXW wc {};
        wc.cbSize = sizeof (wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &Impl::WndProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW (nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = L"NetmusicNativeHost";
        if (RegisterClassExW (&wc) || GetLastError () == ERROR_CLASS_ALREADY_EXISTS)
            classRegistered = true;
    }
    if (! classRegistered)
    {
        Log (L"event=native-error register-class-failed");
        return false;
    }
    hwnd = CreateWindowExW (0, L"NetmusicNativeHost", L"Netmusic UI",
                            WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, widthPx, heightPx, parent,
                            nullptr, inst, this);
    if (! hwnd)
    {
        Log (L"event=native-error create-window-failed");
        return false;
    }
    parentHwnd = parent;
    dpi = QueryWindowDpi (hwnd);
    SyncScale ();

    if (! CreateControls ())
    {
        Log (L"event=native-error controls-failed");
        return false;
    }
    ApplyFonts ();
    Log (L"event=fonts count=1 family=MiSans");

    wchar_t envBuf[4096];
    const DWORD envLen = GetEnvironmentVariableW (L"NETMUSIC_SNAPSHOT", envBuf, static_cast<DWORD> (sizeof envBuf / sizeof envBuf[0]));
    if (envLen > 0 && envLen < sizeof envBuf / sizeof envBuf[0])
        snapshotPath.assign (envBuf, envLen);

    layoutDirty = true;
    ComputeLayout ();
    layoutDirty = false;
    initialized = true;
    UpdateChildren ();
    SetTimer (hwnd, kTimerSync, 100, nullptr);
    InstallKeyboardHook ();
    Log (L"event=native-create size=" + std::to_wstring (widthPx) + L"x" + std::to_wstring (heightPx) +
         L" dpi=" + std::to_wstring (dpi) + L" hwnd=" +
         std::to_wstring (reinterpret_cast<uintptr_t> (hwnd) & 0xFFFFFFFFu));
    Log (L"event=layout width=" + std::to_wstring (static_cast<int> (std::lround (W))) + L" height=" +
         std::to_wstring (static_cast<int> (std::lround (H))) + L" px=" + std::to_wstring (widthPx) + L"x" +
         std::to_wstring (heightPx) + L" dpi=" + std::to_wstring (dpi));
    Log (L"event=controls edit=2 combo=1");
    if (config.corrupt)
    {
        Log (L"event=config-corrupt backup=" + config.corruptBackup);
        ShowBanner (0, config.loadNote.empty () ? std::wstring (L"配置文件损坏，已使用默认设置") : config.loadNote);
    }
    if (projectStore)
    {
        try
        {
            uiNotifyHwnd = hwnd;
            projectStore->RegisterUi (hwnd);
            // A new HWND has no queued kMsgWorker from before its creation: align to current snapshot
            // (which already includes any user updates after a past host setState) and current hostRev.
            lastAppliedHostRev = projectStore->HostRevision ();
            if (projectStore->HasData ())
                ApplyProjectStateToUi (projectStore->Snapshot ());
        }
        catch (...)
        {
            projectStore->UnregisterUi (uiNotifyHwnd);
            uiNotifyHwnd = nullptr;
            Log (L"event=state-restore ok=0 reason=exception");
            return false;
        }
    }
    InvalidateRect (hwnd, nullptr, FALSE);
    return true;
}

bool NativeUi::Impl::Destroy ()
{
    // While the OLE drag modal loop is still on the stack, never report "destroyed" (even after
    // a cascade WM_NCDESTROY): StartDrag will touch members again after DoDragDrop returns.
    if (oleDragActive_ || dragging)
    {
        destroyPending_ = true;
        return false;
    }
    if (destroyed_)
        return true;
    if (destroying_)
        return true;
    destroying_ = true;
    ShutdownCore (true);
    destroying_ = false;
    destroyed_ = true;
    return true;
}

void NativeUi::Impl::CompleteDeferredDestroy ()
{
    destroying_ = true;
    destroyPending_ = false;
    oleDragActive_ = false;
    ShutdownCore (true); // no-op when a cascade WM_NCDESTROY already ran the core teardown
    destroying_ = false;
    destroyed_ = true;
    // The callback releases the owning NativeUi/EditorView (and CoUninitialize). It must run
    // exactly once even when the core teardown was already done by WM_NCDESTROY; it may free
    // this object, so no member is touched after it runs.
    std::function<void ()> cb = std::move (onDestroyed);
    if (cb)
        cb ();
}

void NativeUi::Impl::OnWindowDestroyed (HWND window)
{
    if (hwnd == window)
        hwnd = nullptr;
    if (! coreShutdownDone_)
    {
        destroying_ = true;
        ShutdownCore (false);
        destroying_ = false;
    }
    destroyed_ = true;
}

// Single teardown path shared by Destroy(), the deferred drag completion and WM_NCDESTROY.
void NativeUi::Impl::ShutdownCore (bool destroyWindow)
{
    if (coreShutdownDone_)
        return;
    coreShutdownDone_ = true;
    if (projectStore && uiNotifyHwnd)
    {
        projectStore->UnregisterUi (uiNotifyHwnd);
        uiNotifyHwnd = nullptr;
    }
    const HWND oldWindow = hwnd;
    const bool hadWindow = oldWindow != nullptr && IsWindow (oldWindow) != FALSE;

    // 1. Cancel all background work and unregister the keyboard hook first. HTTP tasks are
    //    interrupted at the transport level (their blocked WinHTTP handle is closed by the
    //    cancel token), so the joins below stay bounded in practice. JoinThread itself has no
    //    timeout: an unexpected WinHTTP stall would still block teardown, which is accepted
    //    because every HTTP entry point now carries a cancel token (the QR thread is the only
    //    fully decoupled one and uses a bounded wait + detach).
    CancelResolve ();
    if (resolveCancel)
        resolveCancel->Cancel ();
    if (coverCancel)
        coverCancel->Cancel ();
    beatCancel = true;
    UninstallKeyboardHook ();

    // 2. Join every background thread unconditionally (QR included, even when hwnd is gone).
    //    The QR thread drops its UI coupling (shared context only) and is detached if it still
    //    has not exited after the bounded wait.
    JoinThread (worker, L"resolve");
    JoinThread (coverThread, L"cover");
    JoinThread (beatThread, L"beat");
    StopQrThread (true);
    StopUpdateThread (true);

    // 3. Window-bound cleanup only while the window handle is still valid; a null handle must
    // never reach KillTimer / window-filtered PeekMessage (that would hit the host's queue).
    if (hadWindow)
    {
        KillTimer (oldWindow, kTimerDrawer);
        KillTimer (oldWindow, kTimerProgress);
        KillTimer (oldWindow, kTimerSync);
        KillTimer (oldWindow, kTimerDropAnim);
        MSG msg;
        while (PeekMessageW (&msg, oldWindow, kMsgWorker, kMsgWorker, PM_REMOVE))
            DrainLiveMsg (liveWorkerMsgs, msg.lParam, true);
        while (PeekMessageW (&msg, oldWindow, kMsgQr, kMsgQr, PM_REMOVE))
            DrainLiveMsg (liveQrMsgs, msg.lParam, false);
    }
    // Any still-registered payload targets a window that can no longer dispatch it: free it now.
    ClearLiveMsgs (liveWorkerMsgs, true);
    ClearLiveMsgs (liveQrMsgs, false);

    // 4. Drop the window handle first. DestroyWindow still needs the cached child handles and
    // their original WNDPROCs so the subclass procs forward destroy/focus messages correctly;
    // only clear them after the window (and its children) are gone.
    hwnd = nullptr;
    parentHwnd = nullptr;
    if (destroyWindow && hadWindow)
        DestroyWindow (oldWindow);
    auto RestoreChildProc = [] (HWND ctl, WNDPROC oldProc) {
        if (ctl && IsWindow (ctl))
        {
            if (oldProc)
                SetWindowLongPtrW (ctl, GWLP_WNDPROC, reinterpret_cast<LONG_PTR> (oldProc));
            RemovePropW (ctl, kPropName);
        }
    };
    RestoreChildProc (editLink, editLinkProc);
    RestoreChildProc (editCookie, editCookieProc);
    RestoreChildProc (comboQuality, comboQualityProc);
    editLink = nullptr;
    editCookie = nullptr;
    comboQuality = nullptr;
    editLinkProc = nullptr;
    editCookieProc = nullptr;
    comboQualityProc = nullptr;
    comboQualityListProc = nullptr;
    comboExpandedQuality = false;

    if (timerPeriodRaised)
    {
        timeEndPeriod (1);
        timerPeriodRaised = false;
    }
    // dragging is stack state owned by StartDrag / its modal drag loop; do not clear it here.
    dragPending = false;
    active = WNone;
    hover = WNone;
    trackingMouse = false;
    pendingLinkFocus = false;
    dropAnimActive = false;
    initialized = false;
    ready = false;
    if (fontUi)
    {
        DeleteObject (fontUi);
        fontUi = nullptr;
    }
    if (fontMono)
    {
        DeleteObject (fontMono);
        fontMono = nullptr;
    }
    if (brushInputWell)
    {
        DeleteObject (brushInputWell);
        brushInputWell = nullptr;
    }
    if (brushElevated)
    {
        DeleteObject (brushElevated);
        brushElevated = nullptr;
    }
    if (brushSel)
    {
        DeleteObject (brushSel);
        brushSel = nullptr;
    }
    if (dashStyle)
    {
        dashStyle->Release ();
        dashStyle = nullptr;
    }
    coverBitmap.Reset ();
    bitmapToken = 0;
    ReleaseComboFieldCache ();
    gfx.Shutdown ();
    try
    {
        Log (std::wstring (L"event=shutdown had-window=") + (hadWindow ? L"1" : L"0"));
    }
    catch (...)
    {
    }
}

void NativeUi::Impl::Resize (int widthPx, int heightPx)
{
    if (widthPx <= 0 || heightPx <= 0)
        return;
    if (! hwnd)
    {
        pxW = widthPx;
        pxH = heightPx;
        return;
    }
    if (widthPx == pxW && heightPx == pxH)
    {
        OnSize (widthPx, heightPx);
        return;
    }
    pxW = widthPx;
    pxH = heightPx;
    SetWindowPos (hwnd, nullptr, 0, 0, widthPx, heightPx, SWP_NOZORDER | SWP_NOACTIVATE);
}

void NativeUi::Impl::Focus ()
{
    if (editLink && IsWindowVisible (editLink))
        SetFocus (editLink);
    else if (hwnd)
        SetFocus (hwnd);
}

void NativeUi::Impl::HandleEscape ()
{
    if (settingsOpen)
        CloseSettings ();
    else if (bannerVisible)
        HideBanner ();
}

void NativeUi::Impl::ShowBanner (int level, const std::wstring& text)
{
    bannerVisible = true;
    bannerLevel = level;
    bannerText = text;
    Log (std::wstring (L"event=banner level=") + std::to_wstring (level) + L" text=" + text);
    InvalidateUi ();
}

void NativeUi::Impl::HideBanner ()
{
    if (! bannerVisible)
        return;
    bannerVisible = false;
    bannerText.clear ();
    InvalidateUi ();
}

void NativeUi::Impl::StartResolve ()
{
    if (busy)
        return;
    const std::wstring text = Text::Trim (GetControlText (editLink));
    if (text.empty ())
    {
        ShowBanner (1, L"请先粘贴网易云音乐单曲分享链接或整段分享文案");
        if (editLink)
            SetFocus (editLink);
        return;
    }
    HideBanner ();
    busy = true;
    stage = L"parse";
    got = 0;
    total = 0;
    indeterminate = true;
    cancelPending = false;
    if (resolveCancel)
        resolveCancel->Cancel ();
    ++resolveToken;
    const uint64_t token = resolveToken;
    auto cancel = std::make_shared<Http::CancelToken> ();
    resolveCancel = cancel;
    workerDone = false;
    footerStatus = L"解析中…";
    JoinThread (worker, L"resolve");
    const Config cfg = config;
    const HWND target = hwnd;
    Log (L"event=resolve-start");
    if (hwnd)
        SetTimer (hwnd, kTimerProgress, 33, nullptr);
    worker = std::thread ([this, text, cfg, target, token, cancel] () {
        try
        {
            InjectTestFault (1);
            int lastPercent = -2;
            Fetch::Callbacks cb;
            cb.cancel = cancel.get ();
            cb.onStage = [this, target, token] (const std::wstring& stageName) {
                WorkerMsgOwner m (NewWorkerMsg ());
                m->kind = WKind::Stage;
                m->token = token;
                m->stage = stageName;
                PostWorkerMsg (target, m.release ());
            };
            cb.onProgress = [this, target, token, lastPercent] (uint64_t g, uint64_t t) mutable {
                const int pct = t > 0 ? static_cast<int> ((g * 100) / t) : -1;
                if (pct == lastPercent)
                    return;
                lastPercent = pct;
                WorkerMsgOwner m (NewWorkerMsg ());
                m->kind = WKind::Progress;
                m->token = token;
                m->got = g;
                m->total = t;
                PostWorkerMsg (target, m.release ());
            };
            Fetch::Result result = Fetch::Run (text, cfg, cb);
            WorkerMsgOwner m (NewWorkerMsg ());
            m->kind = WKind::Result;
            m->token = token;
            m->result = std::move (result);
            PostWorkerMsg (target, m.release ());
        }
        catch (const std::exception&)
        {
            ReportResolveException (target, token, L"std");
        }
        catch (...)
        {
            ReportResolveException (target, token, L"unknown");
        }
        workerDone = true;
    });
    InvalidateUi ();
}

void NativeUi::Impl::CancelResolve ()
{
    if (! busy || cancelPending)
        return;
    if (resolveCancel)
        resolveCancel->Cancel ();
    cancelPending = true;
    InvalidateUi ();
}

void NativeUi::Impl::OnFetchStage (const std::wstring& stageName)
{
    if (! busy)
        return;
    stage = stageName;
    got = 0;
    total = 0;
    indeterminate = true;
    // cancelPending is owned by StartResolve / OnFetchResult: a stage message queued just
    // before cancellation must not flip the progress strip back out of "cancelling".
    if (hwnd)
        SetTimer (hwnd, kTimerProgress, 33, nullptr);
    InvalidateUi ();
}

void NativeUi::Impl::OnFetchProgress (uint64_t gotBytes, uint64_t totalBytes)
{
    if (! busy)
        return;
    stage = L"download";
    got = gotBytes;
    total = totalBytes;
    indeterminate = totalBytes == 0;
    if (totalBytes > 0 && hwnd)
        KillTimer (hwnd, kTimerProgress);
    InvalidateUi ();
}

void NativeUi::Impl::ClearTrack (bool notifyStore)
{
    hasTrack = false;
    trFilePath.clear ();
    trTitle.clear ();
    trArtists.clear ();
    trAlbum.clear ();
    trCoverUrl.clear ();
    trQualityNote.clear ();
    trType.clear ();
    trDurationMs = 0;
    trFileSize = 0;
    trUrlSize = 0;
    trBr = 0;
    trCached = false;
    trDowngraded = false;
    trCacheReady = false;
    trSongId = 0;
    // Drop any in-flight analysis/cover work of the cleared track so its late result is ignored.
    CancelAnalysisAndReset ();
    StartCover (); // empty cover URL: resets the bitmap, bumps the token and joins the thread
    SyncDropTimer ();
    if (notifyStore && projectStore)
        projectStore->StoreFromUi (ProjectState ());
}

void NativeUi::Impl::OnFetchResult (Fetch::Result&& r)
{
    busy = false;
    cancelPending = false;
    indeterminate = false;
    if (hwnd)
        KillTimer (hwnd, kTimerProgress);
    JoinThread (worker);
    const std::wstring kind = r.errorKind.empty () ? std::wstring (L"api") : r.errorKind;
    if (r.ok)
    {
        Log (L"event=fetchResult ok=1 cached=" + std::wstring (r.cached ? L"1" : L"0") + L" quality=" + r.qualityTag +
             L" br=" + std::to_wstring (r.url.br));
    }
    else
    {
        // Secret-free diagnostics only: category plus a short detail built from codes/sizes/hashes.
        Log (L"event=fetchResult ok=0 kind=" + kind +
             L" category=" + (r.errorCategory.empty () ? std::wstring (L"unknown") : r.errorCategory) +
             L" detail=" + (r.errorDetail.empty () ? std::wstring (L"-") : r.errorDetail));
    }
    if (r.ok)
    {
        HideBanner ();
        hasTrack = true;
        trCacheReady = true;
        trSongId = r.track.id;
        trFilePath = r.filePath;
        trFileSize = r.fileSize;
        trCached = r.cached;
        trDowngraded = r.downgraded;
        trQualityNote = r.qualityNote;
        trTitle = r.track.title;
        trArtists = r.track.ArtistsText ();
        if (trArtists.empty ())
            trArtists = L"未知歌手";
        trAlbum = r.track.album;
        trCoverUrl = r.track.coverUrl;
        trDurationMs = r.track.durationMs;
        trType = r.url.type;
        trBr = r.url.br;
        trUrlSize = r.url.size;
        footerStatus = L"解析完成 · 可将音频拖入 FL Studio";
        SyncDropTimer ();
        StartCover ();
        StartAnalysis (false);
        SyncProjectStateToStore ();
        InvalidateUi ();
        return;
    }
    const std::wstring text = r.message;
    if (kind == L"cancel")
    {
        ShowBanner (2, text.empty () ? L"已取消下载" : text);
        footerStatus = L"已取消";
    }
    else if (kind == L"vip")
    {
        ShowBanner (1, text.empty () ? L"该曲目需要黑胶 VIP 登录态，请在设置中粘贴包含 MUSIC_U 的 Cookie 后重试。" : text);
        footerStatus = L"需要黑胶 VIP 登录态";
        // A VIP/preview-limited resolve (e.g. non-empty freeTrialInfo) must never leave an older
        // track active in the drop zone as if it belonged to the failed request.
        if (hasTrack || ! trFilePath.empty ())
        {
            ClearTrack ();
            Log (L"event=track-cleared reason=vip");
        }
    }
    else if (kind == L"busy")
    {
        ShowBanner (1, text.empty () ? L"已有任务正在进行，请稍候" : text);
        footerStatus = L"任务进行中";
    }
    else if (kind == L"worker")
    {
        ShowBanner (0, L"后台任务异常" + (text.empty () ? L"" : L"：" + text));
        footerStatus = L"后台任务异常";
    }
    else
    {
        std::wstring prefix = L"解析失败";
        if (kind == L"parse")
            prefix = L"链接解析失败";
        else if (kind == L"api")
            prefix = L"接口请求失败";
        else if (kind == L"network")
            prefix = L"网络异常";
        else if (kind == L"download")
            prefix = L"下载失败";
        ShowBanner (0, prefix + (text.empty () ? L"" : L"：" + text));
        footerStatus = prefix;
    }
    InvalidateUi ();
}

void NativeUi::Impl::SyncProjectStateToStore ()
{
    if (! projectStore)
        return;
    ProjectState s;
    s.hasTrack = hasTrack;
    s.songId = trSongId;
    if (! trFilePath.empty ())
    {
        std::error_code ec;
        const Path rel = std::filesystem::relative (Path (trFilePath), Runtime::CacheDir (), ec);
        if (! ec && ! rel.empty ())
        {
            const std::wstring generic = rel.generic_wstring ();
            if (IsSafeCacheRelPath (generic))
                s.cacheRelPath = generic;
        }
    }
    if (s.hasTrack && s.cacheRelPath.empty ())
        s.cacheRelPath = projectStore->Snapshot ().cacheRelPath; // cache file deleted: keep last known path
    s.title = trTitle;
    s.artists = trArtists;
    s.album = trAlbum;
    s.ext = trType;
    s.br = trBr;
    s.qualityTag = Fetch::QualityTag (trType, trBr);
    s.durationMs = trDurationMs;
    s.fileSize = trFileSize;
    s.qualityNote = trQualityNote;
    s.downgraded = trDowngraded;
    s.analysisDone = beatState == BeatState::Done && hasTrack && trCacheReady && beatTonic >= 0 &&
                     std::isfinite (beatBpm) && beatBpm > 0.0 && beatBpm < 1000.0;
    s.bpm = s.analysisDone ? beatBpm : 0.0;
    s.tonic = s.analysisDone ? beatTonic : -1;
    s.minor = s.analysisDone && beatMinor;
    s.bpmFromModel = s.analysisDone && beatBpmFromModel;
    s.keyFromModel = s.analysisDone && beatKeyFromModel;
    projectStore->StoreFromUi (s);
}

void NativeUi::Impl::ApplyProjectStateToUi (const ProjectState& s)
{
    if (coreShutdownDone_ || destroyed_)
        return;
    // Stop and join any in-flight resolve so a late result from before the restore cannot
    // overwrite the restored track. Join happens only on the UI thread, never audio thread.
    if (busy || worker.joinable ())
    {
        if (resolveCancel)
            resolveCancel->Cancel ();
        JoinThread (worker, L"resolve");
        busy = false;
        cancelPending = false;
        indeterminate = false;
        workerDone = true;
        stage.clear ();
        got = 0;
        total = 0;
        if (hwnd)
            KillTimer (hwnd, kTimerProgress);
    }
    ++resolveToken; // also invalidate any queued worker messages of an earlier token
    ClearTrack (false); // cancels analysis/cover threads, resets drop zone and beat fields

    hasTrack = s.hasTrack;
    trSongId = s.songId;
    if (! s.hasTrack)
    {
        HideBanner ();
        footerStatus = L"就绪";
        layoutDirty = true;
        EnsureLayout ();
        UpdateChildren ();
        SyncDropTimer ();
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
        Log (L"event=state-restore ok=1 cache=0 hasTrack=0");
        return;
    }

    trTitle = s.title;
    trArtists = s.artists;
    trAlbum = s.album;
    trType = s.ext;
    trBr = s.br;
    trDurationMs = s.durationMs;
    trFileSize = s.fileSize;
    trUrlSize = s.fileSize > static_cast<uint64_t> (0x7FFFFFFFFFFFFFFFull)
                    ? 0x7FFFFFFFFFFFFFFFull
                    : static_cast<int64_t> (s.fileSize);
    trDowngraded = s.downgraded;
    trQualityNote = s.qualityNote;
    if (trType.empty ())
    {
        trType = Path (s.cacheRelPath).extension ().wstring ();
        if (! trType.empty () && trType[0] == L'.')
            trType.erase (0, 1);
        trType = Text::ToLower (trType);
    }

    std::wstring fullPath;
    const bool safePath = ResolveProjectCachePath (s.cacheRelPath, fullPath);
    trFilePath = safePath ? fullPath : std::wstring ();
    std::error_code ec;
    uint64_t actualSize = 0;
    bool cacheOk = safePath && ! fullPath.empty ();
    if (cacheOk)
    {
        cacheOk = std::filesystem::is_regular_file (Path (fullPath), ec) && ! ec;
        ec.clear ();
        if (cacheOk)
            actualSize = std::filesystem::file_size (Path (fullPath), ec);
        cacheOk = cacheOk && ! ec && actualSize > 0;
    }

    if (cacheOk)
    {
        trCacheReady = true;
        trCached = true;
        if (trFileSize == 0)
        {
            trFileSize = actualSize;
            trUrlSize = static_cast<int64_t> (std::min<uint64_t> (actualSize, 0x7FFFFFFFFFFFFFFFull));
        }
        footerStatus = L"已恢复工程曲目 · 可将音频拖入 FL Studio";
        HideBanner ();
        if (s.analysisDone)
        {
            beatState = BeatState::Done;
            beatBpm = s.bpm;
            beatBpmInt = static_cast<int> (std::lround (s.bpm));
            beatTonic = s.tonic;
            beatMinor = s.minor;
            beatKey = Analysis::KeyName (s.tonic, s.minor);
            beatBpmFromModel = s.bpmFromModel;
            beatKeyFromModel = s.keyFromModel;
            beatError.clear ();
        }
        Log (L"event=state-restore ok=1 cache=1 hasTrack=1 songId=" + std::to_wstring (s.songId) +
             L" bpm=" + std::to_wstring (beatBpm) + L" tonic=" + std::to_wstring (beatTonic));
    }
    else
    {
        // Cache was deleted: show metadata, prompt re-parse and disable all drag/re-analysis paths.
        trCacheReady = false;
        trCached = false;
        beatState = BeatState::Failed;
        beatError = L"缓存已清理，请重新解析";
        footerStatus = L"缓存已清理，请重新解析";
        ShowBanner (1, L"曲目缓存已清理，请重新解析该曲目后再拖拽");
        Log (L"event=state-restore ok=1 cache=0 hasTrack=1 songId=" + std::to_wstring (s.songId));
    }
    layoutDirty = true;
    EnsureLayout ();
    UpdateChildren ();
    SyncDropTimer ();
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::ApplyProjectStateFromStore ()
{
    if (! projectStore)
        return;
    ProjectState s;
    uint64_t rev = 0;
    if (projectStore->TakeHostStateIfNewer (lastAppliedHostRev, s, rev))
    {
        ApplyProjectStateToUi (s);
        lastAppliedHostRev = rev;
    }
}

void NativeUi::Impl::LogProjectStateInfo ()
{
    auto hexW = [] (const std::wstring& w) {
        const std::string u8 = Text::ToUtf8 (w);
        static const char kDigits[] = "0123456789abcdef";
        std::string hex;
        hex.reserve (u8.size () * 2);
        for (unsigned char c : u8)
        {
            hex.push_back (kDigits[c >> 4]);
            hex.push_back (kDigits[c & 0xF]);
        }
        std::wstring out;
        out.reserve (hex.size ());
        for (char c : hex)
            out.push_back (static_cast<wchar_t> (c));
        return out;
    };
    EnsureLayout ();
    std::wstring checkPath;
    const bool dropOk = ValidateDropFile (checkPath); // also exercises the real drag validator
    wchar_t bpmBuf[32];
    std::swprintf (bpmBuf, 32, L"%.4f", beatBpm);
    wchar_t rectBuf[160];
    std::swprintf (rectBuf, 160, L"%d,%d,%d,%d", static_cast<int> (std::lround (rDropZone.left * scale)),
                   static_cast<int> (std::lround (rDropZone.top * scale)),
                   static_cast<int> (std::lround (rDropZone.right * scale)),
                   static_cast<int> (std::lround (rDropZone.bottom * scale)));
    std::wstring line = L"event=project-state-info hasTrack=" + std::to_wstring (hasTrack ? 1 : 0) +
        L" cacheReady=" + std::to_wstring (trCacheReady ? 1 : 0) +
        L" cached=" + std::to_wstring (trCached ? 1 : 0) +
        L" dropOk=" + std::to_wstring (dropOk ? 1 : 0) +
        L" songId=" + std::to_wstring (trSongId) + L" br=" + std::to_wstring (trBr) +
        L" dur=" + std::to_wstring (trDurationMs) + L" size=" + std::to_wstring (trFileSize) +
        L" downgraded=" + std::to_wstring (trDowngraded ? 1 : 0) +
        L" beatState=" + std::to_wstring (static_cast<int> (beatState)) +
        L" bpm=" + bpmBuf + L" bpm1=" + BpmText () + L" tonic=" + std::to_wstring (beatTonic) +
        L" minor=" + std::to_wstring (beatMinor ? 1 : 0) + L" page=" + std::to_wstring (page) +
        L" typeHex=" + hexW (trType) + L" titleHex=" + hexW (trTitle) +
        L" artistsHex=" + hexW (trArtists) + L" albumHex=" + hexW (trAlbum) +
        L" noteHex=" + hexW (trQualityNote) + L" keyHex=" + hexW (beatKey) +
        L" footerHex=" + hexW (footerStatus) + L" bannerHex=" + hexW (bannerVisible ? bannerText : L"") +
        L" drop=" + rectBuf + L" filePathHex=" + hexW (trFilePath);
    Log (line);
}

void NativeUi::Impl::StartCover ()
{
    coverBitmap.Reset ();
    bitmapToken = 0;
    coverUrl = trCoverUrl;
    coverPixels.clear ();
    coverW = 0;
    coverH = 0;
    coverFailed = false;
    coverToken++;
    const uint64_t token = coverToken;
    coverTokenLatest = token;
    if (coverCancel)
        coverCancel->Cancel ();
    JoinThread (coverThread, L"cover");
    if (coverUrl.empty ())
    {
        coverCancel.reset ();
        return;
    }
    auto cancel = std::make_shared<Http::CancelToken> ();
    coverCancel = cancel;
    const std::wstring url = coverUrl;
    const HWND target = hwnd;
    coverThread = std::thread ([this, url, token, target, cancel] () {
        try
        {
            InjectTestFault (3);
            std::vector<uint32_t> pixels;
            int w = 0, h = 0;
            bool ok = false;
            Http::Result res = Http::Get (url, L"", 8u * 1024u * 1024u, true, cancel.get ());
            if (res.cancelled || cancel->Cancelled ())
                return;
            if (res.ok && ! res.body.empty ())
                ok = DecodeImageBytes (res.body, pixels, w, h);
            if (coverTokenLatest.load () != token)
                return;
            WorkerMsgOwner m (NewWorkerMsg ());
            m->kind = WKind::Cover;
            m->token = token;
            m->coverOk = ok;
            m->coverW = w;
            m->coverH = h;
            m->pixels = std::move (pixels);
            PostWorkerMsg (target, m.release ());
        }
        catch (const std::exception&)
        {
            ReportCoverException (target, token, L"std");
        }
        catch (...)
        {
            ReportCoverException (target, token, L"unknown");
        }
    });
}

void NativeUi::Impl::OnWorker (WorkerMsg* msg)
{
    if (! msg)
        return;
    const int kind = static_cast<int> (msg->kind);
    if (kind < static_cast<int> (WKind::Stage) || kind > static_cast<int> (WKind::Analysis))
        return; // the WndProc owner frees the payload
    switch (msg->kind)
    {
    case WKind::Stage:
        if (msg->token == resolveToken)
            OnFetchStage (msg->stage);
        break;
    case WKind::Progress:
        if (msg->token == resolveToken)
            OnFetchProgress (msg->got, msg->total);
        break;
    case WKind::Result:
    {
        if (msg->token != resolveToken)
            break; // stale result of a cancelled attempt: never overwrite the current state
        Fetch::Result r = std::move (msg->result);
        OnFetchResult (std::move (r));
        break;
    }
    case WKind::Cover:
        if (msg->token == coverToken)
        {
            if (msg->coverOk && ! msg->pixels.empty () && msg->coverW > 0 && msg->coverH > 0)
            {
                coverPixels = std::move (msg->pixels);
                coverW = msg->coverW;
                coverH = msg->coverH;
                coverFailed = false;
                coverBitmap.Reset ();
                bitmapToken = 0;
                Log (L"event=cover ok=1 w=" + std::to_wstring (coverW) + L" h=" + std::to_wstring (coverH) +
                     L" token=" + std::to_wstring (static_cast<unsigned long long> (msg->token)));
            }
            else
            {
                coverFailed = true;
                Log (L"event=cover ok=0");
            }
            if (hwnd)
                InvalidateRect (hwnd, nullptr, FALSE);
        }
        break;
    case WKind::Analysis:
        if (msg->token == beatToken)
        {
            // Display-side guard: a non-finite / non-positive BPM or out-of-range tonic never reaches
            // the UI or the clipboard, even if an unexpected result slipped past the cache parser.
            const bool validBpm = std::isfinite (msg->bpm) && msg->bpm > 0.0 && msg->bpm < 1000.0;
            const bool validResult = msg->analysisOk && validBpm && msg->bpmInt > 0 && msg->tonic >= 0 &&
                                     msg->tonic <= 11;
            beatState = validResult ? BeatState::Done : BeatState::Failed;
            beatBpm = validResult ? msg->bpm : 0.0;
            beatBpmInt = validResult ? msg->bpmInt : 0;
            beatTonic = validResult ? msg->tonic : -1;
            beatMinor = validResult && msg->minor;
            beatKey = validResult ? msg->keyName : std::wstring ();
            beatError = validResult ? std::wstring ()
                                    : (msg->analysisOk ? std::wstring (L"分析结果无效") : msg->analysisError);
            beatBpmFromModel = validResult && msg->bpmFromModel;
            beatKeyFromModel = validResult && msg->keyFromModel;
            wchar_t buf[400];
            if (validResult)
            {
                const wchar_t* source = msg->bpmFromModel ? (msg->keyFromModel ? L"model" : L"bpm-model")
                                                          : (msg->keyFromModel ? L"key-model" : L"dsp");
                std::swprintf (buf, 400,
                               L"event=analysis ok=1 bpm=%.2f bpmInt=%d tonic=%d minor=%d cached=%d "
                               L"source=%ls key=%ls",
                               msg->bpm, msg->bpmInt, msg->tonic, msg->minor ? 1 : 0, msg->cached ? 1 : 0,
                               source, msg->keyName.c_str ());
            }
            else
                std::swprintf (buf, 400, L"event=analysis ok=0 error=%ls", beatError.c_str ());
            Log (buf);
            if (validResult)
                SyncProjectStateToStore ();
            InvalidateUi (); // BPM / key widths feed ComputeLayout: refresh on result
        }
        break;
    }
}

std::wstring NativeUi::Impl::BpmText () const
{
    // Both the on-screen readout and the clipboard copy go through here: only a finite, positive
    // (and formattable) BPM is ever rendered as a one-decimal number.
    if (beatState != BeatState::Done || ! hasTrack || ! trCacheReady || trFilePath.empty () ||
        ! std::isfinite (beatBpm) || beatBpm <= 0.0 || beatBpm >= 1000.0)
        return {};
    wchar_t buf[32];
    std::swprintf (buf, 32, L"%.1f", beatBpm);
    return buf;
}

void NativeUi::Impl::LogBeatPage ()
{
    if (! hwnd)
        return;
    const D2D1_RECT_F& r = rBeatCopyBtn;
    wchar_t buf[160];
    std::swprintf (buf, 160, L"event=beat-page copy=%d,%d,%d,%d", static_cast<int> (std::lround (r.left * scale)),
                   static_cast<int> (std::lround (r.top * scale)),
                   static_cast<int> (std::lround ((r.right - r.left) * scale)),
                   static_cast<int> (std::lround ((r.bottom - r.top) * scale)));
    Log (buf);
}

void NativeUi::Impl::SwitchPage (int newPage)
{
    if (newPage < 0)
        newPage = 0;
    if (newPage > 1)
        newPage = 1;
    if (page == newPage)
        return;
    page = newPage;
    hover = WNone;
    active = WNone;
    Log (std::wstring (L"event=page value=") + std::to_wstring (page));
    layoutDirty = true;
    EnsureLayout ();
    UpdateChildren ();
    SyncDropTimer (); // stripes only animate on the parse page (stops on beat, resumes on parse)
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
    if (page == 1)
    {
        LogBeatPage ();
        if (hasTrack && trCacheReady && ! trFilePath.empty () && beatState == BeatState::None)
            StartAnalysis (false);
    }
}

void NativeUi::Impl::CancelAnalysisAndReset ()
{
    // Cancel and join any in-flight analysis first, then bump the token so a late posted result
    // (old token) is ignored by the UI handler, and clear every displayed beat field.
    beatCancel = true;
    JoinThread (beatThread);
    beatCancel = false;
    beatToken++;
    beatTokenLatest = beatToken;
    beatState = BeatState::None;
    beatBpm = 0.0;
    beatBpmInt = 0;
    beatTonic = -1;
    beatMinor = false;
    beatBpmFromModel = false;
    beatKeyFromModel = false;
    beatKey.clear ();
    beatError.clear ();
}

void NativeUi::Impl::StartAnalysis (bool force)
{
    if (! hasTrack || trFilePath.empty ())
    {
        CancelAnalysisAndReset ();
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
    if (! trCacheReady)
    {
        CancelAnalysisAndReset ();
        beatState = BeatState::Failed;
        beatError = L"缓存已清理，请重新解析";
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
    CancelAnalysisAndReset ();
    const uint64_t token = beatToken;
    beatTokenLatest = token;
    beatState = BeatState::Running;
    const std::wstring path = trFilePath;
    const HWND target = hwnd;
    Log (std::wstring (L"event=analysis-start") + (force ? L" force=1" : L""));
    beatThread = std::thread ([this, path, force, token, target] () {
        try
        {
            InjectTestFault (2);
            Analysis::Result r = Analysis::AnalyzeFile (path, force, &beatCancel);
            if (beatTokenLatest.load () != token)
                return;
            WorkerMsgOwner m (NewWorkerMsg ());
            m->kind = WKind::Analysis;
            m->token = token;
            m->analysisOk = r.ok;
            m->bpm = r.bpm;
            m->bpmInt = r.bpmInt;
            m->tonic = r.tonic;
            m->minor = r.minor;
            m->cached = r.cached;
            m->bpmFromModel = r.bpmFromModel;
            m->keyFromModel = r.keyFromModel;
            m->keyName = r.keyName;
            m->analysisError = r.error;
            PostWorkerMsg (target, m.release ());
        }
        catch (const std::exception&)
        {
            ReportAnalysisException (target, token, L"std");
        }
        catch (...)
        {
            ReportAnalysisException (target, token, L"unknown");
        }
    });
    InvalidateUi ();
}

void NativeUi::Impl::CopyBpmAction ()
{
    const std::wstring text = BpmText ();
    if (text.empty ())
    {
        ShowBanner (1, beatState == BeatState::Running ? L"BPM 分析中，请稍候"
                                                       : L"尚无 BPM 结果 · 请先在「解析」页解析曲目");
        Log (L"event=copy-bpm ok=0 reason=none");
        return;
    }
    if (WriteClipboardText (hwnd, text))
    {
        copyBpmUntilSec = NowSeconds () + 1.2;
        footerStatus = L"已复制 BPM " + text + L" · 在 FL Studio 速度显示处双击后 Ctrl+V 粘贴";
        Log (L"event=copy-bpm ok=1 value=" + text);
    }
    else
    {
        ShowBanner (0, L"写入剪贴板失败");
        footerStatus = L"复制 BPM 失败";
        Log (L"event=copy-bpm ok=0 reason=clipboard");
    }
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::PasteLinkAction ()
{
    const std::wstring raw = ReadClipboardText (hwnd);
    const std::wstring text = SanitizeSingleLine (raw);
    if (text.empty ())
    {
        ShowBanner (1, L"剪贴板为空或不包含文本内容");
        footerStatus = L"剪贴板无可用文本";
        if (editLink)
            SetFocus (editLink);
        return;
    }
    HideBanner ();
    if (editLink)
    {
        SetWindowTextW (editLink, text.c_str ());
        SetFocus (editLink);
        const int len = static_cast<int> (text.size ());
        SendMessageW (editLink, EM_SETSEL, static_cast<WPARAM> (len), static_cast<LPARAM> (len));
    }
    footerStatus = L"已填入剪贴板链接 · 按 Enter 或点击解析";
    Log (L"event=paste-link len=" + std::to_wstring (text.size ()));
    InvalidateUi ();
}

void NativeUi::Impl::FocusEditAt (HWND ctl, const D2D1_RECT_F& editRect, float x, float y)
{
    if (! ctl || ! IsWindowVisible (ctl))
        return;
    SetFocus (ctl);
    const int len = GetWindowTextLengthW (ctl);
    if (x <= editRect.left)
    {
        SendMessageW (ctl, EM_SETSEL, 0, 0);
        return;
    }
    if (x >= editRect.right)
    {
        SendMessageW (ctl, EM_SETSEL, static_cast<WPARAM> (len), static_cast<LPARAM> (len));
        return;
    }
    RECT rc {};
    GetClientRect (ctl, &rc);
    const int maxY = std::max (1, static_cast<int> (rc.bottom - rc.top) - 2);
    const int cx = std::max (0, static_cast<int> (std::lround ((x - editRect.left) * scale)));
    const int cy = std::max (1, std::min (maxY, static_cast<int> (std::lround ((y - editRect.top) * scale))));
    const LRESULT pos = SendMessageW (ctl, EM_CHARFROMPOS, 0, MAKELPARAM (cx, cy));
    const int charIdx = std::min (len, static_cast<int> (LOWORD (pos)));
    SendMessageW (ctl, EM_SETSEL, static_cast<WPARAM> (charIdx), static_cast<LPARAM> (charIdx));
}

void NativeUi::Impl::ResetQrState ()
{
    qrState = QrState::Idle;
    qrKey.clear ();
    qrStatus.clear ();
    qrDetail.clear ();
    qrNickname.clear ();
    qrMatrix = QrCode::Matrix ();
    qrLoggedCode = 0;
    qrRiskControl = false;
    qrErrorLogged = false;
}

void NativeUi::Impl::StopQrThread (bool waitForExit)
{
    std::shared_ptr<QrContext> ctx = std::move (qrCtx);
    qrCtx.reset ();
    qrToken++;
    qrTokenLatest = qrToken;
    if (! ctx)
        return;
    ctx->cancel.Cancel ();
    if (ctx->finished.load ())
    {
        if (ctx->thread.joinable ())
            ctx->thread.join ();
        return;
    }
    if (waitForExit)
        ctx->WaitFinished (1500, nullptr);
    if (ctx->finished.load ())
    {
        if (ctx->thread.joinable ())
            ctx->thread.join ();
        return;
    }
    // The worker only touches its shared context and a raw HWND, so it finishes on its own
    // after the UI has already moved on; detaching keeps teardown off the UI thread.
    if (ctx->thread.joinable ())
        ctx->thread.detach ();
}

void NativeUi::Impl::RunQrThread (std::shared_ptr<QrContext> ctx, std::weak_ptr<QrContext> previous)
{
    bool keyPhaseDone = false;
    struct FinishGuard
    {
        QrContext* ctx;
        ~FinishGuard () { ctx->MarkFinished (); }
    } finishGuard {ctx.get ()};
    auto pushKeyError = [&ctx] (const wchar_t* message, const wchar_t* exceptionKind) {
        QrMsgOwner m (NewQrMsg ());
        m->kind = QrMsgKind::Key;
        m->token = ctx->token;
        m->ok = false;
        m->error = message;
        m->exceptionKind = exceptionKind;
        ctx->Push (m.release ());
    };
    auto pushPollError = [&ctx] (const wchar_t* message, const wchar_t* exceptionKind) {
        QrMsgOwner m (NewQrMsg ());
        m->kind = QrMsgKind::Status;
        m->token = ctx->token;
        m->check.status = Netease::QrStatus::Error;
        m->check.code = -1;
        m->check.message = message;
        m->exceptionKind = exceptionKind;
        ctx->Push (m.release ());
    };
    try
    {
        // A previous attempt may still be winding down: wait for it here in the background
        // instead of blocking the UI thread when a new QR login starts.
        if (auto prev = previous.lock ())
            prev->WaitFinished (3000, &ctx->cancel);
        if (ctx->cancel.Cancelled ())
            return;
        InjectTestFault (4);
        const Netease::QrKey key = Netease::FetchQrKey (&ctx->cancel);
        if (key.cancelled || ctx->cancel.Cancelled ())
            return;
        {
            QrMsgOwner first (NewQrMsg ());
            first->kind = QrMsgKind::Key;
            first->token = ctx->token;
            first->ok = key.ok;
            first->code = key.code;
            first->key = key.key;
            first->error = key.error;
            ctx->Push (first.release ());
        }
        if (! key.ok)
            return;
        keyPhaseDone = true;
        InjectTestFault (6); // test-mode: throw in the polling phase
        const std::wstring unikey = key.key;
        while (! ctx->cancel.WaitCancelled (2000))
        {
            Netease::QrCheck check = Netease::CheckQrLogin (unikey, &ctx->cancel);
            if (check.cancelled || ctx->cancel.Cancelled ())
                return;
            const Netease::QrStatus pollState = check.status;
            QrMsgOwner status (NewQrMsg ());
            status->kind = QrMsgKind::Status;
            status->token = ctx->token;
            status->check = std::move (check);
            ctx->Push (status.release ());
            if (pollState == Netease::QrStatus::Confirmed || pollState == Netease::QrStatus::Expired ||
                pollState == Netease::QrStatus::Error)
                return;
        }
    }
    catch (const std::exception&)
    {
        if (keyPhaseDone)
            pushPollError (L"扫码登录时发生异常，请重试或改用粘贴 Cookie。", L"std");
        else
            pushKeyError (L"获取二维码时发生异常，请重试或改用粘贴 Cookie。", L"std");
    }
    catch (...)
    {
        if (keyPhaseDone)
            pushPollError (L"扫码登录时发生异常，请重试或改用粘贴 Cookie。", L"unknown");
        else
            pushKeyError (L"获取二维码时发生异常，请重试或改用粘贴 Cookie。", L"unknown");
    }
}

void NativeUi::Impl::StartQrLogin ()
{
    if (! settingsOpen || qrState == QrState::Loading || ! hwnd)
        return;
    std::weak_ptr<QrContext> previous = qrCtx;
    StopQrThread (false);
    qrToken++;
    const uint64_t token = qrToken;
    qrTokenLatest = token;
    qrMatrix = QrCode::Matrix ();
    qrKey.clear ();
    qrNickname.clear ();
    qrLoggedCode = 0;
    qrRiskControl = false;
    qrErrorLogged = false;
    qrState = QrState::Loading;
    qrStatus = L"正在获取登录二维码…";
    qrDetail = L"正在向网易云音乐申请二维码，请稍候。";
    layoutDirty = true;
    EnsureLayout ();
    UpdateChildren ();
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
    Log (L"event=qr-start");
    auto ctx = std::make_shared<QrContext> ();
    ctx->target = hwnd;
    ctx->token = token;
    qrCtx = ctx;
    ctx->thread = std::thread ([ctx, previous] () { RunQrThread (ctx, previous); });
}

void NativeUi::Impl::DrainQrPending ()
{
    std::shared_ptr<QrContext> ctx = qrCtx;
    if (! ctx)
        return;
    const std::vector<QrMsg*> batch = ctx->TakePending ();
    std::vector<QrMsgOwner> owners;
    owners.reserve (batch.size ());
    for (QrMsg* raw : batch)
        owners.emplace_back (raw); // noexcept moves after reserve: any throw below frees the whole batch
    for (auto& owner : owners)
        OnQrMessage (owner.get ());
}

void NativeUi::Impl::ApplyQrConfirmed (const std::wstring& rawCookie)
{
    const std::wstring cookie = Text::NormalizeCookie (rawCookie);
    qrRiskControl = false;
    auto hasMusicU = [] (const std::wstring& c) {
        const std::wstring prefix = std::wstring (L"MUSIC") + L"_U=";
        size_t pos = 0;
        while (pos <= c.size ())
        {
            size_t end = c.find (L';', pos);
            if (end == std::wstring::npos)
                end = c.size ();
            const std::wstring item = Text::Trim (c.substr (pos, end - pos));
            if (item.size () > prefix.size () && item.compare (0, prefix.size (), prefix) == 0 &&
                item.find_first_not_of (L' ', prefix.size ()) != std::wstring::npos)
                return true;
            if (end == c.size ())
                break;
            pos = end + 1;
        }
        return false;
    };
    if (! hasMusicU (cookie))
    {
        qrState = QrState::Error;
        qrStatus = L"登录成功但未取得 Cookie";
        qrDetail = L"网易云音乐未返回 " L"MUSIC" L"_U" L"，请重试或手动粘贴 Cookie。";
        qrMatrix = QrCode::Matrix ();
        qrErrorLogged = true;
        Log (L"event=qr-login ok=0");
        return;
    }
    Config next = config;
    next.cookie = cookie;
    std::wstring err;
    Config merged;
    if (! next.SaveFields (kCfgCookie, &err, &merged))
    {
        qrState = QrState::Error;
        qrStatus = L"登录成功但保存失败";
        qrDetail = err.empty () ? std::wstring (L"写入 config.json 失败") : err;
        qrMatrix = QrCode::Matrix ();
        Log (L"event=qr-login ok=0");
        return;
    }
    AdoptMergedConfig (merged);
    SetCookieEditText (config.cookie);
    qrState = QrState::Confirmed;
    qrStatus = L"扫码登录成功";
    qrDetail = L"登录态已保存到本机 config.json，可直接解析无损 FLAC。";
    qrMatrix = QrCode::Matrix ();
    saveStatus = L"扫码登录成功 · 已保存登录态";
    saveStatusKind = 1;
    Log (L"event=qr-login ok=1");
}

// Single QR state-transition entry on the UI thread. Both the real polling worker (drained from
// QrContext) and any registered kMsgQr payload go through the same generation/cancel guards,
// log dedup and layout recomputation. No test scenario mutates QR state outside this path.
void NativeUi::Impl::OnQrMessage (QrMsg* msg)
{
    if (! msg || (msg->kind != QrMsgKind::Key && msg->kind != QrMsgKind::Status))
        return;
    if (msg->token == 0 || msg->token != qrToken || ! settingsOpen ||
        qrState == QrState::Idle || qrState == QrState::Confirmed || qrState == QrState::Error)
        return; // stale generation or closed/terminal attempt: payload freed by caller
    if ((qrCtx && qrCtx->cancel.Cancelled ()) || msg->check.cancelled)
        return;
    if (! msg->exceptionKind.empty ())
        Log (std::wstring (L"event=worker-exception site=qr kind=") + msg->exceptionKind);
    if (msg->kind == QrMsgKind::Key)
    {
        if (msg->ok && ! msg->key.empty ())
        {
            qrRiskControl = false;
            qrKey = msg->key;
            qrMatrix = QrCode::Matrix ();
            if (QrCode::Encode (Text::ToUtf8 (Netease::QrLoginUrl (qrKey)), qrMatrix))
            {
                qrState = QrState::Waiting;
                qrStatus = L"请扫码登录";
                qrDetail = L"使用网易云音乐 App「扫一扫」扫描左侧二维码，并在手机上确认登录。过期后点击「刷新二维码」。";
                Log (L"event=qr-key ok=1 version=" + std::to_wstring (qrMatrix.version) + L" size=" +
                     std::to_wstring (qrMatrix.size));
            }
            else
            {
                qrState = QrState::Error;
                qrStatus = L"二维码生成失败";
                qrDetail = L"登录链接过长，无法编码；请重试或改用粘贴 Cookie 方式。";
                if (qrCtx)
                    qrCtx->cancel.Cancel (); // terminal: stop polling so late 801 cannot overwrite Error
                Log (L"event=qr-key ok=0 encode-failed");
            }
        }
        else
        {
            qrMatrix = QrCode::Matrix ();
            qrKey.clear ();
            qrState = QrState::Error;
            qrRiskControl = msg->code == 8821 || msg->code == -462;
            if (qrRiskControl)
            {
                qrStatus = msg->code == 8821 ? std::wstring (L"触发风控验证（8821）")
                                             : std::wstring (L"触发风控拦截（-462）");
                qrDetail = L"网易云要求完成行为验证：请点击「刷新二维码」重试，或点击下方「改用粘贴 Cookie」。";
                Log (L"event=qr-key ok=0 risk=1 code=" + std::to_wstring (msg->code));
            }
            else
            {
                qrStatus = L"获取二维码失败";
                qrDetail = msg->error.empty () ? std::wstring (L"请稍后重试，或改用粘贴 Cookie 方式。") : msg->error;
                Log (L"event=qr-key ok=0 error=" + qrDetail);
            }
        }
    }
    else
    {
        const Netease::QrCheck& check = msg->check;
        if (check.code != qrLoggedCode)
        {
            qrLoggedCode = check.code;
            Log (L"event=qr-status code=" + std::to_wstring (check.code));
        }
        switch (check.status)
        {
        case Netease::QrStatus::Waiting:
            if (qrState != QrState::Waiting || qrRiskControl)
            {
                qrState = QrState::Waiting;
                qrRiskControl = false;
                qrStatus = L"请扫码登录";
                qrDetail = L"使用网易云音乐 App「扫一扫」扫描左侧二维码，并在手机上确认登录。过期后点击「刷新二维码」。";
            }
            break;
        case Netease::QrStatus::Scanned:
            if (qrState != QrState::Scanned || qrNickname != check.nickname || qrRiskControl)
            {
                qrState = QrState::Scanned;
                qrRiskControl = false;
                qrStatus = L"已扫码，请在手机上确认";
                qrDetail = L"在手机网易云音乐中点击「确认登录」；确认后会自动保存登录态。";
                qrNickname = check.nickname;
            }
            break;
        case Netease::QrStatus::Confirmed:
            ApplyQrConfirmed (check.cookie);
            break;
        case Netease::QrStatus::Expired:
            if (qrState != QrState::Expired || qrRiskControl)
            {
                qrState = QrState::Expired;
                qrRiskControl = false;
                qrStatus = L"二维码已过期";
                qrDetail = L"请点击「刷新二维码」重新获取，然后再扫码。";
                qrMatrix = QrCode::Matrix ();
            }
            break;
        default:
        {
            if (qrErrorLogged && qrState == QrState::Error)
                break; // repeated terminal error in the same attempt: log/layout dedup
            qrErrorLogged = true;
            qrState = QrState::Error;
            qrMatrix = QrCode::Matrix ();
            const std::wstring msgText = check.message;
            const bool code8821 = check.code == 8821 || msgText.find (L"8821") != std::wstring::npos;
            qrRiskControl = code8821 || check.code == -462;
            if (qrRiskControl)
            {
                qrStatus = code8821 ? std::wstring (L"触发风控验证（8821）") : std::wstring (L"触发风控拦截（-462）");
                qrDetail = L"网易云要求完成行为验证：请点击「刷新二维码」重试，或点击下方「改用粘贴 Cookie」。";
                Log (L"event=qr-error risk=1 code=" + std::to_wstring (check.code));
            }
            else
            {
                qrStatus = L"扫码登录失败";
                qrDetail = check.message.empty () ? std::wstring (L"请稍后重试，或改用粘贴 Cookie 方式。") : check.message;
                Log (L"event=qr-error code=" + std::to_wstring (check.code) + L" detail=" + qrDetail);
            }
            break;
        }
        }
    }
    layoutDirty = true;
    EnsureLayout ();
    if (qrState == QrState::Error && qrRiskControl && rQrCookieBtn.right > rQrCookieBtn.left)
    {
        // Keep the guide button fully inside the visible drawer body [header.bottom, H] even at
        // minimum window height / high zoom; drawerScrollMax covers content below the button.
        float target = rQrCookieBtn.bottom - (H - 6.f);
        if (rQrCookieBtn.top - target < rDrawerHeader.bottom + 4.f)
            target = rQrCookieBtn.top - (rDrawerHeader.bottom + 4.f);
        if (target < 0.f)
            target = 0.f;
        if (target > drawerScrollMax)
            target = drawerScrollMax;
        if (std::fabs (drawerScroll - target) > 1e-3f)
        {
            drawerScroll = DrawerScrollSnapped (target);
            layoutDirty = true;
            EnsureLayout ();
        }
    }
    UpdateChildren ();
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::FocusCookieFromGuide ()
{
    if (! settingsOpen || ! hwnd)
        return;
    CollapseCombo (comboQuality);
    layoutDirty = true;
    EnsureLayout ();
    float target = rCookieBox.top - rDrawerHeader.bottom - 8.f;
    if (target < 0.f)
        target = 0.f;
    if (target > drawerScrollMax)
        target = drawerScrollMax;
    drawerScroll = DrawerScrollSnapped (target);
    layoutDirty = true;
    EnsureLayout ();
    UpdateChildren ();
    if (editCookie)
        SetFocus (editCookie);
    const bool focused = editCookie && GetFocus () == editCookie;
    const bool inView = editCookie && rCookieEdit.top - drawerScroll >= rDrawerHeader.bottom - 0.5f &&
                        rCookieEdit.bottom - drawerScroll <= H + 0.5f;
    Log (std::wstring (L"event=qr-cookie-guide focus=") + (focused ? L"1" : L"0") +
         L" visible=" + (inView ? L"1" : L"0") + L" scroll=" +
         std::to_wstring (static_cast<long long> (std::lround (drawerScroll))));
    InvalidateRect (hwnd, nullptr, FALSE);
}

// --- in-plugin update (settings drawer section 05) -----------------------------------------

bool NativeUi::Impl::UpdateButtonEnabled () const
{
    return updateState != UpdateState::Checking && updateState != UpdateState::Cancelling &&
           updateState != UpdateState::Launched;
}

std::wstring NativeUi::Impl::UpdateButtonLabel () const
{
    switch (updateState)
    {
    case UpdateState::Checking:
        return L"正在检查…";
    case UpdateState::Downloading:
        return L"取消下载";
    case UpdateState::Cancelling:
        return L"正在取消…";
    case UpdateState::ReadyToInstall:
        return L"安装更新";
    case UpdateState::Launched:
        return L"安装器运行中";
    case UpdateState::Error:
        return L"重试更新";
    case UpdateState::Idle:
    case UpdateState::UpToDate:
    case UpdateState::Ahead:
    default:
        return L"检查更新";
    }
}

std::wstring NativeUi::Impl::UpdateStatusForProgress () const
{
    std::wstring s = L"发现新版本 v" + updateLatestVersion + L"，正在下载";
    if (updateTotal > 0)
    {
        const uint64_t pct = std::min<uint64_t> (100, updateGot * 100 / updateTotal);
        s += L" " + std::to_wstring (pct) + L"%（" + FormatBytes (updateGot) + L" / " +
             FormatBytes (updateTotal) + L"）";
    }
    else if (updateGot > 0)
    {
        s += L" " + FormatBytes (updateGot);
    }
    else
    {
        s += L"…";
    }
    return s;
}

std::wstring NativeUi::Impl::FitStatusText (const std::wstring& text, IDWriteTextFormat* fmt, float width,
                                            float maxHeight)
{
    if (text.empty () || gfx.Measure (text, fmt, width).height <= maxHeight + 0.5f)
        return text;
    std::wstring cut = text;
    while (cut.size () > 4 && gfx.Measure (cut + L"…", fmt, width).height > maxHeight + 0.5f)
        cut.resize (cut.size () - 2);
    return cut + L"…";
}

void NativeUi::Impl::UpdateButtonAction ()
{
    switch (updateState)
    {
    case UpdateState::Idle:
    case UpdateState::UpToDate:
    case UpdateState::Ahead:
    case UpdateState::Error:
        StartUpdateCheck ();
        break;
    case UpdateState::Downloading:
        CancelUpdateDownload ();
        break;
    case UpdateState::ReadyToInstall:
        InstallUpdateAction ();
        break;
    default:
        break; // Checking / Cancelling / Launched: disabled states
    }
}

void NativeUi::Impl::StartUpdateCheck ()
{
    if (! hwnd)
        return;
    if (updateState == UpdateState::Checking || updateState == UpdateState::Downloading ||
        updateState == UpdateState::Cancelling || updateState == UpdateState::Launched)
        return;
    StopUpdateThread (false);
    const uint64_t token = updateToken;
    updateState = UpdateState::Checking;
    updateStatus = L"正在检查最新版本…";
    updateError.clear ();
    updateLatestVersion.clear ();
    updateSetupName.clear ();
    updateSetupPath.clear ();
    updateExpectedSha256.clear ();
    updateGot = 0;
    updateTotal = 0;
    layoutDirty = true;
    EnsureLayout ();
    UpdateChildren ();
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
    auto ctx = std::make_shared<UpdateContext> ();
    ctx->target = hwnd;
    ctx->token = token;
    updateCtx = ctx;
    const std::wstring dataDir = Runtime::DataDir ().wstring ();
    const std::wstring current = Update::CurrentVersion ();
    ctx->thread = std::thread ([ctx, dataDir, current] () { RunUpdateThread (ctx, dataDir, current); });
}

void NativeUi::Impl::CancelUpdateDownload ()
{
    if (updateState != UpdateState::Downloading)
        return;
    if (updateCtx)
        updateCtx->cancel.Cancel ();
    updateState = UpdateState::Cancelling;
    updateStatus = L"正在取消下载…";
    layoutDirty = true;
    EnsureLayout ();
    UpdateChildren ();
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
    Log (L"event=update-cancel");
}

void NativeUi::Impl::InstallUpdateAction ()
{
    if (updateState != UpdateState::ReadyToInstall)
        return;
    const Update::VerifyResult verify = Update::VerifyDownloadedPackage (updateSetupPath, updateExpectedSha256);
    if (! verify.ok)
    {
        updateState = UpdateState::Error;
        updateError = verify.error.empty () ? L"安装包校验失败，请重新下载" : verify.error;
        updateStatus = updateError;
        Log (L"event=update-launch ok=0 error=" + updateError);
    }
    else
    {
        const Update::InstallLocation loc = Update::ReadInstallLocation ();
        const Update::LaunchResult launch =
            Update::LaunchInstaller (updateSetupPath, loc, static_cast<unsigned long> (GetCurrentProcessId ()));
        if (! launch.ok)
        {
            updateState = UpdateState::Error;
            updateError = launch.error.empty () ? L"启动安装器失败" : launch.error;
            updateStatus = updateError;
            Log (L"event=update-launch ok=0 error=" + updateError);
        }
        else
        {
            updateState = UpdateState::Launched;
            updateStatus = L"安装器已启动，请保存工程后退出 FL Studio 以自动完成更新";
            Log (L"event=update-launch ok=1 ver=" + updateLatestVersion);
        }
    }
    layoutDirty = true;
    EnsureLayout ();
    UpdateChildren ();
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::StopUpdateThread (bool waitForExit)
{
    std::shared_ptr<UpdateContext> ctx = std::move (updateCtx);
    updateCtx.reset ();
    updateToken++;
    if (! ctx)
        return;
    ctx->cancel.Cancel ();
    if (ctx->finished.load ())
    {
        if (ctx->thread.joinable ())
            ctx->thread.join ();
        return;
    }
    if (waitForExit)
        ctx->WaitFinished (3000);
    if (ctx->finished.load ())
    {
        if (ctx->thread.joinable ())
            ctx->thread.join ();
        return;
    }
    // The worker only touches its shared context and a raw HWND, so it finishes on its own
    // after the UI has moved on; detaching keeps teardown off the UI thread.
    if (ctx->thread.joinable ())
        ctx->thread.detach ();
}

void NativeUi::Impl::RunUpdateThread (std::shared_ptr<UpdateContext> ctx, std::wstring dataDir,
                                      std::wstring currentVersion)
{
    struct FinishGuard
    {
        UpdateContext* ctx;
        ~FinishGuard () { ctx->MarkFinished (); }
    } finishGuard {ctx.get ()};
    auto pushDone = [&ctx] (UpdateDoneKind kind, const std::wstring& error) {
        UpdateMsgOwner m (NewUpdateMsg ());
        m->kind = UpdateMsgKind::Done;
        m->doneKind = kind;
        m->error = error;
        ctx->Push (m.release ());
    };
    try
    {
        const Update::CheckResult check = Update::CheckLatest (currentVersion, &ctx->cancel);
        if (check.cancelled || ctx->cancel.Cancelled ())
        {
            pushDone (UpdateDoneKind::Cancelled, L"已取消");
            return;
        }
        if (check.outcome == Update::CheckOutcome::Error)
        {
            pushDone (UpdateDoneKind::CheckError, check.error);
            return;
        }
        if (check.outcome == Update::CheckOutcome::UpToDate || check.outcome == Update::CheckOutcome::Ahead)
        {
            UpdateMsgOwner m (NewUpdateMsg ());
            m->kind = UpdateMsgKind::Done;
            m->doneKind = check.outcome == Update::CheckOutcome::UpToDate ? UpdateDoneKind::UpToDate
                                                                          : UpdateDoneKind::Ahead;
            m->version = check.release.version.empty () ? check.release.tagName : check.release.version;
            ctx->Push (m.release ());
            return;
        }
        {
            UpdateMsgOwner found (NewUpdateMsg ());
            found->kind = UpdateMsgKind::Found;
            found->version = check.release.version;
            found->setupName = check.release.setupName;
            ctx->Push (found.release ());
        }
        const Update::DownloadResult dl = Update::DownloadRelease (
            check.release, dataDir, &ctx->cancel,
            [&ctx] (uint64_t got, uint64_t total) {
                UpdateMsgOwner p (NewUpdateMsg ());
                p->kind = UpdateMsgKind::Progress;
                p->got = got;
                p->total = total;
                ctx->Push (p.release ());
            });
        if (dl.cancelled || ctx->cancel.Cancelled ())
        {
            pushDone (UpdateDoneKind::Cancelled, L"已取消");
            return;
        }
        if (! dl.ok)
        {
            pushDone (UpdateDoneKind::DownloadError, dl.error);
            return;
        }
        UpdateMsgOwner m (NewUpdateMsg ());
        m->kind = UpdateMsgKind::Done;
        m->doneKind = UpdateDoneKind::Downloaded;
        m->version = dl.version;
        m->setupName = dl.setupName;
        m->setupPath = dl.setupPath;
        m->expectedSha256 = dl.expectedSha256;
        m->bytes = dl.bytes;
        ctx->Push (m.release ());
    }
    catch (const std::exception&)
    {
        pushDone (UpdateDoneKind::CheckError, L"检查更新时发生异常，请稍后重试");
    }
    catch (...)
    {
        pushDone (UpdateDoneKind::CheckError, L"检查更新时发生异常，请稍后重试");
    }
}

void NativeUi::Impl::DrainUpdatePending ()
{
    std::shared_ptr<UpdateContext> ctx = updateCtx;
    if (! ctx)
        return;
    const std::vector<UpdateMsg*> batch = ctx->TakePending ();
    std::vector<UpdateMsgOwner> owners;
    owners.reserve (batch.size ());
    for (UpdateMsg* raw : batch)
        owners.emplace_back (raw);
    for (auto& owner : owners)
        OnUpdateMessage (owner.get ());
}

void NativeUi::Impl::OnUpdateMessage (UpdateMsg* msg)
{
    if (! msg || msg->token == 0 || msg->token != updateToken)
        return;
    if (updateState == UpdateState::Idle || updateState == UpdateState::UpToDate ||
        updateState == UpdateState::Ahead || updateState == UpdateState::ReadyToInstall ||
        updateState == UpdateState::Launched || updateState == UpdateState::Error)
        return; // terminal state of this generation: ignore late messages
    switch (msg->kind)
    {
    case UpdateMsgKind::Found:
        updateLatestVersion = msg->version;
        updateSetupName = msg->setupName;
        updateGot = 0;
        updateTotal = 0;
        updateState = UpdateState::Downloading;
        updateStatus = UpdateStatusForProgress ();
        Log (L"event=update-check ok=1 newer=1 current=" + Update::CurrentVersion () + L" latest=" +
             updateLatestVersion);
        break;
    case UpdateMsgKind::Progress:
        if (updateState != UpdateState::Downloading)
            break; // keep the "正在取消下载…" text while Cancelling
        updateGot = msg->got;
        updateTotal = msg->total;
        updateStatus = UpdateStatusForProgress ();
        break;
    case UpdateMsgKind::Done:
        switch (msg->doneKind)
        {
        case UpdateDoneKind::Cancelled:
            updateState = UpdateState::Idle;
            updateStatus = L"已取消下载";
            updateError.clear ();
            updateGot = 0;
            updateTotal = 0;
            Log (L"event=update-download ok=0 cancelled=1");
            break;
        case UpdateDoneKind::CheckError:
            updateState = UpdateState::Error;
            updateError = msg->error.empty () ? L"检查更新失败" : msg->error;
            updateStatus = updateError;
            Log (L"event=update-check ok=0 error=" + updateError);
            break;
        case UpdateDoneKind::UpToDate:
            updateState = UpdateState::UpToDate;
            updateStatus = L"已是最新版本";
            updateError.clear ();
            Log (L"event=update-check ok=1 newer=0 reason=uptodate current=" + Update::CurrentVersion () +
                 L" latest=" + msg->version);
            break;
        case UpdateDoneKind::Ahead:
            updateState = UpdateState::Ahead;
            updateStatus = L"当前版本高于最新发布版";
            updateError.clear ();
            Log (L"event=update-check ok=1 newer=0 reason=ahead current=" + Update::CurrentVersion () +
                 L" latest=" + msg->version);
            break;
        case UpdateDoneKind::Downloaded:
            updateState = UpdateState::ReadyToInstall;
            updateLatestVersion = msg->version;
            updateSetupName = msg->setupName;
            updateSetupPath = msg->setupPath;
            updateExpectedSha256 = msg->expectedSha256;
            updateGot = msg->bytes;
            updateTotal = msg->bytes;
            updateStatus = L"新版本 v" + msg->version + L" 已下载并通过 SHA-256 校验，请保存工程";
            updateError.clear ();
            Log (L"event=update-download ok=1 ver=" + msg->version + L" bytes=" +
                 std::to_wstring (msg->bytes) + L" sha256=" + msg->expectedSha256);
            break;
        case UpdateDoneKind::DownloadError:
            updateState = UpdateState::Error;
            updateError = msg->error.empty () ? L"下载更新失败" : msg->error;
            updateStatus = updateError;
            Log (L"event=update-download ok=0 error=" + updateError);
            break;
        }
        break;
    }
    layoutDirty = true;
    EnsureLayout ();
    UpdateChildren ();
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::OpenSettings ()
{
    if (settingsOpen)
        return;
    settingsOpen = true;
    pendingLinkFocus = false;
    if (editCookie)
    SetCookieEditText (config.cookie);
    PopulateCombos ();
    saveStatus.clear ();
    saveStatusKind = 0;
    drawerScroll = 0.f;
    layoutDirty = true;
    EnsureLayout ();
    StartDrawerAnim (1.f);
    UpdateChildren ();
    Log (L"event=open-settings");
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::CloseSettings ()
{
    if (! settingsOpen)
        return;
    // Hand focus to a plugin-owned window before hiding/collapsing drawer controls; otherwise
    // Windows can hand focus back to the host's outer window (Delete/Space would edit host tracks).
    if (FocusInDrawerControls ())
        ReturnDrawerFocusToPlugin ();
    settingsOpen = false;
    CollapseCombo (comboQuality);
    if (qrState != QrState::Idle || qrCtx)
    {
        // Only signals cancellation and hands the worker its shared context; never joins on
        // the UI thread, so closing the drawer stays instant on a hung QR poll.
        StopQrThread (false);
        ResetQrState ();
        Log (L"event=qr-cancel");
    }
    // The QR block changes the drawer height: recompute the layout before positioning children,
    // otherwise the saved layout (with the QR gap) leaks into the next drawer open.
    layoutDirty = true;
    EnsureLayout ();
    StartDrawerAnim (0.f);
    UpdateChildren ();
    Log (L"event=close-settings");
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::StartDrawerAnim (float target)
{
    if (! hwnd)
        return;
    drawerTarget = target;
    drawerFrom = drawerAnim;
    const float dist = std::fabs (drawerTarget - drawerFrom);
    animDurationSec = std::max (0.06, 0.19 * static_cast<double> (dist));
    animStartSec = NowSeconds ();
    animating = true;
    SyncDropTimer (); // the drawer covers the drop zone: stop the stripe repaint timer while it is up
    // WM_TIMER is clamped to the ~15.6 ms system tick unless the timer resolution is raised;
    // raise it for the short animation so frames land on an even cadence.
    if (! timerPeriodRaised)
    {
        timeBeginPeriod (1);
        timerPeriodRaised = true;
    }
    SetTimer (hwnd, kTimerDrawer, 15, nullptr);
}

void NativeUi::Impl::FinishDrawerTimer ()
{
    if (hwnd)
        KillTimer (hwnd, kTimerDrawer);
    if (timerPeriodRaised)
    {
        timeEndPeriod (1);
        timerPeriodRaised = false;
    }
}
void NativeUi::Impl::SaveSettingsAction ()
{
    if (! settingsOpen)
        return;
    std::wstring cookieText = Text::NormalizeCookie (GetControlText (editCookie));
    std::wstring quality = L"lossless";
    if (comboQuality)
    {
        const int sel = static_cast<int> (SendMessageW (comboQuality, CB_GETCURSEL, 0, 0));
        if (sel == 1)
            quality = L"exhigh";
        else if (sel == 2)
            quality = L"standard";
    }
    Config next = config;
    next.quality = quality;
    // The legacy `font` JSON field is left untouched: the UI font is fixed to the embedded MiSans
    // Bold, so kCfgFont and next.font are never written by the UI.
    // Cookie is only written when the user actually edited the box (the on-disk value may be a
    // newer login state written by another instance); saving never touches zoom.
    unsigned fields = kCfgQuality;
    if (cookieEdited)
    {
        next.cookie = cookieText;
        fields |= kCfgCookie;
    }
    std::wstring err;
    Config merged;
    if (! next.SaveFields (fields, &err, &merged))
    {
        saveStatus = err.empty () ? L"保存失败" : err;
        saveStatusKind = 2;
        InvalidateUi ();
        return;
    }
    AdoptMergedConfig (merged);
    if (editCookie)
    SetCookieEditText (config.cookie);
    ApplyFonts ();
    PopulateCombos ();
    saveStatus = L"已保存 · 音质 " + QualitySettingLabel (config.quality);
    saveStatusKind = 1;
    Log (L"event=saveSettings ok=1 quality=" + config.quality +
         L" cookieSet=" + (config.cookie.empty () ? L"0" : L"1"));
    InvalidateUi ();
}

void NativeUi::Impl::ClearCacheAction ()
{
    if (busy && ! workerDone.load ())
    {
        saveStatus = L"正在下载，请稍后再试";
        saveStatusKind = 2;
        InvalidateUi ();
        return;
    }
    const Runtime::CacheClearResult cleared = Runtime::ClearCache ();
    if (! cleared.ok)
    {
        saveStatus = cleared.error.empty () ? L"清理缓存失败" : cleared.error;
        saveStatusKind = 2;
        Log (L"event=clearCache ok=0");
        InvalidateUi ();
        return;
    }
    saveStatus = L"已清理缓存：删除 " + std::to_wstring (cleared.removedFiles) + L" 个文件";
    saveStatusKind = 1;
    Log (L"event=clearCache ok=1 removed=" + std::to_wstring (cleared.removedFiles));
    if (hasTrack)
    {
        CancelAnalysisAndReset ();
        trFilePath.clear ();
        trCacheReady = false;
        trCached = false;
        trDowngraded = false;
        trFileSize = 0;
        trUrlSize = 0;
        trQualityNote = L"缓存已清空，如需继续拖拽请重新解析该曲目";
        footerStatus = L"缓存已清理，请重新解析";
    }
    SyncDropTimer ();
    InvalidateUi ();
    if (projectStore)
        SyncProjectStateToStore ();
}

// Applies the merged on-disk config returned by Config::SaveFields (T04): fields written by other
// instances (e.g. a fresh login state) are adopted here without discarding them.
void NativeUi::Impl::AdoptMergedConfig (const Config& merged)
{
    const int oldZoom = config.zoom;
    const std::wstring oldQuality = config.quality;
    config = merged;
    config.corrupt = false;
    config.loadNote.clear ();
    config.corruptBackup.clear ();
    if (config.quality != oldQuality)
        PopulateCombos ();
    if (config.zoom != oldZoom)
    {
        SyncScale ();
        ApplyControlMetrics ();
        layoutDirty = true;
        EnsureLayout ();
        UpdateChildren ();
    }
}

// Sets the Cookie edit box from code (never counts as a user edit) and clears the dirty flag.
void NativeUi::Impl::SetCookieEditText (const std::wstring& text)
{
    cookieEditProgrammatic = true;
    if (editCookie)
        SetWindowTextW (editCookie, text.c_str ());
    cookieEditProgrammatic = false;
    cookieEdited = false;
}
void NativeUi::Impl::ApplyZoom (int deltaSteps, bool persist)
{
    const int next = std::clamp (config.zoom + deltaSteps, kZoomMin, kZoomMax);
    if (next == config.zoom)
        return;
    if (persist)
    {
        Config updated = config;
        updated.zoom = next;
        std::wstring err;
        Config merged;
        if (! updated.SaveFields (kCfgZoom, &err, &merged))
        {
            ShowBanner (0, err.empty () ? L"保存缩放设置失败" : err);
            footerStatus = L"缩放保存失败";
            InvalidateUi ();
            return;
        }
        AdoptMergedConfig (merged);
    }
    else
    {
        config.zoom = next;
    }
    SyncScale ();
    ApplyControlMetrics ();
    ApplyFonts ();
    layoutDirty = true;
    EnsureLayout ();
    UpdateChildren ();
    footerStatus = L"界面缩放 " + std::to_wstring (config.zoom) + L"%";
    Log (L"event=zoom value=" + std::to_wstring (config.zoom) + L" layout=" +
         std::to_wstring (static_cast<int> (std::lround (W))) + L"x" +
         std::to_wstring (static_cast<int> (std::lround (H))) + L" px=" + std::to_wstring (pxW) + L"x" +
         std::to_wstring (pxH));
    InvalidateUi ();
}

// T05 test hook: logs the measured layout metrics (brand width, tab widths, drawer hint heights
// and a direct Measure probe) so editortest can prove a surviving instance keeps measuring after
// another instance on the same UI thread has been shut down.
void NativeUi::Impl::LogLayoutMetrics ()
{
    layoutDirty = true;
    EnsureLayout ();
    const D2D1_SIZE_F brand = gfx.Measure (L"NETMUSIC", gfx.Format (14.5f, 800, 8), 200.f);
    const D2D1_SIZE_F probe = gfx.Measure (L"NETMUSIC 解析 节拍", gfx.Format (11.5f, 600, 4 | 8), 200.f);
    // The tab rects are clamped to 58 DIP by the layout, so also log the raw tab label widths.
    IDWriteTextFormat* fTab = gfx.Format (11.5f, 600, 4 | 8);
    const D2D1_SIZE_F tabParseText = gfx.Measure (L"解析", fTab, 200.f);
    const D2D1_SIZE_F tabBeatText = gfx.Measure (L"节拍", fTab, 200.f);
    wchar_t buf[512];
    std::swprintf (buf, 512,
                   L"event=layout-metrics brand=%.2f tabParse=%.2f tabBeat=%.2f tabParseText=%.2f "
                   L"tabBeatText=%.2f cookieHint=%.2f qualityHint=%.2f fontHint=%.2f probeW=%.2f probeH=%.2f",
                   brand.width, rTabParse.right - rTabParse.left, rTabBeat.right - rTabBeat.left,
                   tabParseText.width, tabBeatText.width, rCookieHint.bottom - rCookieHint.top,
                   rQualityHint.bottom - rQualityHint.top, rFontHint.bottom - rFontHint.top, probe.width,
                   probe.height);
    Log (buf);
}

// T10 test hook: logs the rectangles laid out for the current width/zoom/page so editortest can
// prove tabs/zoom stepper and BPM/unit/key never intersect, plus the exact hint string that
// RenderBeat draws (the same kBeatHintText constant).
void NativeUi::Impl::LogLayoutRects ()
{
    layoutDirty = true;
    EnsureLayout ();
    auto rectStr = [] (const D2D1_RECT_F& r) {
        wchar_t b[128];
        std::swprintf (b, 128, L"%.2f,%.2f,%.2f,%.2f", r.left, r.top, r.right, r.bottom);
        return std::wstring (b);
    };
    wchar_t head[320];
    std::swprintf (head, 320, L"event=layout-rects page=%d zoom=%d px=%dx%d dpi=%u w=%.2f h=%.2f", page,
                   config.zoom, pxW, pxH, static_cast<unsigned> (dpi), W, H);
    std::wstring line = head;
    line += L" topbarAuth=" + std::to_wstring (static_cast<int> (topbarAuth));
    line += L" topbarBrand=" + std::wstring (topbarShowBrand ? L"1" : L"0");
    line += L" topbarTabs=" + std::wstring (topbarTabsCompact ? L"1" : L"0");
    line += L" topbarSettings=" + std::wstring (topbarSettingsCompact ? L"1" : L"0");
    line += L" versionMode=" + std::to_wstring (topbarVersionMode);
    line += L" topbarEmergency=" + std::wstring (topbarEmergency ? L"1" : L"0");
    line += L" beatStacked=" + std::wstring (beatLayoutStacked ? L"1" : L"0");
    const std::wstring bpmDisplay = BpmText ();
    line += L" bpmDisplay=" + (bpmDisplay.empty () ? std::wstring (L"--") : bpmDisplay);
    auto add = [&] (const wchar_t* name, const D2D1_RECT_F& r) {
        line += L" ";
        line += name;
        line += rectStr (r);
    };
    add (L"tabParse=", rTabParse);
    add (L"tabBeat=", rTabBeat);
    add (L"zoomOut=", rZoomOut);
    add (L"zoomValue=", rZoomValue);
    add (L"zoomIn=", rZoomIn);
    add (L"settings=", rSettingsBtn);
    add (L"auth=", rAuthPill);
    add (L"version=", rTopVersion);
    add (L"footer=", rFooter);
    add (L"beatPanel=", rBeatPanel);
    add (L"bpm=", rBeatBpm);
    add (L"bpmUnit=", rBeatBpmUnit);
    add (L"keyLabel=", rBeatKeyLabel);
    add (L"keyValue=", rBeatKeyValue);
    add (L"beatStatus=", rBeatStatus);
    add (L"beatHint=", rBeatHint);
    add (L"beatCopy=", rBeatCopyBtn);
    add (L"beatRetry=", rBeatRetryBtn);
    add (L"drawerHeader=", rDrawerHeader);
    add (L"drawerClose=", rDrawerClose);
    add (L"cookieBox=", rCookieBox);
    add (L"cookieEdit=", rCookieEdit);
    add (L"saveBtn=", rSaveBtn);
    add (L"updateBtn=", rUpdateBtn);
    add (L"qualityCombo=", rQualityCombo);
    add (L"linkEdit=", rLinkEdit);
    add (L"cover=", rCover);
    line += L" drawerAnim=" + std::to_wstring (drawerAnim);
    line += L" drawerScroll=" + std::to_wstring (drawerScroll);
    line += L" drawerScrollMax=" + std::to_wstring (drawerScrollMax);
    const float drawerDx = drawerAnim > 0.02f ? ((W - drawerWidth * drawerAnim) - (W - drawerWidth)) : 0.f;
    wchar_t ddxBuf[64];
    std::swprintf (ddxBuf, 64, L"%.3f", drawerDx);
    line += L" drawerDx=";
    line += ddxBuf;
    line += L" settingsOpen=" + std::to_wstring (settingsOpen ? 1 : 0);
    line += L" authAuthed=" + std::to_wstring (! config.cookie.empty () ? 1 : 0);
    line += L" authText=" + topbarAuthText;
    line += L" qrState=" + std::to_wstring (static_cast<int> (qrState));
    line += L" qrRisk=" + std::to_wstring (qrRiskControl ? 1 : 0);
    auto hexW = [] (const std::wstring& w) {
        const std::string u8 = Text::ToUtf8 (w);
        static const char kDigits[] = "0123456789abcdef";
        std::wstring hex;
        hex.reserve (u8.size () * 2);
        for (unsigned char c : u8)
        {
            hex.push_back (static_cast<wchar_t> (kDigits[c >> 4]));
            hex.push_back (static_cast<wchar_t> (kDigits[c & 0xF]));
        }
        return hex;
    };
    line += L" qrStatusHex=" + (qrStatus.empty () ? std::wstring (L"-") : hexW (qrStatus));
    line += L" qrDetailHex=" + (qrDetail.empty () ? std::wstring (L"-") : hexW (qrDetail));
    line += L" updateState=" + std::to_wstring (static_cast<int> (updateState));
    line += L" updateStatusHex=" + (updateStatusShown.empty () ? std::wstring (L"-") : hexW (updateStatusShown));
    add (L"qrBtn=", rQrBtn);
    add (L"qrBox=", rQrBox);
    add (L"qrCookieBtn=", rQrCookieBtn);
    line += L" hint=";
    line += kBeatHintText;
    line += L" rendered=";
    line += lastBeatHintRendered;
    Log (line);
}

// T05 test hook: the UI font is fixed to the embedded MiSans Bold, so a requested family is only
// logged and ignored (config.font is never read or written); ApplyFonts re-applies the same face.
void NativeUi::Impl::ApplyFontTest (const std::wstring& family)
{
    ApplyFonts ();
    layoutDirty = true;
    EnsureLayout ();
    UpdateChildren ();
    Log (L"event=font-test family=" + family);
    InvalidateUi ();
}

bool NativeUi::Impl::ValidateDropFile (std::wstring& outPath)
{
    outPath.clear ();
    if (! hasTrack || trFilePath.empty ())
        return false;
    if (! trCacheReady)
    {
        Log (L"event=drag-rejected reason=cache-missing");
        ShowBanner (1, L"曲目缓存已清理，请重新解析该曲目后再拖拽");
        footerStatus = L"缓存已清理，请重新解析";
        InvalidateUi ();
        return false;
    }
    std::error_code ec;
    const Path path (trFilePath);
    if (! std::filesystem::exists (path, ec) || ! std::filesystem::is_regular_file (path, ec) ||
        std::filesystem::file_size (path, ec) == 0)
    {
        Log (L"event=drag-rejected reason=missing");
        ShowBanner (0, L"音频文件不存在，请先解析并下载曲目");
        footerStatus = L"拖拽失败";
        InvalidateUi ();
        return false;
    }
    const Path cacheRoot = std::filesystem::weakly_canonical (Runtime::CacheDir (), ec);
    ec.clear ();
    const Path filePath = std::filesystem::weakly_canonical (path, ec);
    const std::wstring rootLower = Text::ToLower (cacheRoot.wstring ());
    const std::wstring fileLower = Text::ToLower (filePath.wstring ());
    const bool inside = ! rootLower.empty () && fileLower.size () > rootLower.size () &&
                        fileLower.compare (0, rootLower.size (), rootLower) == 0 &&
                        (fileLower[rootLower.size ()] == L'\\' || fileLower[rootLower.size ()] == L'/');
    if (! inside)
    {
        Log (L"event=drag-rejected reason=outside-cache");
        ShowBanner (0, L"仅允许拖拽缓存目录中的音频文件");
        footerStatus = L"拖拽失败";
        InvalidateUi ();
        return false;
    }
    outPath = filePath.wstring ();
    return true;
}

void NativeUi::Impl::CopyDropFileToClipboard ()
{
    std::wstring finalPath;
    if (! ValidateDropFile (finalPath))
        return;
    if (! Drag::CopyFilesToClipboard ({finalPath}, hwnd))
    {
        Log (L"event=copy-file ok=0");
        ShowBanner (0, L"无法写入剪贴板，请稍后重试或按住拖拽区拖入轨道");
        footerStatus = L"复制到剪贴板失败";
        InvalidateUi ();
        return;
    }
    copiedUntilSec = NowSeconds () + 1.2;
    footerStatus = L"已复制音频文件到剪贴板 · 在 FL Studio 轨道按 Ctrl+V 粘贴";
    Log (L"event=copy-file ok=1 file=" + BaseName (finalPath));
    InvalidateUi ();
}

void NativeUi::Impl::StartDrag ()
{
    if (dragging || oleDragActive_)
        return;
    std::wstring finalPath;
    if (! ValidateDropFile (finalPath))
        return;
    // oleDragActive_ marks that this stack frame will touch members after DoDragDrop returns;
    // Destroy()/removed() must not free Impl until CompleteDrag finishes the state write-back.
    oleDragActive_ = true;
    dragging = true;
    DWORD effect = 0;
    HRESULT hr = E_FAIL;
    try
    {
        footerStatus = L"拖拽中… 将文件拖到 FL Studio 轨道或播放列表";
        InvalidateUi ();
        if (hwnd)
            RedrawWindow (hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        Log (L"event=drag-start file=" + BaseName (finalPath));
        struct OleScope
        {
            bool initialized = false;
            OleScope () { initialized = SUCCEEDED (OleInitialize (nullptr)); }
            ~OleScope ()
            {
                if (initialized)
                    OleUninitialize ();
            }
            OleScope (const OleScope&) = delete;
            OleScope& operator= (const OleScope&) = delete;
        } oleScope;
        hr = Drag::DoDragFiles ({finalPath}, &effect);
    }
    catch (const std::exception&)
    {
        hr = E_FAIL;
        effect = 0;
        try
        {
            Log (L"event=drag-exception kind=std");
        }
        catch (...)
        {
        }
    }
    catch (...)
    {
        hr = E_FAIL;
        effect = 0;
        try
        {
            Log (L"event=drag-exception kind=unknown");
        }
        catch (...)
        {
        }
    }
    try
    {
        Log (L"event=drag-end hr=0x" + Hex32 (static_cast<unsigned long> (hr)) + L" effect=" +
             std::to_wstring (effect));
    }
    catch (...)
    {
    }
    CompleteDrag (hr, effect); // may free this via CompleteDeferredDestroy; no member access after
}

void NativeUi::Impl::CompleteDrag (HRESULT hr, DWORD effect)
{
    dragging = false;
    if (hr == DRAGDROP_S_DROP)
        footerStatus = std::wstring (L"已拖出音频文件") + (effect == DROPEFFECT_COPY ? L" · 复制到目标" : L"");
    else
        footerStatus = L"拖拽已取消";
    InvalidateUi ();
    oleDragActive_ = false;
    if (destroyPending_)
        CompleteDeferredDestroy ();
}

void NativeUi::Impl::UpdateHover (float x, float y)
{
    EnsureLayout ();
    const int w = HitTest (x, y);
    if (w == hover)
        return;
    hover = w;
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::OnLButtonDown (float x, float y)
{
    EnsureLayout ();
    const int w = HitTest (x, y);
    if (drawerAnim > 0.02f)
    {
        if (w == WScrim)
        {
            // The URL EDIT is hidden behind the drawer, so a scrim click over the URL box closes
            // the drawer and then puts the caret where the click landed (same as before the fix).
            if (page == 0 && InRect (rLinkBox, x, y))
            {
                pendingLinkFocus = true;
                pendingLinkX = x;
                pendingLinkY = y;
            }
            CloseSettings ();
            return;
        }
        if (w == WCookieBox)
        {
            D2D1_RECT_F er = rCookieEdit;
            er.top -= drawerScroll;
            er.bottom -= drawerScroll;
            FocusEditAt (editCookie, er, x, y);
            return;
        }
        if (w == WSettingsClose || w == WSave || w == WClearCache || w == WQrLogin || w == WQrCookieGuide ||
            w == WUpdateAction)
        {
            active = w;
            SetCapture (hwnd);
            InvalidateRect (hwnd, nullptr, FALSE);
        }
        return;
    }
    if (w == WLinkBox)
    {
        FocusEditAt (editLink, rLinkEdit, x, y);
        return;
    }
    if (w == WDrop)
    {
        // Press-and-hold starts a potential drag; a release without crossing the system drag
        // threshold is a single click that copies the cached audio file to the clipboard.
        dragPending = true;
        dragDownPt = D2D1_POINT_2F {x, y};
        active = WDrop;
        SetFocus (hwnd);
        SetCapture (hwnd);
        InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
    if (w != WNone)
    {
        active = w;
        SetCapture (hwnd);
        InvalidateRect (hwnd, nullptr, FALSE);
    }
    else
    {
        SetFocus (hwnd);
    }
}

void NativeUi::Impl::OnLButtonUp (float x, float y)
{
    EnsureLayout ();
    const int a = active;
    active = WNone;
    const bool wasDragPending = dragPending;
    dragPending = false;
    if (GetCapture () == hwnd)
        ReleaseCapture ();
    if (a == WNone)
        return;
    const int w = HitTest (x, y);
    if (wasDragPending && a == WDrop)
    {
        // Released inside the drag threshold: single click copies the cached audio file.
        if (w == WDrop)
            CopyDropFileToClipboard ();
        InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
    if (w != a)
    {
        InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
    switch (a)
    {
    case WZoomOut:
        ApplyZoom (-kZoomStep);
        break;
    case WZoomIn:
        ApplyZoom (kZoomStep);
        break;
    case WSettings:
        OpenSettings ();
        break;
    case WPaste:
        PasteLinkAction ();
        break;
    case WParse:
        StartResolve ();
        break;
    case WClear:
        if (editLink)
        {
            SetWindowTextW (editLink, L"");
            SetFocus (editLink);
        }
        InvalidateUi ();
        break;
    case WCancel:
        CancelResolve ();
        break;
    case WBannerClose:
        HideBanner ();
        break;
    case WSettingsClose:
        CloseSettings ();
        break;
    case WSave:
        SaveSettingsAction ();
        break;
    case WClearCache:
        ClearCacheAction ();
        break;
    case WUpdateAction:
        UpdateButtonAction ();
        break;
    case WQrLogin:
        StartQrLogin ();
        break;
    case WQrCookieGuide:
        FocusCookieFromGuide ();
        break;
    case WTabParse:
        SwitchPage (0);
        break;
    case WTabBeat:
        SwitchPage (1);
        break;
    case WBeatCopy:
        CopyBpmAction ();
        break;
    case WBeatRetry:
        StartAnalysis (true);
        break;
    default:
        break;
    }
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::OnMouseMove (float x, float y)
{
    if (! trackingMouse && hwnd)
    {
        TRACKMOUSEEVENT tme {};
        tme.cbSize = sizeof (tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd;
        TrackMouseEvent (&tme);
        trackingMouse = true;
    }
    if (dragPending && active == WDrop)
    {
        const float dx = (x - dragDownPt.x) * scale;
        const float dy = (y - dragDownPt.y) * scale;
        const float thresholdX = static_cast<float> (std::max (2, GetSystemMetrics (SM_CXDRAG)));
        const float thresholdY = static_cast<float> (std::max (2, GetSystemMetrics (SM_CYDRAG)));
        if (std::fabs (dx) >= thresholdX || std::fabs (dy) >= thresholdY)
        {
            dragPending = false;
            active = WNone;
            if (GetCapture () == hwnd)
                ReleaseCapture ();
            StartDrag ();
            return;
        }
    }
    UpdateHover (x, y);
}

void NativeUi::Impl::OnMouseLeave ()
{
    trackingMouse = false;
    if (hwnd && IsWindowVisible (hwnd))
    {
        // Re-evaluate against the real cursor position: moving from the parent onto a child
        // (e.g. the URL EDIT that covers most of the box) fires WM_MOUSELEAVE on the parent even
        // though the pointer is still inside the same clickable region.
        POINT pt {};
        if (GetCursorPos (&pt))
        {
            ScreenToClient (hwnd, &pt);
            const float s = scale > 0.f ? scale : 1.f;
            UpdateHover (pt.x / s, pt.y / s);
            return;
        }
    }
    if (hover != WNone)
    {
        hover = WNone;
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
    }
}

void NativeUi::Impl::OnMouseWheel (int delta)
{
    if (comboExpandedQuality)
    {
        ScrollComboList (comboQuality, delta);
        return;
    }
    if (drawerAnim <= 0.5f || ! hwnd)
        return;
    EnsureLayout ();
    const float before = drawerScroll;
    const float steps = static_cast<float> (delta) / static_cast<float> (WHEEL_DELTA);
    const float target = DrawerScrollSnapped (drawerScroll - steps * 48.f);
    // Clamped at an end or snapped onto the same device pixel: no child moved and no pixel changed,
    // so neither reposition nor repaint (keeps the drawer idle at zero paints).
    if (target == before)
        return;
    drawerScroll = target;
    Log (L"event=drawer-scroll y=" + std::to_wstring (static_cast<int> (std::lround (drawerScroll))) +
         L" max=" + std::to_wstring (static_cast<int> (std::lround (drawerScrollMax))));
    UpdateChildren ();
    InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::OnCommand (int id, int code, HWND ctl)
{
    (void) ctl;
    if (id == kIdCookie && code == EN_CHANGE)
    {
        if (! cookieEditProgrammatic)
            cookieEdited = true;
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
    if (id == kIdLink && code == EN_CHANGE)
    {
        if (editLink)
            InvalidateRect (editLink, nullptr, TRUE); // placeholder visibility follows text changes
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
    if ((id == kIdLink || id == kIdCookie) && (code == EN_SETFOCUS || code == EN_KILLFOCUS))
    {
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
    if (id == kIdQuality && code == CBN_SELCHANGE)
    {
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
    if (id == kIdQuality && code == CBN_CLOSEUP)
    {
        CollapseCombo (ctl);
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
}

LRESULT NativeUi::Impl::OnCtlColor (HDC hdc, HWND ctl, bool listBox)
{
    if (listBox)
    {
        SetTextColor (hdc, RGB (0xF3, 0xF3, 0xEF));
        SetBkColor (hdc, RGB (0x18, 0x18, 0x1B));
        return reinterpret_cast<LRESULT> (brushElevated);
    }
    SetTextColor (hdc, RGB (0xF3, 0xF3, 0xEF));
    if (ctl == editCookie || ctl == editLink)
    {
        SetBkColor (hdc, RGB (0x09, 0x09, 0x0A));
        return reinterpret_cast<LRESULT> (brushInputWell);
    }
    SetBkColor (hdc, RGB (0x18, 0x18, 0x1B));
    return reinterpret_cast<LRESULT> (brushElevated);
}

// Rebuilds the cached D2D->GDI bridge: an ID2D1DCRenderTarget bound to a 32bpp top-down DIB sized
// to the closed ComboBox field's client pixels. The native field is then painted by the same D2D
// routine as the drawer preview (DrawComboFace), so the handover from preview to native control
// at the end of the drawer slide shows identical glyphs and ink.
bool NativeUi::Impl::EnsureComboFieldCache (int wPx, int hPx)
{
    if (wPx <= 0 || hPx <= 0)
        return false;
    if (! comboFieldTarget)
    {
        ID2D1Factory* factory = gfx.Factory ();
        if (! factory)
            return false;
        D2D1_RENDER_TARGET_PROPERTIES props {};
        props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
        props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        props.dpiX = 96.f;
        props.dpiY = 96.f;
        props.usage = D2D1_RENDER_TARGET_USAGE_NONE;
        props.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;
        if (FAILED (factory->CreateDCRenderTarget (&props, &comboFieldTarget)) || ! comboFieldTarget)
        {
            comboFieldTarget = nullptr;
            return false;
        }
    }
    if (comboFieldDc && comboFieldBitmap && comboFieldW == wPx && comboFieldH == hPx)
        return true;
    HDC dc = CreateCompatibleDC (nullptr);
    if (! dc)
        return false;
    BITMAPINFO bmi {};
    bmi.bmiHeader.biSize = sizeof (BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = wPx;
    bmi.bmiHeader.biHeight = -hPx; // top-down rows match D2D's top-left origin
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection (dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (! bmp || ! bits)
    {
        if (bmp)
            DeleteObject (bmp);
        DeleteDC (dc);
        return false;
    }
    HGDIOBJ oldBmp = SelectObject (dc, bmp);
    if (comboFieldDc)
    {
        if (comboFieldOldBitmap)
            SelectObject (comboFieldDc, comboFieldOldBitmap);
        comboFieldOldBitmap = nullptr;
        DeleteDC (comboFieldDc);
        comboFieldDc = nullptr;
    }
    if (comboFieldBitmap)
    {
        DeleteObject (comboFieldBitmap);
        comboFieldBitmap = nullptr;
    }
    comboFieldDc = dc;
    comboFieldBitmap = bmp;
    comboFieldOldBitmap = oldBmp;
    comboFieldW = wPx;
    comboFieldH = hPx;
    return true;
}

void NativeUi::Impl::ReleaseComboFieldCache ()
{
    if (comboFieldDc)
    {
        if (comboFieldOldBitmap)
            SelectObject (comboFieldDc, comboFieldOldBitmap);
        comboFieldOldBitmap = nullptr;
        DeleteDC (comboFieldDc);
        comboFieldDc = nullptr;
    }
    if (comboFieldBitmap)
    {
        DeleteObject (comboFieldBitmap);
        comboFieldBitmap = nullptr;
    }
    comboFieldW = 0;
    comboFieldH = 0;
    if (comboFieldTarget)
    {
        comboFieldTarget->Release ();
        comboFieldTarget = nullptr;
    }
}

// Paints the closed ComboBox field: #18181B fill, Pal::Border frame (Pal::Accent while the control
// owns focus), the selected text and exactly one chevron. Used by the owner-draw path
// (WM_DRAWITEM with itemID == -1) and by the combo's own WM_PAINT / WM_PRINTCLIENT overpaint, so
// Windows' light themed drop-down button on the right can never reach the screen. Renders through
// the cached D2D DC target with the exact geometry and text format of the drawer preview; falls
// back to the plain GDI path when the D2D bridge is unavailable so the field is never left blank.
void NativeUi::Impl::PaintComboField (HDC hdc, const RECT& rc, HWND ctl)
{
    if (! hdc || rc.right <= rc.left || rc.bottom <= rc.top)
        return;
    const int wPx = static_cast<int> (rc.right - rc.left);
    const int hPx = static_cast<int> (rc.bottom - rc.top);
    const float s = scale > 0.f ? scale : 1.f;
    if (EnsureComboFieldCache (wPx, hPx))
    {
        RECT bind {0, 0, wPx, hPx};
        bool drawn = false;
        if (SUCCEEDED (comboFieldTarget->BindDC (comboFieldDc, &bind)))
        {
            const float dpi = EffDpi ();
            comboFieldTarget->SetDpi (dpi, dpi);
            comboFieldTarget->BeginDraw ();
            Com<ID2D1SolidColorBrush> brush;
            comboFieldTarget->CreateSolidColorBrush (Pal::Bg, brush.Put ());
            ScopedSolidBrush scope (comboFieldTarget, brush.Get ());
            comboFieldTarget->Clear (Hex (0x18181B));
            DrawComboFace (comboFieldTarget, gfx, D2D1_RECT_F {0.f, 0.f, wPx / s, hPx / s},
                           ComboCurrentText (ctl), ctl && GetFocus () == ctl);
            const HRESULT hr = comboFieldTarget->EndDraw ();
            drawn = SUCCEEDED (hr);
            if (! drawn)
                ReleaseComboFieldCache ();
        }
        if (drawn && BitBlt (hdc, rc.left, rc.top, wPx, hPx, comboFieldDc, 0, 0, SRCCOPY))
            return;
    }
    PaintComboFieldGdi (hdc, rc, ctl);
}

void NativeUi::Impl::PaintComboFieldGdi (HDC hdc, const RECT& rc, HWND ctl)
{
    if (! hdc || rc.right <= rc.left || rc.bottom <= rc.top)
        return;
    FillRect (hdc, &rc, brushElevated ? brushElevated : static_cast<HBRUSH> (GetStockObject (BLACK_BRUSH)));
    const bool focused = ctl && GetFocus () == ctl;
    const std::wstring text = ComboCurrentText (ctl);
    const int saved = SaveDC (hdc);
    if (saved)
    {
        SetBkMode (hdc, TRANSPARENT);
        SetTextColor (hdc, ToColorRef (Pal::TextPrimary));
        HGDIOBJ oldFont = fontUi ? SelectObject (hdc, fontUi) : nullptr;
        RECT tr = rc;
        tr.left += static_cast<int> (std::lround (kComboTextInsetDip * scale));
        tr.right -= static_cast<int> (std::lround (kComboArrowZoneDip * scale));
        if (tr.right < tr.left + 8)
            tr.right = tr.left + 8;
        DrawTextW (hdc, text.c_str (), static_cast<int> (text.size ()), &tr,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (oldFont)
            SelectObject (hdc, oldFont);
        RestoreDC (hdc, saved);
    }
    HBRUSH borderBrush = CreateSolidBrush (ToColorRef (focused ? Pal::Accent : Pal::Border));
    FrameRect (hdc, &rc, borderBrush);
    DeleteObject (borderBrush);
    const int cx = rc.right - static_cast<int> (std::lround (kComboArrowCenterDip * scale));
    const int cy = (rc.top + rc.bottom) / 2;
    const int s = static_cast<int> (std::lround (kComboArrowHalfDip * scale));
    HPEN pen = CreatePen (PS_SOLID, static_cast<int> (std::max (1.f, kComboChevronStrokeDip * scale)),
                          ToColorRef (focused ? Pal::Accent : Pal::TextSecondary));
    HGDIOBJ oldPen = SelectObject (hdc, pen);
    MoveToEx (hdc, cx - s, cy - s / 2, nullptr);
    LineTo (hdc, cx, cy + s);
    LineTo (hdc, cx + s, cy - s / 2);
    SelectObject (hdc, oldPen);
    DeleteObject (pen);
}

bool NativeUi::Impl::OnDrawItem (const DRAWITEMSTRUCT* dis)
{
    if (! dis || ! dis->hwndItem)
        return false;
    if (dis->hwndItem != comboQuality)
        return false;
    HDC hdc = dis->hDC;
    const bool isSelField = dis->itemID == static_cast<UINT> (-1);
    if (isSelField)
    {
        PaintComboField (hdc, dis->rcItem, dis->hwndItem);
        return true;
    }
    const bool selected = (dis->itemState & ODS_SELECTED) != 0;
    std::wstring text;
    wchar_t buf[512] {};
    {
        const int n = static_cast<int> (SendMessageW (dis->hwndItem, CB_GETLBTEXT, dis->itemID,
                                                      reinterpret_cast<LPARAM> (buf)));
        if (n > 0)
            text.assign (buf, static_cast<size_t> (n));
    }
    HBRUSH bg = selected ? brushSel : brushElevated;
    FillRect (hdc, &dis->rcItem, bg);
    if (selected)
    {
        RECT bar = dis->rcItem;
        bar.right = bar.left + static_cast<int> (std::max<long> (2L, std::lround (3.f * scale)));
        HBRUSH accBrush = CreateSolidBrush (RGB (0xE6, 0x3B, 0x2E));
        FillRect (hdc, &bar, accBrush);
        DeleteObject (accBrush);
    }
    SetBkMode (hdc, TRANSPARENT);
    SetTextColor (hdc, selected ? RGB (0xF3, 0xF3, 0xEF) : RGB (0xA4, 0xA4, 0xA0));
    HGDIOBJ oldFont = nullptr;
    if (fontUi)
        oldFont = SelectObject (hdc, fontUi);
    RECT r = dis->rcItem;
    r.left += static_cast<int> (std::lround (kComboTextInsetDip * scale));
    r.right -= static_cast<int> (std::lround (kComboArrowZoneDip * scale));
    if (r.right < r.left + 8)
        r.right = r.left + 8;
    DrawTextW (hdc, text.c_str (), static_cast<int> (text.size ()), &r,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (oldFont)
        SelectObject (hdc, oldFont);
    return true;
}

bool NativeUi::Impl::OnMeasureItem (MEASUREITEMSTRUCT* mis)
{
    if (! mis || (mis->CtlType != ODT_COMBOBOX && mis->CtlType != ODT_LISTBOX))
        return false;
    if (mis->CtlID != kIdQuality)
        return false;
    mis->itemHeight = static_cast<UINT> (std::lround (kComboItemHeightDip * scale));
    return true;
}

void NativeUi::Impl::OnTimer (UINT_PTR id)
{
    if (id == kTimerDrawer)
    {
        const double elapsed = (NowSeconds () - animStartSec) / std::max (0.01, animDurationSec);
        const float k = static_cast<float> (std::max (0.0, std::min (1.0, elapsed)));
        const float inv = 1.f - k;
        const float eased = 1.f - inv * inv * inv;
        drawerAnim = drawerFrom + (drawerTarget - drawerFrom) * eased;
        const bool done = k >= 1.f;
        if (done)
        {
            animating = false;
            drawerAnim = drawerTarget;
            FinishDrawerTimer ();
            UpdateChildren ();
            SyncDropTimer (); // resumes the stripes when a closing drawer uncovers the parse page
            if (pendingLinkFocus && ! settingsOpen)
            {
                pendingLinkFocus = false;
                if (editLink && IsWindowVisible (editLink))
                    FocusEditAt (editLink, rLinkEdit, pendingLinkX, pendingLinkY);
            }
        }
        if (hwnd)
        {
            // Paint the frame right away instead of waiting behind queued messages; this keeps
            // the slide in step with the high-resolution timer and avoids visible stutter.
            UINT flags = RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE;
            if (! done)
                flags |= RDW_NOCHILDREN;
            RedrawWindow (hwnd, nullptr, nullptr, flags);
        }
    }
    else if (id == kTimerProgress)
    {
        if (busy && indeterminate)
        {
            if (hwnd)
            {
                // The indeterminate sweep only moves the fill inside rProgressTrack (RenderStatus);
                // everything else in the window is static, so invalidate just the track's pixel
                // rect instead of the whole window every 33 ms (Issue #24).
                EnsureLayout ();
                RECT rc {};
                if (DipRectToClientPixels (rProgressTrack, rc, 2))
                    InvalidateRect (hwnd, &rc, FALSE);
                else
                    InvalidateRect (hwnd, nullptr, FALSE);
            }
        }
        else if (hwnd)
        {
            KillTimer (hwnd, kTimerProgress);
        }
    }
    else if (id == kTimerDropAnim)
    {
        if (! DropAnimShouldRun ())
        {
            SyncDropTimer (); // page switched / track cleared / drawer covered: stop repainting
            return;
        }
        const double now = NowSeconds ();
        const double dt = lastStripeSec > 0.0 && now >= lastStripeSec ? std::min (0.1, now - lastStripeSec) : 0.016;
        lastStripeSec = now;
        const double speed = dragging ? 72.0 : (hover == WDrop ? 48.0 : 28.0);
        stripePhase = std::fmod (stripePhase + dt * speed, static_cast<double> (kStripePeriodY));
        ++dropAnimTicks; // test observability: phase steps (T10); independent of the paint throttle below
        if (! hwnd)
            return;
        // Phase and tick counter advance on every 16 ms tick (so snapshots and T10 stay exact), but
        // the main window is only invalidated at kStripePaintIntervalSec: each invalidation runs a
        // full Render + synchronous Present on the host's UI thread. When it does repaint, only the
        // drop zone's pixel rect is dirtied (the stripes are the sole thing that changes).
        if (lastStripePaintSec > 0.0 && now - lastStripePaintSec < kStripePaintIntervalSec)
            return;
        lastStripePaintSec = now;
        EnsureLayout ();
        RECT rc {};
        if (DipRectToClientPixels (rDropZone, rc, 2))
            InvalidateRect (hwnd, &rc, FALSE);
        else
            InvalidateRect (hwnd, nullptr, FALSE);
    }
    else if (id == kTimerSync)
    {
        if (parentHwnd && hwnd && IsWindow (parentHwnd))
        {
            RECT rc {};
            GetClientRect (parentHwnd, &rc);
            const int pw = rc.right - rc.left;
            const int ph = rc.bottom - rc.top;
            if (pw > 0 && ph > 0 && (pw != pxW || ph != pxH))
                SetWindowPos (hwnd, nullptr, 0, 0, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (copyBpmUntilSec > 0.0 && NowSeconds () >= copyBpmUntilSec)
        {
            copyBpmUntilSec = 0.0;
            if (hwnd)
                InvalidateRect (hwnd, nullptr, FALSE);
        }
        ApplyProjectStateFromStore (); // compensates any failed/missed kMsgProjectState PostMessageW
    }
}

void NativeUi::Impl::OnPaint ()
{
    PAINTSTRUCT ps {};
    HDC hdc = BeginPaint (hwnd, &ps);
    try
    {
        if (hdc)
        {
            const HRESULT hr = RenderMainFrame ();
            if (FinishMainDraw (hr))
            {
                if (! ready)
                    ready = true;
                if (! readyLogged)
                {
                    readyLogged = true;
                    Log (L"event=native-ready");
                }
                if (! snapshotDone && ! snapshotPath.empty ())
                {
                    snapshotDone = true;
                    WriteSnapshot ();
                }
            }
        }
    }
    catch (...)
    {
        EndPaint (hwnd, &ps);
        throw;
    }
    EndPaint (hwnd, &ps);
}

void NativeUi::Impl::ReleaseMainRenderResources ()
{
    // Cover bitmaps cached for the main target belong to that target's resource domain: always
    // release them together with the target so a rebuilt target never reuses stale resources.
    coverBitmap.Reset ();
    bitmapToken = 0;
    gfx.ReleaseTarget ();
}

HRESULT NativeUi::Impl::RenderMainFrame ()
{
    if (! initialized || ! hwnd)
        return E_NOTIMPL;
    if (! gfx.EnsureHwndTarget (hwnd, static_cast<UINT> (pxW), static_cast<UINT> (pxH), EffDpi ()))
        return E_FAIL;
    ID2D1RenderTarget* rt = gfx.Target ();
    if (! rt)
        return E_POINTER;
    EnsureLayout ();
    rt->BeginDraw ();
    try
    {
        ScopedSolidBrush brushScope (rt, gfx.SolidBrush ());
        Render (rt);
    }
    catch (...)
    {
        (void) rt->EndDraw ();
        ReleaseMainRenderResources ();
        throw;
    }
    return rt->EndDraw ();
}

bool NativeUi::Impl::FinishMainDraw (HRESULT hr)
{
    if (hr == D2DERR_RECREATE_TARGET)
    {
        Log (L"event=render-recover kind=recreate-target");
        ReleaseMainRenderResources ();
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
        return false;
    }
    if (FAILED (hr))
    {
        wchar_t msg[128] {};
        std::swprintf (msg, 128, L"event=render-failed hr=0x%08X action=release-target",
                       static_cast<unsigned> (hr));
        Log (msg);
        ReleaseMainRenderResources ();
        ++drawFailStreak;
        // Retry a few times immediately, then wait for normal user/state invalidation instead of
        // spinning a tight WM_PAINT loop if the failure persists.
        if (hwnd && drawFailStreak <= 3)
            InvalidateRect (hwnd, nullptr, FALSE);
        return false;
    }
    drawFailStreak = 0;
    return true;
}

LRESULT NativeUi::Impl::SampleMainCoverPixelsForTest (int profile)
{
    if (! Runtime::TestMode () || ! initialized || ! hwnd)
        return 0;
    if (! gfx.EnsureHwndTarget (hwnd, static_cast<UINT> (pxW), static_cast<UINT> (pxH), EffDpi ()))
        return 0;
    ID2D1RenderTarget* rt = gfx.Target ();
    if (! rt)
        return 0;
    EnsureLayout ();
    if (rCover.right - rCover.left < 8.f || rCover.bottom - rCover.top < 8.f)
    {
        Log (L"event=main-cover-pixels ok=0 reason=layout");
        return 0;
    }
    rt->BeginDraw ();
    try
    {
        ScopedSolidBrush brushScope (rt, gfx.SolidBrush ());
        Render (rt); // renders on the main window render target (rt == gfx.Target())
    }
    catch (...)
    {
        (void) rt->EndDraw ();
        ReleaseMainRenderResources ();
        throw;
    }
    // GDI interop GetDC is valid inside BeginDraw/EndDraw and copies current target pixels.
    Com<ID2D1GdiInteropRenderTarget> gi;
    const HRESULT qiHr = rt->QueryInterface (__uuidof (ID2D1GdiInteropRenderTarget), reinterpret_cast<void**> (gi.Put ()));
    HRESULT giHr = E_FAIL;
    HDC dc = nullptr;
    COLORREF samples[6] {};
    int bgPix = 0;
    int scanCount = 0;
    const D2D1_SIZE_U pxSize = rt->GetPixelSize ();
    const float pxPerDipX = (W > 0.f) ? static_cast<float> (pxSize.width) / W : 1.f;
    const float pxPerDipY = (H > 0.f) ? static_cast<float> (pxSize.height) / H : pxPerDipX;
    if (SUCCEEDED (qiHr) && gi && SUCCEEDED (gi->GetDC (D2D1_DC_INITIALIZE_MODE_COPY, &dc)) && dc)
    {
        giHr = S_OK;
        const float wideU[6] = {0.04f, 0.12f, 0.50f, 0.88f, 0.96f, 0.90f};
        const float wideV[6] = {0.30f, 0.30f, 0.30f, 0.30f, 0.30f, 0.85f};
        const float tallU[6] = {0.88f, 0.88f, 0.88f, 0.88f, 0.88f, 0.88f};
        const float tallV[6] = {0.04f, 0.12f, 0.50f, 0.88f, 0.92f, 0.96f};
        const float* us = (profile == 1) ? tallU : wideU;
        const float* vs = (profile == 1) ? tallV : wideV;
        for (int i = 0; i < 6; ++i)
        {
            const float dipX = rCover.left + (rCover.right - rCover.left) * us[i];
            const float dipY = rCover.top + (rCover.bottom - rCover.top) * vs[i];
            samples[i] = GetPixel (dc, static_cast<int> (std::lround (dipX * pxPerDipX)),
                                   static_cast<int> (std::lround (dipY * pxPerDipY)));
        }
        for (int row = 0; row < 5; ++row)
        {
            const float v = 0.08f + row * 0.10f;
            for (int col = 0; col < 12; ++col)
            {
                const float u = 0.06f + col * 0.08f;
                const float dipX = rCover.left + (rCover.right - rCover.left) * u;
                const float dipY = rCover.top + (rCover.bottom - rCover.top) * v;
                const COLORREF c = GetPixel (dc, static_cast<int> (std::lround (dipX * pxPerDipX)),
                                             static_cast<int> (std::lround (dipY * pxPerDipY)));
                ++scanCount;
                if (c == RGB (0x09, 0x09, 0x0A))
                    ++bgPix;
            }
        }
        gi->ReleaseDC (nullptr);
    }
    const HRESULT endHr = rt->EndDraw ();
    const bool drawOk = FinishMainDraw (endHr);
    const bool ok = giHr == S_OK && drawOk;
    auto hexStr = [] (unsigned v, int digits) {
        wchar_t b[16];
        std::swprintf (b, 16, digits == 6 ? L"%06X" : L"%08X", v);
        return std::wstring (b);
    };
    std::wstring line = std::wstring (L"event=main-cover-pixels ok=") + (ok ? L"1" : L"0") +
                        L" profile=" + std::to_wstring (profile) +
                        L" giHr=0x" + hexStr (static_cast<unsigned> (giHr), 8) +
                        L" bgPix=" + std::to_wstring (bgPix) + L" scan=" + std::to_wstring (scanCount);
    for (int i = 0; i < 6; ++i)
        line += L" s" + std::to_wstring (i) + L"=" + hexStr (static_cast<unsigned> (
            (GetRValue (samples[i]) << 16) | (GetGValue (samples[i]) << 8) | GetBValue (samples[i])), 6);
    Log (line);
    return ok ? 1 : 0;
}

void NativeUi::Impl::OnSize (int w, int h)
{
    if (w <= 0 || h <= 0)
        return;
    pxW = w;
    pxH = h;
    if (! initialized)
        return;
    layoutDirty = true;
    EnsureLayout ();
    Log (L"event=layout width=" + std::to_wstring (static_cast<int> (std::lround (W))) + L" height=" +
         std::to_wstring (static_cast<int> (std::lround (H))) + L" px=" + std::to_wstring (w) + L"x" +
         std::to_wstring (h) + L" dpi=" + std::to_wstring (dpi));
    UpdateChildren ();
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::OnDpiChanged (UINT newDpi)
{
    if (newDpi < 48)
        return;
    dpi = newDpi;
    SyncScale ();
    ApplyControlMetrics ();
    ApplyFonts ();
    layoutDirty = true;
    EnsureLayout ();
    UpdateChildren ();
    if (hwnd)
        InvalidateRect (hwnd, nullptr, FALSE);
}

LRESULT CALLBACK NativeUi::Impl::SubclassProc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Impl* self = reinterpret_cast<Impl*> (GetPropW (hwnd, kPropName));
    if (! self)
        return DefWindowProcW (hwnd, msg, wp, lp);
    const bool isLink = hwnd == self->editLink;
    const bool isCookie = hwnd == self->editCookie;
    const bool isComboQ = hwnd == self->comboQuality;
    WNDPROC old = nullptr;
    if (isLink)
        old = self->editLinkProc;
    else if (isCookie)
        old = self->editCookieProc;
    else if (isComboQ)
        old = self->comboQualityProc;

    if (isComboQ && msg == WM_ERASEBKGND)
        return 1;
    if (isComboQ && (msg == WM_PAINT || msg == WM_PRINTCLIENT))
    {
        // The default ComboBox paint draws the themed (light) drop-down arrow button inside the
        // client area on the right and leaves the owner-draw chevron next to it as a second arrow.
        // Paint the whole closed field ourselves so the combo matches the drawer's dark #18181B
        // field and the D2D preview that stands in for it while the native control is hidden.
        RECT rc {};
        GetClientRect (hwnd, &rc);
        const bool expanded = self->comboExpandedQuality;
        if (expanded)
        {
            COMBOBOXINFO info {};
            info.cbSize = sizeof (info);
            if (SendMessageW (hwnd, CB_GETCOMBOBOXINFO, 0, reinterpret_cast<LPARAM> (&info)) && info.hwndList)
            {
                RECT lr {};
                if (GetWindowRect (info.hwndList, &lr))
                {
                    POINT pts[2] {POINT {lr.left, lr.top}, POINT {lr.right, lr.bottom}};
                    MapWindowPoints (nullptr, hwnd, pts, 2);
                    if (pts[0].y > rc.top && pts[0].y < rc.bottom)
                        rc.bottom = pts[0].y; // the open drop-down list area stays untouched
                }
            }
        }
        if (msg == WM_PAINT)
        {
            PAINTSTRUCT ps {};
            HDC dc = BeginPaint (hwnd, &ps);
            if (dc)
                self->PaintComboField (dc, rc, hwnd);
            EndPaint (hwnd, &ps);
            return 0;
        }
        self->PaintComboField (reinterpret_cast<HDC> (wp), rc, hwnd);
        return 0;
    }
    if ((isLink || isCookie || isComboQ) && msg == WM_MOUSEWHEEL)
    {
        const bool expanded = isComboQ ? self->comboExpandedQuality : false;
        if (expanded)
        {
            self->ScrollComboList (hwnd, static_cast<short> (HIWORD (wp)));
            return 0;
        }
        // The wheel goes to the focused/hovered native control, not to the parent: forward it so
        // the open settings drawer still scrolls while the Cookie EDIT or a closed ComboBox has focus.
        if (self->settingsOpen && self->drawerAnim > 0.5f)
        {
            self->OnMouseWheel (static_cast<short> (HIWORD (wp)));
            return 0;
        }
    }
    if (isLink && (msg == WM_MOUSEMOVE || msg == WM_MOUSELEAVE))
    {
        // The native EDIT covers most of the clickable URL box, so the parent only sees its own
        // mouse moves around the prefix/padding. Forward the edit's hover to the parent hit test so
        // the whole box gets the same hover state (and glow) while the pointer is over the EDIT.
        if (msg == WM_MOUSEMOVE)
        {
            TRACKMOUSEEVENT tme {};
            tme.cbSize = sizeof (tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent (&tme);
        }
        if (self->hwnd)
        {
            POINT pt {};
            if (GetCursorPos (&pt))
            {
                ScreenToClient (self->hwnd, &pt);
                const float s = self->scale > 0.f ? self->scale : 1.f;
                self->UpdateHover (pt.x / s, pt.y / s);
            }
        }
        return old ? CallWindowProcW (old, hwnd, msg, wp, lp) : DefWindowProcW (hwnd, msg, wp, lp);
    }

    if ((isLink || isCookie) && msg == WM_KEYDOWN)
    {
        if (self->imePassThroughHwnd == hwnd && self->imePassThroughVk == wp)
        {
            self->ClearImePassThrough ();
            return 0; // IME already consumed this key before TranslateMessage; never replay it.
        }
        if (self->imePassThroughHwnd)
            self->ClearImePassThrough (); // never carry an unmatched token across another key
        if (wp == VK_ESCAPE)
        {
            self->HandleEscape ();
            return 0;
        }
        if (self->HandleEditShortcutForFocus (hwnd, wp, lp, false))
            return 0;
    }
    if ((isLink || isCookie) && msg == WM_CHAR)
    {
        if (wp == 0x01) // Ctrl+A: also honour the translated WM_CHAR when the host swallows WM_KEYDOWN
        {
            self->ExecuteEditShortcut (hwnd, EditShortcut::SelectAll, static_cast<WPARAM> ('A'), lp, false);
            return 0;
        }
        if (wp == 0x03 || wp == 0x16 || wp == 0x18 || wp == 0x1A)
            return 0;
    }
    if (isLink && msg == WM_LBUTTONDBLCLK)
    {
        SendMessageW (hwnd, EM_SETSEL, 0, -1);
        return 0;
    }
    if (isLink && msg == WM_PAINT)
    {
        // Draw native client content and placeholder in one BeginPaint/EndPaint pass so the
        // placeholder shares the update clip region and never relies on a post-paint GetDC.
        PAINTSTRUCT ps {};
        HDC dc = BeginPaint (hwnd, &ps);
        if (dc)
        {
            if (old)
                CallWindowProcW (old, hwnd, WM_PRINTCLIENT, reinterpret_cast<WPARAM> (dc),
                                 PRF_CLIENT | PRF_ERASEBKGND);
            self->PaintLinkPlaceholder (dc);
        }
        EndPaint (hwnd, &ps);
        return 0;
    }
    if (isLink && msg == WM_PASTE)
    {
        const std::wstring clean = SanitizeSingleLine (ReadClipboardText (hwnd));
        if (! clean.empty ())
        {
            SendMessageW (hwnd, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM> (clean.c_str ()));
            return 0;
        }
    }
    if (isLink && msg == WM_CHAR && (wp == L'\r' || wp == L'\n' || wp == L'\t'))
        return 0;
    if (isComboQ && msg == WM_KEYDOWN && wp == VK_ESCAPE)
    {
        const bool expanded = self->comboExpandedQuality;
        if (expanded)
            self->CollapseCombo (hwnd);
        else
            self->HandleEscape ();
        return 0;
    }
    if (isComboQ &&
        (msg == WM_LBUTTONDOWN ||
         (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_SPACE || wp == VK_F4 || wp == VK_DOWN || wp == VK_UP))))
    {
        self->ExpandCombo (hwnd);
    }
    if ((isLink || isCookie) && msg == WM_IME_NOTIFY)
    {
        if (wp == IMN_CHANGECANDIDATE)
        {
            if (isLink) { self->imeCandOpenLink = true; } else { self->imeCandOpenCookie = true; }
        }
        else if (wp == IMN_CLOSECANDIDATE)
        {
            if (isLink) { self->imeCandOpenLink = false; } else { self->imeCandOpenCookie = false; }
        }
    }
    if ((isLink || isCookie) && msg == WM_IME_ENDCOMPOSITION)
    {
        if (isLink) { self->imeCandOpenLink = false; } else { self->imeCandOpenCookie = false; }
    }
    if ((isLink || isCookie || isComboQ) && (msg == WM_SETFOCUS || msg == WM_KILLFOCUS))
    {
        if (msg == WM_KILLFOCUS)
        {
            self->ClearImePassThrough ();
            if (isLink) { self->imeCandOpenLink = false; }
            if (isCookie) { self->imeCandOpenCookie = false; }
        }
        const LRESULT r = old ? CallWindowProcW (old, hwnd, msg, wp, lp) : DefWindowProcW (hwnd, msg, wp, lp);
        if (self->hwnd)
            InvalidateRect (self->hwnd, nullptr, FALSE);
        if (isLink)
            InvalidateRect (hwnd, nullptr, TRUE); // toggles the custom placeholder on focus change
        return r;
    }
    return old ? CallWindowProcW (old, hwnd, msg, wp, lp) : DefWindowProcW (hwnd, msg, wp, lp);
}

LRESULT CALLBACK NativeUi::Impl::ComboListProc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Impl* self = reinterpret_cast<Impl*> (GetPropW (hwnd, kPropName));
    HWND combo = reinterpret_cast<HWND> (GetPropW (hwnd, kPropComboCtl));
    if (! self || ! combo)
        return DefWindowProcW (hwnd, msg, wp, lp);
    if (msg == WM_MOUSEWHEEL)
    {
        self->ScrollComboList (combo, static_cast<short> (HIWORD (wp)));
        return 0;
    }
    WNDPROC old = nullptr;
    if (combo == self->comboQuality)
        old = self->comboQualityListProc;
    return old ? CallWindowProcW (old, hwnd, msg, wp, lp) : DefWindowProcW (hwnd, msg, wp, lp);
}

LRESULT CALLBACK NativeUi::Impl::WndProc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CREATE)
    {
        auto* cs = reinterpret_cast<CREATESTRUCTW*> (lp);
        Impl* self = static_cast<Impl*> (cs ? cs->lpCreateParams : nullptr);
        SetWindowLongPtrW (hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR> (self));
        if (self)
            self->hwnd = hwnd;
        return 0;
    }
    Impl* self = reinterpret_cast<Impl*> (GetWindowLongPtrW (hwnd, GWLP_USERDATA));
    if (! self)
        return DefWindowProcW (hwnd, msg, wp, lp);
    if (msg == WM_NCDESTROY)
    {
        // Cascade destruction (DestroyWindow on the host parent) lands here without Destroy().
        // Run the unified teardown once and drop the back-pointer before DefWindowProcW.
        SetWindowLongPtrW (hwnd, GWLP_USERDATA, 0);
        try
        {
            self->OnWindowDestroyed (hwnd);
        }
        catch (...)
        {
            self->hwnd = nullptr;
        }
        return DefWindowProcW (hwnd, msg, wp, lp);
    }
    try
    {
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        self->OnPaint ();
        return 0;
    case WM_SIZE:
        self->OnSize (LOWORD (lp), HIWORD (lp));
        return 0;
    case WM_DPICHANGED:
        self->OnDpiChanged (HIWORD (wp));
        return 0;
    case WM_MOUSEMOVE:
        self->OnMouseMove (MouseX (lp) / self->scale, MouseY (lp) / self->scale);
        return 0;
    case WM_MOUSELEAVE:
        self->OnMouseLeave ();
        return 0;
    case WM_LBUTTONDOWN:
        self->OnLButtonDown (MouseX (lp) / self->scale, MouseY (lp) / self->scale);
        return 0;
    case WM_LBUTTONUP:
        self->OnLButtonUp (MouseX (lp) / self->scale, MouseY (lp) / self->scale);
        return 0;
    case WM_CAPTURECHANGED:
        if (self->active != WNone || self->dragPending)
        {
            self->active = WNone;
            self->dragPending = false;
            InvalidateRect (hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL:
        self->OnMouseWheel (static_cast<short> (HIWORD (wp)));
        return 0;
    case WM_SETCURSOR:
        if (LOWORD (lp) == HTCLIENT)
        {
            POINT pt {};
            GetCursorPos (&pt);
            ScreenToClient (hwnd, &pt);
            const int c = self->CursorFor (pt.x / self->scale, pt.y / self->scale);
            const wchar_t* curId = c == 2 ? IDC_IBEAM : (c == 1 ? IDC_HAND : IDC_ARROW);
            SetCursor (LoadCursorW (nullptr, curId));
            return TRUE;
        }
        break;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE)
        {
            self->HandleEscape ();
            return 0;
        }
        break;
    case WM_COMMAND:
        self->OnCommand (LOWORD (wp), HIWORD (wp), reinterpret_cast<HWND> (lp));
        return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        return self->OnCtlColor (reinterpret_cast<HDC> (wp), reinterpret_cast<HWND> (lp), false);
    case WM_CTLCOLORLISTBOX:
        return self->OnCtlColor (reinterpret_cast<HDC> (wp), reinterpret_cast<HWND> (lp), true);
    case WM_DRAWITEM:
        if (self->OnDrawItem (reinterpret_cast<DRAWITEMSTRUCT*> (lp)))
            return TRUE;
        break;
    case WM_MEASUREITEM:
        if (self->OnMeasureItem (reinterpret_cast<MEASUREITEMSTRUCT*> (lp)))
            return TRUE;
        break;
    case WM_TIMER:
        self->OnTimer (static_cast<UINT_PTR> (wp));
        return 0;
    case kMsgWorker:
    {
        if (! lp || ! self->TakeLiveMsg (self->liveWorkerMsgs, reinterpret_cast<const void*> (lp)))
            return 0;
        WorkerMsgOwner owner (reinterpret_cast<WorkerMsg*> (lp));
        self->OnWorker (owner.get ());
        return 0;
    }
    case kMsgQr:
    {
        if (! lp)
        {
            self->DrainQrPending (); // wake-up from the QR worker's shared context
            return 0;
        }
        // Legacy/test payload path: only pointers registered by PostQrMsg are accepted.
        if (! self->TakeLiveMsg (self->liveQrMsgs, reinterpret_cast<const void*> (lp)))
            return 0;
        QrMsgOwner owner (reinterpret_cast<QrMsg*> (lp));
        self->OnQrMessage (owner.get ());
        return 0;
    }
    case kMsgUpdate:
        if (! self->coreShutdownDone_)
            self->DrainUpdatePending ();
        return 0;
    case kMsgLinkEnter:
        self->StartResolve ();
        return 0;
    case kMsgOpenSettings:
        if (! Runtime::TestMode ())
            return 0;
        if (wp)
            self->OpenSettings ();
        else
            self->CloseSettings ();
        return 0;
    case kMsgSnapshot:
        if (Runtime::TestMode ())
            self->WriteSnapshot ();
        return 0;
    case kMsgZoom: // test hook: delta zoom steps without persisting to config.json
        if (Runtime::TestMode ())
            self->ApplyZoom (static_cast<int> (wp) * kZoomStep, false);
        return 0;
    case kMsgPage: // test hook: switch page without a click
        if (Runtime::TestMode ())
            self->SwitchPage (static_cast<int> (wp));
        return 0;
    case kMsgFaultTest: // test hook: wp = site*10 + kind (1 std, 2 unknown); site 5 throws here
        if (! Runtime::TestMode ())
            return 0;
        if (static_cast<int> (wp) / 10 == 5)
        {
            if (static_cast<int> (wp) % 10 == 1)
                throw std::runtime_error ("editortest: injected UI dispatch failure");
            throw 90210;
        }
        self->testFault_.store (static_cast<int> (wp));
        return 0;
    case kMsgMsgStats: // test hook: count of live posted-message payloads
        if (Runtime::TestMode ())
            return static_cast<LRESULT> (gLiveWorkerPayloads.load (std::memory_order_relaxed) +
                                         gLiveQrPayloads.load (std::memory_order_relaxed));
        return 0;
    case kMsgDragDeferBegin: // test hook: pretend StartDrag's OLE modal loop is on the stack
        if (! Runtime::TestMode ())
            return 0;
        self->oleDragActive_ = true;
        self->dragging = true;
        Impl::testDragOwner = self;
        return 0;
    case kMsgDragDeferFinish: // test hook: finish the simulated drag and run deferred teardown
    {
        if (! Runtime::TestMode ())
            return 0;
        Impl* owner = Impl::testDragOwner;
        Impl::testDragOwner = nullptr;
        if (owner && owner->oleDragActive_)
            owner->CompleteDrag (E_FAIL, 0);
        return 0;
    }
    case kMsgPostFailTest: // test hook: force a post failure (lp = target HWND, 0 = null target)
        if (! Runtime::TestMode ())
            return 0;
        self->PostWorkerMsg (reinterpret_cast<HWND> (lp), NewWorkerMsg ());
        self->PostQrMsg (reinterpret_cast<HWND> (lp), NewQrMsg ());
        return 0;
    case kMsgCoverTest: // test hook: start the cover worker (lp = optional URL; fault injection can throw first)
        if (! Runtime::TestMode ())
            return 0;
        self->trCoverUrl = lp ? reinterpret_cast<const wchar_t*> (lp)
                              : L"http://127.0.0.1:9/editortest-cover.png";
        self->StartCover ();
        return 0;
    case kMsgCancelTest: // test hook: trigger the same cancel action as the cancel button
        if (Runtime::TestMode ())
            self->CancelResolve ();
        return 0;
    case kMsgZoomPersist: // test hook: delta zoom steps through the real persisted UI path (T04)
        if (Runtime::TestMode ())
            self->ApplyZoom (static_cast<int> (wp) * kZoomStep, true);
        return 0;
    case kMsgLayoutMetrics: // test hook: log measured layout metrics (T05)
        if (Runtime::TestMode ())
            self->LogLayoutMetrics ();
        return 0;
    case kMsgFontTest: // test hook: switch the UI font family through ApplyFonts (T05)
        if (Runtime::TestMode ())
            self->ApplyFontTest (lp ? reinterpret_cast<const wchar_t*> (lp) : L"");
        return 0;
    case kMsgLayoutRects: // test hook: log layout rectangles + beat hint text (T10)
        if (Runtime::TestMode ())
            self->LogLayoutRects ();
        return 0;
    case kMsgDropAnimStats: // test hook: drop-stripe timer invalidating-frame counter (T10)
        if (Runtime::TestMode ())
            return static_cast<LRESULT> (self->dropAnimTicks);
        return 0;
    case kMsgHookKeyTest: // test hook: invoke thread WH_KEYBOARD decision on UI thread (T11)
        if (! Runtime::TestMode ())
            return 0;
        return static_cast<LRESULT> (Impl::KeyboardHookProc (HC_ACTION, wp, lp));
    case kMsgLinkPlaceholderTest: // test hook: draw placeholder into memory DC and count ink pixels (T11)
    {
        if (! Runtime::TestMode () || ! self->editLink || ! self->hwnd)
            return 0;
        self->EnsureLayout ();
        self->ApplyLinkEditFormatting ();
        RECT crc {};
        GetClientRect (self->editLink, &crc);
        const int w = std::max (64, static_cast<int> (crc.right - crc.left));
        const int h = std::max (32, static_cast<int> (crc.bottom - crc.top));
        HDC screenDc = GetDC (self->hwnd);
        if (! screenDc)
            return 0;
        HDC memDc = CreateCompatibleDC (screenDc);
        HBITMAP bmp = CreateCompatibleBitmap (screenDc, w, h);
        ReleaseDC (self->hwnd, screenDc);
        if (! memDc || ! bmp)
        {
            if (bmp)
                DeleteObject (bmp);
            if (memDc)
                DeleteDC (memDc);
            return 0;
        }
        HGDIOBJ oldBmp = SelectObject (memDc, bmp);
        HBRUSH bgBrush = CreateSolidBrush (RGB (0x09, 0x09, 0x0A));
        RECT full {0, 0, w, h};
        FillRect (memDc, &full, bgBrush);
        DeleteObject (bgBrush);
        self->PaintLinkPlaceholder (memDc);
        int pixels = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (GetPixel (memDc, x, y) != RGB (0x09, 0x09, 0x0A))
                    ++pixels;
        SelectObject (memDc, oldBmp);
        DeleteObject (bmp);
        DeleteDC (memDc);
        self->Log (L"event=link-placeholder pixels=" + std::to_wstring (pixels) + L" color=" +
                   std::to_wstring (ToColorRef (Pal::TextTertiary)));
        return static_cast<LRESULT> (pixels);
    }
    case kMsgMainFrameTest: // test hook: render one main-window render-target frame (T12)
    {
        if (! Runtime::TestMode ())
            return 0;
        const HRESULT hr = self->RenderMainFrame ();
        const bool ok = self->FinishMainDraw (hr);
        self->Log (std::wstring (L"event=main-frame ok=") + (ok ? L"1" : L"0"));
        return ok ? 1 : 0;
    }
    case kMsgMainCoverSampleTest: // test hook: main-target cover pixels (wp=0 wide, wp=1 tall profile; T12)
        if (! Runtime::TestMode ())
            return 0;
        return self->SampleMainCoverPixelsForTest (static_cast<int> (wp));
    case kMsgRenderFailTest: // test hook: run EndDraw failure recovery path (wp=1 recreate, other non-recreate, T12)
    {
        if (! Runtime::TestMode ())
            return 0;
        const HRESULT hr = (wp == 1) ? static_cast<HRESULT> (D2DERR_RECREATE_TARGET) : static_cast<HRESULT> (E_FAIL);
        self->FinishMainDraw (hr);
        const bool targetReleased = self->gfx.Target () == nullptr;
        const bool cacheReleased = ! self->coverBitmap;
        self->Log (std::wstring (L"event=render-fail-test kind=") + std::to_wstring (wp) +
                   L" targetReleased=" + (targetReleased ? L"1" : L"0") +
                   L" cacheReleased=" + (cacheReleased ? L"1" : L"0"));
        return (targetReleased && cacheReleased) ? 1 : 0;
    }
    case kMsgProjectState: // production internal: shared project state replaced via setState
        if (self->projectStore && ! self->coreShutdownDone_ && ! self->destroyed_)
            self->ApplyProjectStateFromStore ();
        return 0;
    case kMsgProjectStateInfo: // test hook: log restored/current track, beat and drop-gate state (T13)
        if (Runtime::TestMode ())
            self->LogProjectStateInfo ();
        return 0;
    case kMsgQueueBeatResultTest: // test hook: queue a valid-token Analysis worker msg before setState (P1 race)
        if (! Runtime::TestMode () || ! self->hwnd)
            return 0;
        try
        {
            WorkerMsgOwner m (NewWorkerMsg ());
            m->kind = WKind::Analysis;
            m->token = self->beatToken;
            m->analysisOk = true;
            m->bpm = 97.5;
            m->bpmInt = 98;
            m->tonic = 4;
            m->minor = true;
            m->keyName = Analysis::KeyName (4, true);
            self->PostWorkerMsg (self->hwnd, m.release ());
            self->Log (L"event=queue-beat-test posted=1");
            return 1;
        }
        catch (...)
        {
            return 0;
        }
    default:
        break;
    }
    return DefWindowProcW (hwnd, msg, wp, lp);
    }
    catch (const std::exception&)
    {
        try
        {
            self->Log (L"event=ui-exception kind=std");
        }
        catch (...)
        {
        }
        return 0;
    }
    catch (...)
    {
        try
        {
            self->Log (L"event=ui-exception kind=unknown");
        }
        catch (...)
        {
        }
        return 0;
    }
}

void NativeUi::Impl::RenderTopbar (ID2D1RenderTarget* rt)
{
    FillRect (rt, D2D1_RECT_F {0.f, 0.f, W, 48.f}, Hex (0x101012));
    FillRect (rt, D2D1_RECT_F {0.f, 0.f, 64.f, 2.f}, Pal::Accent);
    FillRect (rt, D2D1_RECT_F {0.f, 47.f, W, 48.f}, Pal::Border);

    if (topbarShowBrand)
    {
        const float brandX = 16.f;
        IDWriteTextFormat* fBrand = gfx.Format (14.5f, 800, 8);
        const std::wstring brandText = L"NETMUSIC";
        const float brandW = gfx.Measure (brandText, fBrand, 200.f).width;
        DrawUiText (gfx, rt, brandText, D2D1_RECT_F {brandX, 0.f, brandX + brandW + 6.f, 48.f}, fBrand,
                    Pal::TextPrimary);
        const float divX = brandX + brandW + 12.f;
        FillRect (rt, D2D1_RECT_F {divX, 18.f, divX + 1.f, 30.f}, Pal::BorderStrong);
    }

    auto drawTab = [&] (const D2D1_RECT_F& rect, const wchar_t* label, int widget, bool activeTab) {
        const bool hov = hover == widget;
        if (activeTab)
        {
            FillRound (rt, rect, 2.f, Pal::Surface);
            StrokeRound (rt, rect, 2.f, Pal::BorderStrong, 1.f);
            FillRect (rt, D2D1_RECT_F {rect.left + 6.f, rect.bottom - 2.f, rect.right - 6.f, rect.bottom},
                      Pal::Accent);
        }
        else if (hov)
        {
            FillRound (rt, rect, 2.f, Pal::Elevated);
        }
        const D2D1_COLOR_F fg = activeTab ? Pal::TextPrimary : (hov ? Pal::TextPrimary : Pal::TextSecondary);
        DrawUiText (gfx, rt, label, rect, gfx.Format (11.5f, 600, 4 | 8), fg);
    };
    drawTab (rTabParse, L"解析", WTabParse, page == 0);
    drawTab (rTabBeat, L"节拍", WTabBeat, page == 1);

    if (topbarVersionMode > 0 && ! topbarVersionText.empty ())
        DrawUiText (gfx, rt, topbarVersionText, rTopVersion, gfx.Format (10.f, 400, 8 | 32), Pal::TextTertiary);

    const bool authed = ! config.cookie.empty ();
    if (topbarAuth != TopbarAuthMode::Hidden)
    {
        FillRect (rt, rAuthPill, Pal::Surface);
        StrokeRect (rt, rAuthPill, Pal::Border, 1.f);
        const float midY = (rAuthPill.top + rAuthPill.bottom) * 0.5f;
        if (topbarAuth == TopbarAuthMode::Dot)
        {
            const float midX = (rAuthPill.left + rAuthPill.right) * 0.5f;
            FillRect (rt, D2D1_RECT_F {midX - 2.5f, midY - 2.5f, midX + 2.5f, midY + 2.5f},
                      authed ? Pal::Success : Pal::TextTertiary);
        }
        else
        {
            FillRect (rt, D2D1_RECT_F {rAuthPill.left + 9.f, midY - 2.5f, rAuthPill.left + 14.f, midY + 2.5f},
                      authed ? Pal::Success : Pal::TextTertiary);
            IDWriteTextFormat* fAuth = gfx.Format (11.f, 400, 8);
            DrawUiText (gfx, rt, topbarAuthText,
                        D2D1_RECT_F {rAuthPill.left + 21.f, rAuthPill.top, rAuthPill.right - 8.f, rAuthPill.bottom},
                        fAuth, authed ? Pal::TextPrimary : Pal::TextTertiary);
        }
    }

    // Zoom stepper: [−] [100%] [+]
    const bool zoomOutEnabled = config.zoom > kZoomMin;
    const bool zoomInEnabled = config.zoom < kZoomMax;
    auto drawZoomBtn = [&] (const D2D1_RECT_F& rect, const wchar_t* glyph, int widget, bool enabled) {
        const bool hov = enabled && hover == widget;
        const bool pressedZoom = enabled && active == widget;
        D2D1_RECT_F br = rect;
        if (pressedZoom)
        {
            br.top += 1.f;
            br.bottom += 1.f;
        }
        FillRound (rt, br, 2.f, hov ? Pal::Elevated : Pal::Surface);
        StrokeRound (rt, br, 2.f, hov ? Pal::TextPrimary : Pal::BorderStrong, 1.f);
        const D2D1_COLOR_F fg = ! enabled ? Pal::TextTertiary : (hov ? Pal::TextPrimary : Pal::TextSecondary);
        DrawUiText (gfx, rt, glyph, br, gfx.Format (13.f, 600, 4 | 8), fg);
    };
    drawZoomBtn (rZoomOut, L"−", WZoomOut, zoomOutEnabled);
    drawZoomBtn (rZoomIn, L"+", WZoomIn, zoomInEnabled);
    FillRound (rt, rZoomValue, 2.f, Pal::InputWell);
    StrokeRound (rt, rZoomValue, 2.f, Pal::Border, 1.f);
    DrawUiText (gfx, rt, std::to_wstring (config.zoom) + L"%", rZoomValue, gfx.Format (10.5f, 600, 4 | 8 | 32),
                Pal::TextPrimary);

    const bool hovered = hover == WSettings;
    const bool pressed = active == WSettings;
    D2D1_RECT_F r = rSettingsBtn;
    if (pressed)
    {
        r.top += 1.f;
        r.bottom += 1.f;
    }
    FillRound (rt, r, 2.f, hovered ? Pal::Elevated : Pal::Surface);
    StrokeRound (rt, r, 2.f, hovered ? Pal::TextPrimary : Pal::BorderStrong, 1.f);
    DrawUiText (gfx, rt, L"设置", r, gfx.Format (11.5f, 600, 4 | 8), hovered ? Pal::TextPrimary : Pal::TextSecondary);
}

void NativeUi::Impl::RenderSearch (ID2D1RenderTarget* rt)
{
    const bool linkFocused = editLink && GetFocus () == editLink;
    const bool linkHovered = hover == WLinkBox;
    if (linkHovered)
    {
        // Hover glow: layered accent strokes radiating outside the box frame (D2D has no blur filter
        // here, so three 1px rings at 1/2/3px offsets approximate a soft orange halo).
        const float offsets[3] = {1.f, 2.f, 3.f};
        const float alphas[3] = {0.34f, 0.17f, 0.07f};
        for (int i = 0; i < 3; ++i)
        {
            const float e = offsets[i];
            const D2D1_RECT_F glow {rLinkBox.left - e, rLinkBox.top - e, rLinkBox.right + e,
                                    rLinkBox.bottom + e};
            StrokeRound (rt, glow, 2.f + e, WithAlpha (Pal::Accent, alphas[i]), 1.f);
        }
    }
    FillRound (rt, rLinkBox, 2.f, Pal::InputWell);
    const float prefixW = 40.f;
    const D2D1_RECT_F prefixRect {rLinkBox.left + 1.f, rLinkBox.top + 1.f, rLinkBox.left + prefixW, rLinkBox.bottom - 1.f};
    FillRect (rt, prefixRect, Hex (0x121215));
    FillRect (rt, D2D1_RECT_F {rLinkBox.left + prefixW, rLinkBox.top + 1.f, rLinkBox.left + prefixW + 1.f, rLinkBox.bottom - 1.f},
              linkFocused || linkHovered ? WithAlpha (Pal::Accent, 0.55f) : Pal::Border);
    DrawUiText (gfx, rt, L"URL", prefixRect, gfx.Format (9.5f, 700, 4 | 8 | 32),
                linkFocused ? Pal::Accent : (linkHovered ? Pal::TextSecondary : Pal::TextTertiary));
    const D2D1_COLOR_F boxBorder = (linkFocused || linkHovered) ? Pal::Accent : Pal::Border;
    StrokeRound (rt, rLinkBox, 2.f, boxBorder, (linkFocused || linkHovered) ? 1.5f : 1.f);
    if (DrawerHidesLinkEdit ())
    {
        // The native EDIT is hidden while the drawer is up: paint its content here instead, in the
        // same inset the EDIT formats its text into. The drawer renders later in this frame, so it
        // still covers whatever part of the box it overlaps.
        const std::wstring linkText = GetControlText (editLink);
        const D2D1_RECT_F tr {rLinkEdit.left + 8.f, rLinkEdit.top, rLinkEdit.right, rLinkEdit.bottom};
        IDWriteTextFormat* fLink = gfx.Format (kNativeStandInTextDip, 400, 2 | 8);
        if (! linkText.empty ())
            DrawUiText (gfx, rt, linkText, tr, fLink, Pal::TextPrimary);
        else if (! linkFocused)
            DrawUiText (gfx, rt, kLinkPlaceholder, tr, fLink, Pal::TextTertiary);
    }
    if (LinkHasText ())
    {
        const bool hovered = hover == WClear;
        if (hovered)
            FillRound (rt, rClearBtn, 2.f, Pal::Elevated);
        DrawUiText (gfx, rt, L"×", rClearBtn, gfx.Format (15.f, 400, 4 | 8),
                    hovered ? Pal::TextPrimary : Pal::TextTertiary);
    }

    const bool pasteHovered = hover == WPaste;
    const bool pastePressed = active == WPaste;
    D2D1_RECT_F pr = rPasteBtn;
    if (pastePressed)
    {
        pr.top += 1.f;
        pr.bottom += 1.f;
    }
    FillRound (rt, pr, 2.f, pasteHovered ? Pal::Elevated : Pal::Surface);
    StrokeRound (rt, pr, 2.f, pasteHovered ? Pal::TextPrimary : Pal::BorderStrong, 1.f);
    DrawUiText (gfx, rt, L"粘贴", pr, gfx.Format (11.5f, 600, 4 | 8),
                pasteHovered ? Pal::TextPrimary : Pal::TextSecondary);

    const bool disabled = busy;
    const bool hovered = hover == WParse && ! disabled;
    const bool pressed = active == WParse && ! disabled;
    D2D1_RECT_F r = rParseBtn;
    if (pressed)
    {
        r.top += 1.f;
        r.bottom += 1.f;
    }
    const D2D1_COLOR_F bg = disabled ? Hex (0x2D1B1A) : (hovered ? Pal::AccentStrong : Pal::Accent);
    const D2D1_COLOR_F fg = disabled ? Hex (0x8F6865) : Pal::OnAccent;
    FillRound (rt, r, 2.f, bg);
    if (disabled)
        StrokeRound (rt, r, 2.f, Hex (0x4A2826), 1.f);
    DrawUiText (gfx, rt, busy ? L"解析中" : L"解析", r, gfx.Format (12.5f, 700, 4 | 8), fg);
}

void NativeUi::Impl::RenderStatus (ID2D1RenderTarget* rt)
{
    FillRect (rt, rStatusStrip, Pal::Surface);
    StrokeRect (rt, rStatusStrip, Pal::Border, 1.f);
    FillRect (rt, D2D1_RECT_F {rStatusStrip.left, rStatusStrip.top, rStatusStrip.left + 3.f, rStatusStrip.bottom},
              Pal::Accent);

    IDWriteTextFormat* fStage = gfx.Format (12.f, 700, 0);
    const std::wstring stageText = StageLabel (stage);
    const D2D1_RECT_F stageRect {rStatusStrip.left + 14.f, rStatusStrip.top + 10.f, rStatusStrip.left + 160.f,
                                 rStatusStrip.top + 28.f};
    DrawUiText (gfx, rt, stageText, stageRect, fStage, Pal::TextPrimary);
    const float stageW = gfx.Measure (stageText, fStage, 200.f).width;
    std::wstring detail;
    if (stage == L"download" && total > 0)
    {
        const int pct = static_cast<int> (std::min<uint64_t> (100, (got * 100) / total));
        detail = std::to_wstring (pct) + L"%  //  " + FormatBytes (got) + L" / " + FormatBytes (total);
    }
    else if (stage == L"download" && got > 0)
    {
        detail = FormatBytes (got);
    }
    if (! detail.empty ())
    {
        const D2D1_RECT_F detailRect {stageRect.left + stageW + 10.f, rStatusStrip.top + 11.f, rCancelBtn.left - 12.f,
                                      rStatusStrip.top + 28.f};
        DrawUiText (gfx, rt, detail, detailRect, gfx.Format (10.5f, 400, 2 | 32), Pal::TextSecondary);
    }
    FillRect (rt, rProgressTrack, Hex (0x242428));
    const float trackW = rProgressTrack.right - rProgressTrack.left;
    if (trackW > 0.f)
    {
        D2D1_RECT_F fillR = rProgressTrack;
        if (indeterminate)
        {
            const float phase = static_cast<float> ((GetTickCount64 () % 1150) / 1150.0);
            const float p = phase < 0.5f ? phase * 2.f : (1.f - phase) * 2.f;
            const float fillW = trackW * 0.28f;
            fillR.left = rProgressTrack.left + (trackW - fillW) * p;
            fillR.right = fillR.left + fillW;
        }
        else
        {
            const float frac =
                total > 0 ? static_cast<float> (static_cast<double> (got) / static_cast<double> (total)) : 0.f;
            const float cfrac = std::max (0.f, std::min (1.f, frac));
            fillR.right = rProgressTrack.left + trackW * cfrac;
        }
        if (fillR.right > fillR.left)
            FillRect (rt, fillR, Pal::Accent);
    }
    const bool hovered = hover == WCancel && ! cancelPending;
    const bool pressed = active == WCancel;
    D2D1_RECT_F r = rCancelBtn;
    if (pressed)
    {
        r.top += 1.f;
        r.bottom += 1.f;
    }
    FillRound (rt, r, 2.f, hovered ? Pal::Elevated : Pal::Bg);
    StrokeRound (rt, r, 2.f, hovered ? Pal::TextPrimary : Pal::BorderStrong, 1.f);
    const D2D1_COLOR_F fg =
        cancelPending ? WithAlpha (Pal::TextSecondary, 0.5f) : (hovered ? Pal::TextPrimary : Pal::TextSecondary);
    DrawUiText (gfx, rt, cancelPending ? L"取消中…" : L"取消", r, gfx.Format (11.f, 600, 4 | 8), fg);
}

void NativeUi::Impl::RenderBanner (ID2D1RenderTarget* rt)
{
    const D2D1_COLOR_F accentC =
        bannerLevel == 0 ? Pal::Danger : (bannerLevel == 1 ? Pal::Warning : Pal::TextPrimary);
    FillRect (rt, rBanner, Pal::Surface);
    StrokeRect (rt, rBanner, Pal::Border, 1.f);
    FillRect (rt, D2D1_RECT_F {rBanner.left, rBanner.top, rBanner.left + 3.f, rBanner.bottom}, accentC);

    const std::wstring tag = bannerLevel == 0 ? L"ERR" : (bannerLevel == 1 ? L"WARN" : L"INFO");
    const D2D1_RECT_F tagRect {rBanner.left + 12.f, rBanner.top + 9.f, rBanner.left + 50.f, rBanner.top + 26.f};
    DrawUiText (gfx, rt, tag, tagRect, gfx.Format (10.f, 700, 8 | 32), accentC);
    DrawUiText (gfx, rt, bannerText, rBannerText, gfx.Format (12.f, 400, 1), Pal::TextSecondary);
    const bool hovered = hover == WBannerClose;
    if (hovered)
        FillRound (rt, rBannerClose, 2.f, Pal::Elevated);
    DrawUiText (gfx, rt, L"×", rBannerClose, gfx.Format (15.f, 400, 4 | 8),
                hovered ? Pal::TextPrimary : Pal::TextTertiary);
}

void NativeUi::Impl::RenderEmpty (ID2D1RenderTarget* rt)
{
    FillRect (rt, rEmptyPanel, Pal::Surface);
    StrokeRect (rt, rEmptyPanel, Pal::Border, 1.f);
    DrawCornerTicks (rt, rEmptyPanel, 7.f, Pal::BorderStrong, 1.f);

    const float padX = 20.f;
    const D2D1_RECT_F idxRect {rEmptyPanel.left + padX, rEmptyPanel.top + 12.f, rEmptyPanel.left + 180.f,
                               rEmptyPanel.top + 28.f};
    DrawUiText (gfx, rt, L"01 // STANDBY", idxRect, gfx.Format (10.f, 700, 8 | 32), Pal::Accent);
    const D2D1_RECT_F sideRect {rEmptyPanel.right - 220.f, rEmptyPanel.top + 12.f, rEmptyPanel.right - padX,
                                rEmptyPanel.top + 28.f};
    DrawUiText (gfx, rt, L"NETEASE AUDIO DECK", sideRect, gfx.Format (9.5f, 400, 8 | 16 | 32), Pal::TextTertiary);

    DrawUiText (gfx, rt, L"粘贴网易云音乐单曲分享链接", rEmptyTitle, gfx.Format (16.f, 700, 2 | 8), Pal::TextPrimary);
    DrawUiText (gfx, rt, L"按 Enter 解析并下载原格式音频（FLAC / 320K MP3），不转 WAV，完成后从下方拖拽区拖入 FL Studio。",
                rEmptySub, gfx.Format (11.5f, 400, 1), Pal::TextSecondary);

    const float specTop = rEmptyPanel.bottom - 28.f;
    if (specTop > rEmptySub.bottom + 4.f)
    {
        FillRect (rt, D2D1_RECT_F {rEmptyPanel.left + padX, specTop, rEmptyPanel.right - padX, specTop + 1.f},
                  Hex (0x222226));
        DrawUiText (gfx, rt, L"FORMAT: ORIGINAL   ·   DRAG: CF_HDROP   ·   PASS-THROUGH: 2 IN / 2 OUT",
                    D2D1_RECT_F {rEmptyPanel.left + padX, specTop + 1.f, rEmptyPanel.right - padX, rEmptyPanel.bottom},
                    gfx.Format (9.5f, 400, 2 | 8 | 32), Pal::TextTertiary);
    }
}

void NativeUi::Impl::RenderCard (ID2D1RenderTarget* rt)
{
    FillRect (rt, rCard, Pal::Surface);
    StrokeRect (rt, rCard, Pal::Border, 1.f);
    FillRect (rt, D2D1_RECT_F {rCard.left, rCard.top, rCard.left + 2.f, rCard.bottom}, Pal::Accent);
    DrawCornerTicks (rt, rCard, 7.f, Pal::BorderStrong, 1.f);

    FillRect (rt, rCover, Pal::InputWell);
    ID2D1Bitmap* bmp = nullptr;
    Com<ID2D1Bitmap> frameCover; // frame-local bitmap for non-main targets (never stored in coverBitmap)
    if (! coverPixels.empty () && coverW > 0 && coverH > 0)
    {
        if (rt == gfx.Target ()) // main window render target: only domain allowed to touch member cache
        {
            if (! coverBitmap || bitmapToken != coverToken)
            {
                coverBitmap.Reset ();
                coverBitmap.Reset (CreateBitmapFromPixels (rt, coverPixels, coverW, coverH));
                bitmapToken = coverBitmap ? coverToken : 0;
            }
            bmp = coverBitmap.Get ();
        }
        else
        {
            frameCover.Reset (CreateBitmapFromPixels (rt, coverPixels, coverW, coverH));
            bmp = frameCover.Get ();
        }
    }
    rt->PushAxisAlignedClip (&rCover, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (bmp)
    {
        const D2D1_RECT_F dst = rCover;
        const D2D1_SIZE_F sz = bmp->GetSize ();
        D2D1_RECT_F src {0.f, 0.f, sz.width, sz.height};
        const float side = std::min (sz.width, sz.height);
        if (side > 0.f)
        {
            const float x0 = (sz.width - side) * 0.5f;
            const float y0 = (sz.height - side) * 0.5f;
            src = {x0, y0, x0 + side, y0 + side};
        }
        rt->DrawBitmap (bmp, &dst, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &src);
    }
    else
    {
        Com<ID2D1SolidColorBrush> crossFallback;
        if (ID2D1SolidColorBrush* cross = AcquireBrush (rt, Hex (0x202024), crossFallback))
        {
            rt->DrawLine (D2D1_POINT_2F {rCover.left, rCover.top}, D2D1_POINT_2F {rCover.right, rCover.bottom},
                          cross, 1.f);
            rt->DrawLine (D2D1_POINT_2F {rCover.right, rCover.top}, D2D1_POINT_2F {rCover.left, rCover.bottom},
                          cross, 1.f);
        }
        DrawUiText (gfx, rt, L"COVER", rCover, gfx.Format (10.f, 700, 4 | 8 | 32), Pal::TextTertiary);
    }
    rt->PopAxisAlignedClip ();
    StrokeRect (rt, rCover, Pal::BorderStrong, 1.f);

    Netease::UrlInfo urlInfo;
    urlInfo.type = trType;
    urlInfo.br = trBr;
    const std::wstring badgeText = QualityBadge (urlInfo);
    const bool isFlac = Text::ToLower (trType) == L"flac";
    IDWriteTextFormat* fBadge = gfx.Format (9.5f, 700, 4 | 8 | 32);
    const float bw = gfx.Measure (badgeText, fBadge, 200.f).width + 12.f;
    const D2D1_RECT_F badge {rCover.left + 4.f, rCover.bottom - 4.f - 17.f, rCover.left + 4.f + bw, rCover.bottom - 4.f};
    FillRect (rt, badge, isFlac ? Pal::Accent : Pal::TextPrimary);
    DrawUiText (gfx, rt, badgeText, badge, fBadge, isFlac ? Pal::OnAccent : Pal::StripeDark);

    const D2D1_RECT_F trackLabelRect {rTitle.left, rCard.top + 12.f, rTitle.right, rCard.top + 28.f};
    DrawUiText (gfx, rt, trCached ? L"01 // TRACK LOADED · CACHED" : L"01 // TRACK LOADED", trackLabelRect,
                gfx.Format (9.5f, 700, 8 | 32), trCached ? Pal::Success : Pal::Accent);

    DrawUiText (gfx, rt, trTitle.empty () ? L"未知曲目" : trTitle, rTitle, gfx.Format (18.f, 700, 1 | 2), Pal::TextPrimary);
    DrawUiText (gfx, rt, trArtists.empty () ? L"未知歌手" : trArtists, rArtists, gfx.Format (13.f, 400, 2),
                Pal::TextSecondary);
    if (! trAlbum.empty ())
        DrawUiText (gfx, rt, L"ALBUM // " + trAlbum, rAlbum, gfx.Format (10.5f, 400, 2 | 32), Pal::TextTertiary);

    struct Chip
    {
        std::wstring text;
        D2D1_COLOR_F color;
        D2D1_COLOR_F border;
    };
    std::vector<Chip> chips;
    chips.push_back ({FormatDuration (trDurationMs), Pal::TextPrimary, Pal::Border});
    const uint64_t sizeForChip = trFileSize > 0 ? trFileSize : static_cast<uint64_t> (std::max<int64_t> (0, trUrlSize));
    chips.push_back ({FormatBytes (sizeForChip), Pal::TextSecondary, Pal::Border});
    if (trCached)
        chips.push_back ({L"已缓存", Pal::Success, Hex (0x1F4638)});
    if (trDowngraded)
        chips.push_back ({L"降级音质", Pal::Warning, Hex (0x4D3615)});
    IDWriteTextFormat* fChip = gfx.Format (10.f, 600, 4 | 8 | 32);
    float cx = rMeta.left;
    const float chipTop = rMeta.top;
    const float chipH = 19.f;
    for (const auto& chip : chips)
    {
        const float cw = gfx.Measure (chip.text, fChip, 200.f).width + 14.f;
        if (cx + cw > rMeta.right && cx > rMeta.left)
            break;
        const D2D1_RECT_F cr {cx, chipTop, cx + cw, chipTop + chipH};
        FillRect (rt, cr, Pal::InputWell);
        StrokeRect (rt, cr, chip.border, 1.f);
        DrawUiText (gfx, rt, chip.text, cr, fChip, chip.color);
        cx += cw + 6.f;
    }
    if (! trQualityNote.empty ())
        DrawUiText (gfx, rt, trQualityNote, rNote, gfx.Format (11.f, 400, 1), Pal::TextSecondary);
}

void NativeUi::Impl::RenderDropZone (ID2D1RenderTarget* rt)
{
    const bool enabled = trCacheReady && hasTrack && ! trFilePath.empty ();
    const bool hovered = hover == WDrop && enabled;
    const bool copiedFlash = copiedUntilSec > 0.0 && NowSeconds () < copiedUntilSec;
    const float cx = (rDropZone.left + rDropZone.right) * 0.5f;
    const float cy = (rDropZone.top + rDropZone.bottom) * 0.5f;
    const float zoneW = rDropZone.right - rDropZone.left;
    const float zoneH = rDropZone.bottom - rDropZone.top;

    if (! enabled)
    {
        DrawDiagonalStripes (rt, rDropZone, 0.f, 28.f, Hex (0x0E0E10), Hex (0x131316));
        StrokeRect (rt, rDropZone, Pal::Border, 1.f, dashStyle);
        DrawCornerTicks (rt, rDropZone, 7.f, Pal::BorderStrong, 1.f);

        const float titleH = 20.f;
        const float subH = 18.f;
        const float top = cy - (titleH + 4.f + subH) * 0.5f;
        DrawUiText (gfx, rt, hasTrack ? L"拖拽区  //  CACHE CLEARED" : L"拖拽区  //  STANDBY",
                    D2D1_RECT_F {rDropZone.left + 16.f, top, rDropZone.right - 16.f, top + titleH},
                    gfx.Format (12.f, 700, 4 | 8 | 32), Pal::TextSecondary);
        DrawUiText (gfx, rt, hasTrack ? L"缓存已清理，请重新解析该曲目后恢复拖拽" : L"解析成功后激活黑白斜纹拖拽区，按住拖入 FL Studio 轨道或单击复制音频文件",
                    D2D1_RECT_F {rDropZone.left + 16.f, top + titleH + 4.f, rDropZone.right - 16.f, top + titleH + 4.f + subH},
                    gfx.Format (11.f, 400, 2 | 4 | 8), Pal::TextTertiary);
        return;
    }

    // Active state: subtle dark-charcoal diagonal stripes (just deeper than standby) scrolling top-to-bottom.
    const bool hot = hovered || dragging || copiedFlash;
    const D2D1_COLOR_F stripeLight = WithAlpha (Pal::StripeLight, hot ? 0.14f : 0.08f);
    DrawDiagonalStripes (rt, rDropZone, static_cast<float> (stripePhase), kStripePeriodY, Hex (0x0D0D0F), stripeLight);
    const D2D1_COLOR_F frameC = hot ? Pal::Accent : Pal::BorderStrong;
    StrokeRect (rt, rDropZone, frameC, hot ? 1.5f : 1.0f);
    DrawCornerTicks (rt, rDropZone, 7.f, hot ? Pal::Accent : Pal::TextSecondary, 1.f);
    std::wstring fileName = BaseName (trFilePath);
    if (fileName.empty ())
        fileName = L"音频文件";
    const std::wstring sizeText = FormatBytes (trFileSize);
    const std::wstring sub = dragging ? L"正在拖出音频文件…" : L"按住拖入 FL Studio 轨道 · 单击复制音频文件到剪贴板";
    const std::wstring statusTag =
        dragging ? L"DRAGGING" : (copiedFlash ? L"COPIED" : (hovered ? L"CLICK / DRAG" : L"DRAG READY"));

    const bool compact = zoneH < 118.f;
    const float plaqueW = std::max (200.f, std::min (zoneW - 28.f, std::max (360.f, zoneW * 0.58f)));
    const float idealH = compact ? 64.f : 96.f;
    const float plaqueH = std::max (48.f, std::min (zoneH - 16.f, idealH));
    const D2D1_RECT_F plaque {cx - plaqueW * 0.5f, cy - plaqueH * 0.5f, cx + plaqueW * 0.5f, cy + plaqueH * 0.5f};

    // Editorial hard offset shadow over the scrolling stripes (no soft AI blur).
    FillRect (rt, D2D1_RECT_F {plaque.left + 5.f, plaque.top + 5.f, plaque.right + 5.f, plaque.bottom + 5.f},
              Hex (0x000000, 0.72f));
    FillRect (rt, plaque, Pal::StripeDark);
    StrokeRect (rt, plaque, frameC, 1.5f);

    const float padX = 14.f;
    const float fileBarH = compact ? 24.f : 28.f;
    const D2D1_RECT_F fileBar {plaque.left + 1.5f, plaque.bottom - fileBarH - 1.5f, plaque.right - 1.5f,
                               plaque.bottom - 1.5f};
    FillRect (rt, fileBar, Pal::Surface);
    FillRect (rt, D2D1_RECT_F {fileBar.left, fileBar.top, fileBar.right, fileBar.top + 1.f}, Pal::Border);

    const float headerTop = plaque.top + (compact ? 8.f : 11.f);
    const float headerH = 20.f;
    IDWriteTextFormat* fTag = gfx.Format (9.5f, 700, 4 | 8 | 32);
    const float tagW = gfx.Measure (statusTag, fTag, 160.f).width + 14.f;
    const D2D1_RECT_F tagRect {plaque.right - padX - tagW, headerTop + 1.f, plaque.right - padX, headerTop + headerH - 1.f};
    FillRect (rt, tagRect, hot ? Pal::Accent : Pal::TextPrimary);
    DrawUiText (gfx, rt, statusTag, tagRect, fTag, hot ? Pal::OnAccent : Pal::StripeDark);

    DrawUiText (gfx, rt, L"拖拽区",
                D2D1_RECT_F {plaque.left + padX, headerTop, tagRect.left - 8.f, headerTop + headerH},
                gfx.Format (13.5f, 700, 2 | 8), Pal::TextPrimary);

    if (! compact)
    {
        DrawUiText (gfx, rt, sub,
                    D2D1_RECT_F {plaque.left + padX, headerTop + headerH + 4.f, plaque.right - padX, fileBar.top - 4.f},
                    gfx.Format (11.f, 400, 2 | 8), Pal::TextSecondary);
    }

    IDWriteTextFormat* fSize = gfx.Format (10.5f, 600, 8 | 16 | 32);
    const float sizeW = gfx.Measure (sizeText, fSize, 120.f).width + 8.f;
    const D2D1_RECT_F sizeRect {fileBar.right - padX - sizeW, fileBar.top + 1.f, fileBar.right - padX, fileBar.bottom};
    const D2D1_RECT_F nameRect {fileBar.left + padX, fileBar.top + 1.f, sizeRect.left - 8.f, fileBar.bottom};
    DrawUiText (gfx, rt, fileName, nameRect, gfx.Format (11.f, 400, 2 | 8), Pal::TextPrimary);
    DrawUiText (gfx, rt, sizeText, sizeRect, fSize, hot ? Pal::Accent : Pal::TextSecondary);
}

void NativeUi::Impl::RenderFooter (ID2D1RenderTarget* rt)
{
    FillRect (rt, rFooter, Hex (0x0E0E10));
    FillRect (rt, D2D1_RECT_F {0.f, rFooter.top, W, rFooter.top + 1.f}, Pal::Border);
    const float ledY = (rFooter.top + rFooter.bottom) * 0.5f;
    const D2D1_COLOR_F ledC =
        busy ? Pal::Accent : ((hasTrack && trCacheReady && ! trFilePath.empty ()) ? Pal::Success : Pal::TextTertiary);
    FillRect (rt, D2D1_RECT_F {16.f, ledY - 2.5f, 21.f, ledY + 2.5f}, ledC);
    D2D1_RECT_F sr = rFooterStatus;
    sr.right = rFooterDir.left - 12.f;
    DrawUiText (gfx, rt, footerStatus, sr, gfx.Format (10.5f, 400, 2 | 8), Pal::TextSecondary);
    DrawUiText (gfx, rt, dataDir, rFooterDir, gfx.Format (10.f, 400, 2 | 8 | 16 | 32), Pal::TextTertiary);
}

void NativeUi::Impl::RenderDrawer (ID2D1RenderTarget* rt)
{
    const float a = drawerAnim;
    if (a <= 0.001f)
        return;
    const float closedX = W - drawerWidth;
    float drawerX = W - drawerWidth * a;
    if (animating)
    {
        // Snap only the animated slide offset to whole device pixels: the resting geometry stays
        // exact, but every animation frame then draws the drawer text at the same sub-pixel phase
        // as the final frame. A continuously changing fractional offset makes DirectWrite snap /
        // re-rasterize every glyph run on every tick (glyph spacing wobbles inside a word and the
        // text switches between ClearType and greyscale as the fractional clip crosses the pixel
        // grid), which is what showed up as the labels jumping and re-rasterizing while sliding.
        const float s = scale > 0.f ? scale : 1.f;
        drawerX = closedX + std::round ((drawerX - closedX) * s) / s;
    }
    const float deltaX = drawerX - closedX;
    FillRect (rt, D2D1_RECT_F {0.f, 0.f, W, H}, Hex (0x000000, 0.68f * a));
    FillRect (rt, D2D1_RECT_F {drawerX, 0.f, drawerX + drawerWidth, H}, Hex (0x121214));
    FillRect (rt, D2D1_RECT_F {drawerX, 0.f, drawerX + 1.f, H}, Pal::BorderStrong);

    auto shifted = [&] (const D2D1_RECT_F& base)
    {
        D2D1_RECT_F r = base;
        r.left += deltaX;
        r.right += deltaX;
        r.top -= drawerScroll;
        r.bottom -= drawerScroll;
        return r;
    };

    const D2D1_RECT_F bodyClip {drawerX, 48.f, drawerX + drawerWidth, H};
    rt->PushAxisAlignedClip (&bodyClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    IDWriteTextFormat* fLabel = gfx.Format (11.5f, 700, 0);
    IDWriteTextFormat* fHint = gfx.Format (10.5f, 400, 1);
    IDWriteTextFormat* fMono = gfx.Format (10.5f, 400, 1 | 32);

    const bool controlsLive = DrawerControlsReady ();
    DrawUiText (gfx, rt, L"01  登录态 Cookie", shifted (rCookieLabel), fLabel, Pal::TextPrimary);
    const D2D1_RECT_F cookieBox = shifted (rCookieBox);
    FillRound (rt, cookieBox, 2.f, Pal::InputWell);
    const bool cookieFocus = controlsLive && editCookie && GetFocus () == editCookie;
    StrokeRound (rt, cookieBox, 2.f, cookieFocus ? Pal::Accent : Pal::Border, cookieFocus ? 1.5f : 1.f);
    if (editCookie && (GetWindowLongPtrW (editCookie, GWL_STYLE) & WS_VISIBLE) == 0)
    {
        const std::wstring preview = GetControlText (editCookie);
        if (! preview.empty ())
        {
            // Same insets/font/colour as the native multiline EDIT (EM_SETMARGINS 8 DIP, fontUi,
            // Pal::TextPrimary) so the box does not reflow when the native control appears.
            const D2D1_RECT_F pr = shifted (rCookieEdit);
            DrawUiText (gfx, rt, preview,
                        D2D1_RECT_F {pr.left + kCookieTextInsetDip, pr.top, pr.right - kCookieTextInsetDip,
                                     pr.bottom},
                        gfx.Format (kNativeStandInTextDip, 400, 1 | 2), Pal::TextPrimary);
        }
    }
    DrawUiText (gfx, rt, cookieHint, shifted (rCookieHint), fHint, Pal::TextTertiary);
    // QR login: compact button on the section-01 label row, QR image + status under the cookie hint.
    {
        const bool qrLoading = qrState == QrState::Loading;
        const bool qrHover = ! qrLoading && hover == WQrLogin;
        D2D1_RECT_F qb = shifted (rQrBtn);
        if (! qrLoading && active == WQrLogin)
        {
            qb.top += 1.f;
            qb.bottom += 1.f;
        }
        FillRound (rt, qb, 2.f, qrHover ? Pal::Elevated : Pal::Bg);
        StrokeRound (rt, qb, 2.f, qrLoading ? Pal::Border : (qrHover ? Pal::Accent : Pal::BorderStrong), 1.f);
        const std::wstring qrLabel = qrLoading
                                         ? std::wstring (L"获取中…")
                                         : (qrState == QrState::Idle ? std::wstring (L"扫码登录")
                                                                     : std::wstring (L"刷新二维码"));
        DrawUiText (gfx, rt, qrLabel, qb, gfx.Format (10.5f, 600, 4 | 8),
                    qrLoading ? Pal::TextTertiary : (qrHover ? Pal::TextPrimary : Pal::TextSecondary));
    }
    if (qrState != QrState::Idle)
    {
        IDWriteTextFormat* fQrStatus = gfx.Format (11.5f, 600, 1);
        IDWriteTextFormat* fQrDetail = gfx.Format (10.5f, 400, 1);
        D2D1_COLOR_F qrStatusColor = Pal::TextPrimary;
        if (qrState == QrState::Scanned)
            qrStatusColor = Pal::Accent;
        else if (qrState == QrState::Confirmed)
            qrStatusColor = Pal::Success;
        else if (qrState == QrState::Expired)
            qrStatusColor = Pal::Warning;
        else if (qrState == QrState::Error)
            qrStatusColor = Pal::Danger;
        else if (qrState == QrState::Loading)
            qrStatusColor = Pal::TextSecondary;
        if (! qrMatrix.empty ())
        {
            const D2D1_RECT_F qbox = shifted (rQrBox);
            FillRound (rt, qbox, 2.f, Hex (0xFFFFFF));
            StrokeRound (rt, qbox, 2.f, Pal::BorderStrong, 1.f);
            const int n = qrMatrix.size;
            const float quiet = 4.f;
            const float pitch = (qbox.right - qbox.left) / (static_cast<float> (n) + quiet * 2.f);
            const D2D1_COLOR_F dark = Hex (0x0C0C0D);
            for (int y = 0; y < n; ++y)
            {
                for (int x = 0; x < n; ++x)
                {
                    if (! qrMatrix.at (x, y))
                        continue;
                    const float mx = qbox.left + (static_cast<float> (x) + quiet) * pitch;
                    const float my = qbox.top + (static_cast<float> (y) + quiet) * pitch;
                    FillRect (rt, D2D1_RECT_F {mx, my, mx + pitch, my + pitch}, dark);
                }
            }
            const D2D1_RECT_F tr = shifted (rQrText);
            const float tw = std::max (20.f, tr.right - tr.left);
            const float sh = std::max (16.f, gfx.Measure (qrStatus, fQrStatus, tw).height);
            DrawUiText (gfx, rt, qrStatus, D2D1_RECT_F {tr.left, tr.top, tr.right, tr.top + sh}, fQrStatus,
                        qrStatusColor);
            DrawUiText (gfx, rt, qrDetail, D2D1_RECT_F {tr.left, tr.top + sh + 4.f, tr.right, tr.bottom}, fQrDetail,
                        Pal::TextSecondary);
        }
        else
        {
            const D2D1_RECT_F sr = shifted (rQrStatus);
            const float sw = std::max (20.f, sr.right - sr.left);
            const float sh = std::max (16.f, gfx.Measure (qrStatus, fQrStatus, sw).height);
            DrawUiText (gfx, rt, qrStatus, D2D1_RECT_F {sr.left, sr.top, sr.right, sr.top + sh}, fQrStatus,
                        qrStatusColor);
            DrawUiText (gfx, rt, qrDetail, D2D1_RECT_F {sr.left, sr.top + sh + 4.f, sr.right, sr.bottom}, fQrDetail,
                        Pal::TextSecondary);
        }
    }

    if (rQrCookieBtn.right > rQrCookieBtn.left)
    {
        D2D1_RECT_F cbr = shifted (rQrCookieBtn);
        const bool cHover = hover == WQrCookieGuide;
        if (active == WQrCookieGuide)
        {
            cbr.top += 1.f;
            cbr.bottom += 1.f;
        }
        FillRound (rt, cbr, 2.f, cHover ? Pal::Elevated : Pal::Bg);
        StrokeRound (rt, cbr, 2.f, cHover ? Pal::Accent : Pal::BorderStrong, 1.f);
        DrawUiText (gfx, rt, L"改用粘贴 Cookie", cbr, gfx.Format (11.f, 600, 4 | 8),
                    cHover ? Pal::TextPrimary : Pal::Accent);
    }
    auto drawComboPreview = [&] (const D2D1_RECT_F& baseRect, HWND ctl)
    {
        if (ctl && (GetWindowLongPtrW (ctl, GWL_STYLE) & WS_VISIBLE) != 0)
            return;
        // Mirrors the native PaintComboField exactly (same fill, border, text inset/size/weight and
        // a single chevron in the same arrow zone), so hiding/showing the native ComboBox while the
        // drawer slides or scrolls never changes the field's look or re-rasterises its text.
        D2D1_RECT_F cr = shifted (baseRect);
        // The native ComboBox is taller than its 34 DIP layout rect (Windows adds its frame/edge
        // around the selection-field item height, 6px at 96dpi). Cover the same physical box so the
        // preview text and chevron centre line up with the native ones to the pixel.
        if (ctl)
        {
            const int itemH = static_cast<int> (SendMessageW (ctl, CB_GETITEMHEIGHT, static_cast<WPARAM> (-1), 0));
            RECT wr {};
            if (itemH > 0 && GetWindowRect (ctl, &wr))
            {
                const float extraDip =
                    static_cast<float> ((wr.bottom - wr.top) - itemH) / (scale > 0.f ? scale : 1.f);
                if (extraDip > 0.f && extraDip < 24.f)
                    cr.bottom += extraDip;
            }
        }
        const bool focused = ctl && GetFocus () == ctl;
        DrawComboFace (rt, gfx, cr, ComboCurrentText (ctl), focused);
    };

    DrawUiText (gfx, rt, L"02  音质档位", shifted (rQualityLabel), fLabel, Pal::TextPrimary);
    drawComboPreview (rQualityCombo, comboQuality);
    DrawUiText (gfx, rt, qualityHint, shifted (rQualityHint), fHint, Pal::TextTertiary);

    DrawUiText (gfx, rt, L"03  运行时目录", shifted (rDataLabel), fLabel, Pal::TextPrimary);
    const D2D1_RECT_F dataBox = shifted (rDataBox);
    FillRound (rt, dataBox, 2.f, Pal::InputWell);
    StrokeRound (rt, dataBox, 2.f, Pal::Border, 1.f);
    D2D1_RECT_F dataTextR = dataBox;
    dataTextR.left += 9.f;
    dataTextR.right -= 9.f;
    dataTextR.top += 7.f;
    dataTextR.bottom -= 7.f;
    DrawUiText (gfx, rt, dataDir, dataTextR, fMono, Pal::TextSecondary);
    if (! dataDirNote.empty ())
        DrawUiText (gfx, rt, dataDirNote, shifted (rDataNote), gfx.Format (10.5f, 400, 2 | 8),
                    dataDirWarn ? Pal::Danger : Pal::TextTertiary);

    DrawUiText (gfx, rt, L"04  版本与更新", shifted (rUpdateLabel), fLabel, Pal::TextPrimary);
    DrawUiText (gfx, rt, updateVersionText, shifted (rUpdateVersion), gfx.Format (10.5f, 400, 8 | 16),
                Pal::TextTertiary);
    D2D1_COLOR_F updateStatusColor = Pal::TextSecondary;
    if (updateState == UpdateState::Error)
        updateStatusColor = Pal::Danger;
    else if (updateState == UpdateState::ReadyToInstall || updateState == UpdateState::UpToDate)
        updateStatusColor = Pal::Success;
    else if (updateState == UpdateState::Downloading || updateState == UpdateState::Checking)
        updateStatusColor = Pal::Accent;
    DrawUiText (gfx, rt, updateStatusShown, shifted (rUpdateStatus), fHint, updateStatusColor);
    {
        D2D1_RECT_F ub = shifted (rUpdateBtn);
        const bool updateEnabled = UpdateButtonEnabled ();
        const bool updateHover = updateEnabled && hover == WUpdateAction;
        if (updateEnabled && active == WUpdateAction)
        {
            ub.top += 1.f;
            ub.bottom += 1.f;
        }
        FillRound (rt, ub, 2.f, ! updateEnabled ? Hex (0x2D1B1A) : (updateHover ? Pal::AccentStrong : Pal::Accent));
        DrawUiText (gfx, rt, UpdateButtonLabel (), ub, gfx.Format (12.f, 700, 4 | 8),
                    ! updateEnabled ? Hex (0x8F6865) : Pal::OnAccent);
    }
    D2D1_RECT_F sr = shifted (rSaveBtn);
    const bool saveHover = hover == WSave;
    if (active == WSave)
    {
        sr.top += 1.f;
        sr.bottom += 1.f;
    }
    FillRound (rt, sr, 2.f, saveHover ? Pal::AccentStrong : Pal::Accent);
    DrawUiText (gfx, rt, L"保存设置", sr, gfx.Format (12.f, 700, 4 | 8), Pal::OnAccent);

    D2D1_RECT_F cr = shifted (rClearCacheBtn);
    const bool clearHover = hover == WClearCache;
    if (active == WClearCache)
    {
        cr.top += 1.f;
        cr.bottom += 1.f;
    }
    FillRound (rt, cr, 2.f, clearHover ? Hex (0x2A1416) : Pal::Bg);
    StrokeRound (rt, cr, 2.f, clearHover ? Pal::Danger : Hex (0x4A2628), 1.f);
    DrawUiText (gfx, rt, L"清理缓存", cr, gfx.Format (12.f, 700, 4 | 8), Pal::Danger);

    if (! saveStatus.empty ())
    {
        D2D1_COLOR_F sc = Pal::TextSecondary;
        if (saveStatusKind == 1)
            sc = Pal::Success;
        else if (saveStatusKind == 2)
            sc = Pal::Danger;
        DrawUiText (gfx, rt, saveStatus, shifted (rSaveStatus), gfx.Format (11.f, 400, 1), sc);
    }
    DrawUiText (gfx, rt, L"字体：MiSans Bold · 小米字体", shifted (rFontHint), fHint, Pal::TextSecondary);
    rt->PopAxisAlignedClip ();

    if (drawerScrollMax > 0.5f && H > 80.f)
    {
        const float viewport = H - 48.f;
        const float totalH = viewport + drawerScrollMax;
        const float thumbH = std::max (28.f, viewport * (viewport / totalH));
        const float maxThumbY = H - 8.f - thumbH;
        const float minThumbY = 48.f + 8.f;
        const float thumbY = minThumbY + (maxThumbY - minThumbY) * (drawerScroll / drawerScrollMax);
        // The 3px thumb is snapped to whole device pixels (both axes): a fractional edge gets
        // re-antialiased on every scroll tick and the thumb appears to shimmer while scrolling.
        const float s = scale > 0.f ? scale : 1.f;
        auto snapPx = [s] (float v) { return std::round (v * s) / s; };
        const float thumbLeft = snapPx (drawerX + drawerWidth - 6.f);
        const float thumbRight = std::max (thumbLeft + 1.f / s, snapPx (drawerX + drawerWidth - 3.f));
        const float thumbTop = snapPx (thumbY);
        const float thumbBottom = std::max (thumbTop + 1.f / s, snapPx (thumbY + thumbH));
        FillRect (rt, D2D1_RECT_F {thumbLeft, thumbTop, thumbRight, thumbBottom}, Pal::BorderStrong);
    }

    FillRect (rt, D2D1_RECT_F {drawerX, 0.f, drawerX + drawerWidth, 48.f}, Hex (0x101012));
    FillRect (rt, D2D1_RECT_F {drawerX, 0.f, drawerX + 48.f, 2.f}, Pal::Accent);
    FillRect (rt, D2D1_RECT_F {drawerX, 47.f, drawerX + drawerWidth, 48.f}, Pal::Border);
    DrawUiText (gfx, rt, L"设置  //  CONFIG", D2D1_RECT_F {drawerX + 18.f, 0.f, drawerX + drawerWidth - 84.f, 48.f},
                gfx.Format (13.f, 700, 8 | 32), Pal::TextPrimary);
    D2D1_RECT_F closeR = rDrawerClose;
    closeR.left += deltaX;
    closeR.right += deltaX;
    const bool closeHover = hover == WSettingsClose;
    if (active == WSettingsClose)
    {
        closeR.top += 1.f;
        closeR.bottom += 1.f;
    }
    FillRound (rt, closeR, 2.f, closeHover ? Pal::Elevated : Pal::Surface);
    StrokeRound (rt, closeR, 2.f, closeHover ? Pal::TextPrimary : Pal::BorderStrong, 1.f);
    DrawUiText (gfx, rt, L"关闭", closeR, gfx.Format (11.f, 600, 4 | 8),
                closeHover ? Pal::TextPrimary : Pal::TextSecondary);
}

void NativeUi::Impl::RenderBeat (ID2D1RenderTarget* rt)
{
    FillRect (rt, rBeatPanel, Pal::Surface);
    StrokeRect (rt, rBeatPanel, Pal::Border, 1.f);
    DrawCornerTicks (rt, rBeatPanel, 7.f, Pal::BorderStrong, 1.f);
    FillRect (rt, D2D1_RECT_F {rBeatPanel.left, rBeatPanel.top, rBeatPanel.left + 2.f, rBeatPanel.bottom},
              Pal::Accent);

    DrawUiText (gfx, rt, L"02 // BEAT & KEY", rBeatIndex, gfx.Format (10.f, 700, 8 | 32), Pal::Accent);
    DrawUiText (gfx, rt, L"LOCAL ANALYSIS", rBeatSide, gfx.Format (9.5f, 400, 8 | 16 | 32), Pal::TextTertiary);

    std::wstring trackLine = L"尚未解析曲目";
    if (hasTrack)
    {
        trackLine = trTitle.empty () ? std::wstring (L"未知曲目") : trTitle;
        if (! trArtists.empty ())
            trackLine += L" — " + trArtists;
    }
    DrawUiText (gfx, rt, trackLine, rBeatTrack, gfx.Format (12.f, 400, 2 | 8),
                hasTrack ? Pal::TextSecondary : Pal::TextTertiary);
    if (rBeatTrack.bottom > rBeatTrack.top)
    {
        FillRect (rt,
                  D2D1_RECT_F {rBeatPanel.left + 20.f, rBeatTrack.bottom + 5.f, rBeatPanel.right - 20.f,
                               rBeatTrack.bottom + 6.f},
                  Pal::Border);
    }

    const std::wstring bpmValue = BpmText ();
    const bool done = ! bpmValue.empty ();
    const std::wstring bpmText = done ? bpmValue : std::wstring (L"--");
    DrawUiText (gfx, rt, bpmText, rBeatBpm, gfx.Format (46.f, 800, 8 | 32), done ? Pal::TextPrimary : Pal::TextTertiary);
    DrawUiText (gfx, rt, L"BPM", rBeatBpmUnit, gfx.Format (11.f, 700, 8 | 32), Pal::TextTertiary);
    DrawUiText (gfx, rt, L"KEY // 调性", rBeatKeyLabel, gfx.Format (9.5f, 700, 8 | 32), Pal::TextTertiary);
    const std::wstring keyText = done && ! beatKey.empty () ? beatKey : std::wstring (L"--");
    DrawUiText (gfx, rt, keyText, rBeatKeyValue, gfx.Format (20.f, 700, 8), done ? Pal::TextPrimary : Pal::TextTertiary);

    std::wstring statusText;
    D2D1_COLOR_F statusColor = Pal::TextTertiary;
    if (hasTrack && ! trCacheReady)
    {
        statusText = L"缓存已清理 · 请重新解析该曲目后再分析";
        statusColor = Pal::TextTertiary;
    }
    else if (! hasTrack || trFilePath.empty ())
    {
        statusText = L"尚未解析曲目 · 先在「解析」页粘贴分享链接";
    }
    else if (beatState == BeatState::Running)
    {
        statusText = L"本地分析中…（解码音频 + 估计 BPM / 调性）";
        statusColor = Pal::TextSecondary;
    }
    else if (beatState == BeatState::Done)
    {
        if (beatBpmFromModel && beatKeyFromModel)
            statusText = L"分析完成 · 全模型估计（BPM 与调性），半速/倍速可能有两种解读，请与曲目核对";
        else if (beatBpmFromModel)
            statusText = L"分析完成 · BPM 模型估计 + 调性传统估计（DSP），请与曲目核对";
        else if (beatKeyFromModel)
            statusText = L"分析完成 · BPM 传统估计（DSP）+ 调性模型估计，请与曲目核对";
        else
            statusText = L"分析完成 · 本地传统估计（DSP 回退），半速/倍速可能有两种解读，请与曲目核对";
        statusColor = Pal::Success;
    }
    else if (beatState == BeatState::Failed)
    {
        statusText = L"分析失败：" + (beatError.empty () ? std::wstring (L"未知错误") : beatError);
        statusColor = Pal::Danger;
    }
    else
    {
        statusText = L"等待分析";
    }
    DrawUiText (gfx, rt, statusText, rBeatStatus, gfx.Format (11.5f, 400, 2 | 8), statusColor);
    if (Runtime::TestMode ())
        lastBeatHintRendered = kBeatHintText;
    DrawUiText (gfx, rt, kBeatHintText, rBeatHint, gfx.Format (10.5f, 400, 2 | 8), Pal::TextTertiary);

    const bool copyEnabled = done;
    const bool copyHovered = copyEnabled && hover == WBeatCopy;
    const bool copyPressed = copyEnabled && active == WBeatCopy;
    const bool copied = copyBpmUntilSec > 0.0 && NowSeconds () < copyBpmUntilSec;
    D2D1_RECT_F cr = rBeatCopyBtn;
    if (copyPressed)
    {
        cr.top += 1.f;
        cr.bottom += 1.f;
    }
    FillRound (rt, cr, 2.f, ! copyEnabled ? Hex (0x2D1B1A) : (copyHovered ? Pal::AccentStrong : Pal::Accent));
    if (! copyEnabled)
        StrokeRound (rt, cr, 2.f, Hex (0x4A2826), 1.f);
    DrawUiText (gfx, rt, copied ? L"已复制 BPM" : L"复制 BPM", cr, gfx.Format (12.5f, 700, 4 | 8),
                ! copyEnabled ? Hex (0x8F6865) : Pal::OnAccent);

    const bool retryEnabled = trCacheReady && hasTrack && ! trFilePath.empty () && beatState != BeatState::Running;
    const bool retryHovered = retryEnabled && hover == WBeatRetry;
    const bool retryPressed = retryEnabled && active == WBeatRetry;
    D2D1_RECT_F rr = rBeatRetryBtn;
    if (retryPressed)
    {
        rr.top += 1.f;
        rr.bottom += 1.f;
    }
    FillRound (rt, rr, 2.f, retryHovered ? Pal::Elevated : Pal::Bg);
    StrokeRound (rt, rr, 2.f, retryHovered ? Pal::TextPrimary : Pal::BorderStrong, 1.f);
    DrawUiText (gfx, rt, beatState == BeatState::Running ? L"分析中…" : L"重新分析", rr, gfx.Format (11.5f, 600, 4 | 8),
                retryEnabled ? (retryHovered ? Pal::TextPrimary : Pal::TextSecondary)
                             : WithAlpha (Pal::TextSecondary, 0.45f));
}

void NativeUi::Impl::Render (ID2D1RenderTarget* rt)
{
    FillRect (rt, D2D1_RECT_F {0.f, 0.f, W, H}, Pal::Bg);
    RenderTopbar (rt);
    if (page == 0)
    {
        RenderSearch (rt);
        if (busy)
            RenderStatus (rt);
    }
    if (bannerVisible)
        RenderBanner (rt);
    if (page == 0)
    {
        if (hasTrack)
            RenderCard (rt);
        else
            RenderEmpty (rt);
        RenderDropZone (rt);
    }
    else
    {
        RenderBeat (rt);
    }
    RenderFooter (rt);
    if (drawerAnim > 0.001f)
        RenderDrawer (rt);
}

void NativeUi::Impl::WriteSnapshot ()
{
    if (snapshotPath.empty ())
        return;
    EnsureLayout ();
    const bool ok = WritePngSnapshot (
        snapshotPath, static_cast<UINT> (pxW), static_cast<UINT> (pxH),
        static_cast<UINT> (std::lround (EffDpi ())), gfx.Wic (), gfx.Factory (),
        [this] (ID2D1RenderTarget* rt) {
            Com<ID2D1SolidColorBrush> snapBrush;
            if (SUCCEEDED (rt->CreateSolidColorBrush (Pal::Bg, snapBrush.Put ())) && snapBrush)
            {
                ScopedSolidBrush brushScope (rt, snapBrush.Get ());
                Render (rt);
            }
            else
            {
                Render (rt);
            }
        });
    Log (std::wstring (L"event=snapshot ok=") + (ok ? L"1" : L"0") + L" path=" + snapshotPath);
}

NativeUi::NativeUi (std::function<void (const std::wstring&)> logger, std::function<void ()> onDestroyed,
                    std::shared_ptr<ProjectStateStore> projectStore)
    : impl_ (new Impl (std::move (logger), std::move (onDestroyed), std::move (projectStore)))
{
}

NativeUi::~NativeUi ()
{
    if (impl_)
        impl_->Destroy ();
}

bool NativeUi::Create (HWND parent, int widthPx, int heightPx)
{
    return impl_->Create (parent, widthPx, heightPx);
}

bool NativeUi::Destroy ()
{
    return impl_ ? impl_->Destroy () : true;
}

void NativeUi::Resize (int widthPx, int heightPx)
{
    impl_->Resize (widthPx, heightPx);
}

void NativeUi::Focus ()
{
    impl_->Focus ();
}

HWND NativeUi::Hwnd () const
{
    return impl_ ? impl_->hwnd : nullptr;
}

bool NativeUi::Ready () const
{
    return impl_ && impl_->ready;
}

} // namespace Netmusic
