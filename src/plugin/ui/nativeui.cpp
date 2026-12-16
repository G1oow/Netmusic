#include "nativeui.h"

#include "drag.h"
#include "fetch.h"
#include "fonts.h"
#include "http.h"
#include "netease.h"
#include "runtime.h"
#include "text.h"

#include <objbase.h>
#ifdef DrawText
#undef DrawText
#endif
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace Netmusic {

namespace {

constexpr UINT kMsgWorker = WM_APP + 0x40;
constexpr UINT kMsgOpenSettings = WM_APP + 0x60;
constexpr UINT kMsgSnapshot = WM_APP + 0x62;
constexpr UINT_PTR kTimerDrawer = 1;
constexpr UINT_PTR kTimerProgress = 2;
constexpr UINT_PTR kTimerSync = 3;
const wchar_t* const kPropName = L"NetmusicNativeUi";

constexpr int kIdLink = 101;
constexpr int kIdQuality = 102;
constexpr int kIdFont = 103;
constexpr int kIdCookie = 104;

constexpr UINT kEmSetCueBanner = 0x1501;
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

D2D1_COLOR_F Hex (unsigned rgb, float alpha = 1.0f)
{
    return D2D1_COLOR_F { ((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, alpha };
}

D2D1_COLOR_F WithAlpha (const D2D1_COLOR_F& c, float alpha)
{
    return D2D1_COLOR_F { c.r, c.g, c.b, c.a * alpha };
}

namespace Pal {
const D2D1_COLOR_F Bg = Hex (0x000000);
const D2D1_COLOR_F Surface = Hex (0x0D0B14);
const D2D1_COLOR_F Elevated = Hex (0x171324);
const D2D1_COLOR_F Border = Hex (0x262038);
const D2D1_COLOR_F TextPrimary = Hex (0xF4F2FF);
const D2D1_COLOR_F TextSecondary = Hex (0xB8B3CC);
const D2D1_COLOR_F TextTertiary = Hex (0x8E8AA3);
const D2D1_COLOR_F Accent = Hex (0xA78BFA);
const D2D1_COLOR_F AccentStrong = Hex (0x7C3AED);
const D2D1_COLOR_F AccentMuted = Hex (0xA78BFA, 0.14f);
const D2D1_COLOR_F OnAccent = Hex (0x160B2E);
const D2D1_COLOR_F Success = Hex (0x4ADE80);
const D2D1_COLOR_F Warning = Hex (0xFBBF24);
const D2D1_COLOR_F Danger = Hex (0xF87171);
} // namespace Pal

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

// --- Direct2D / DirectWrite / WIC -----------------------------------------------------

void FillRect (ID2D1RenderTarget* rt, const D2D1_RECT_F& r, const D2D1_COLOR_F& c)
{
    if (! rt || r.right <= r.left || r.bottom <= r.top)
        return;
    Com<ID2D1SolidColorBrush> brush;
    if (FAILED (rt->CreateSolidColorBrush (c, brush.Put ())) || !brush)
        return;
    rt->FillRectangle (&r, brush.Get ());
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
    Com<ID2D1SolidColorBrush> brush;
    if (FAILED (rt->CreateSolidColorBrush (c, brush.Put ())) || !brush)
        return;
    const D2D1_ROUNDED_RECT rr { r, radius, radius };
    rt->FillRoundedRectangle (&rr, brush.Get ());
}

void StrokeRound (ID2D1RenderTarget* rt, const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c,
                  float strokeWidth = 1.0f, ID2D1StrokeStyle* style = nullptr)
{
    if (! rt || r.right <= r.left || r.bottom <= r.top)
        return;
    Com<ID2D1SolidColorBrush> brush;
    if (FAILED (rt->CreateSolidColorBrush (c, brush.Put ())) || !brush)
        return;
    const D2D1_ROUNDED_RECT rr { r, radius, radius };
    rt->DrawRoundedRectangle (&rr, brush.Get (), strokeWidth, style);
}

void FillEllipse (ID2D1RenderTarget* rt, float cx, float cy, float rx, float ry, const D2D1_COLOR_F& c)
{
    if (! rt || rx <= 0.f || ry <= 0.f)
        return;
    Com<ID2D1SolidColorBrush> brush;
    if (FAILED (rt->CreateSolidColorBrush (c, brush.Put ())) || !brush)
        return;
    const D2D1_ELLIPSE e { D2D1_POINT_2F {cx, cy}, rx, ry };
    rt->FillEllipse (&e, brush.Get ());
}

void DrawUiText (ID2D1RenderTarget* rt, const std::wstring& text, const D2D1_RECT_F& r, IDWriteTextFormat* fmt,
                 const D2D1_COLOR_F& c)
{
    if (! rt || ! fmt || text.empty () || r.right <= r.left || r.bottom <= r.top)
        return;
    Com<ID2D1SolidColorBrush> brush;
    if (FAILED (rt->CreateSolidColorBrush (c, brush.Put ())) || !brush)
        return;
    rt->DrawText (text.c_str (), static_cast<UINT32> (text.size ()), fmt, &r, brush.Get (),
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
    const HRESULT coHr = CoInitializeEx (nullptr, COINIT_MULTITHREADED);
    const bool coInit = SUCCEEDED (coHr);
    IWICImagingFactory* wic = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    bool ok = false;
    do
    {
        if (FAILED (CoCreateInstance (CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      __uuidof (IWICImagingFactory), reinterpret_cast<void**> (&wic))) ||
            ! wic)
            break;
        if (FAILED (wic->CreateStream (&stream)) || ! stream)
            break;
        if (FAILED (stream->InitializeFromMemory (reinterpret_cast<BYTE*> (const_cast<char*> (bytes.data ())),
                                                  static_cast<DWORD> (bytes.size ()))))
            break;
        if (FAILED (wic->CreateDecoderFromStream (stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) || ! decoder)
            break;
        if (FAILED (decoder->GetFrame (0, &frame)) || ! frame)
            break;
        if (FAILED (wic->CreateFormatConverter (&converter)) || ! converter)
            break;
        if (FAILED (converter->Initialize (frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                           WICBitmapPaletteTypeCustom)))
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
    if (converter)
        converter->Release ();
    if (frame)
        frame->Release ();
    if (decoder)
        decoder->Release ();
    if (stream)
        stream->Release ();
    if (wic)
        wic->Release ();
    if (coInit)
        CoUninitialize ();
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

class UiGraphics
{
public:
    bool Init ()
    {
        if (FAILED (D2D1CreateFactory (D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof (ID2D1Factory), nullptr,
                                       reinterpret_cast<void**> (&d2d_))) ||
            ! d2d_)
            return false;
        if (FAILED (DWriteCreateFactory (DWRITE_FACTORY_TYPE_SHARED, __uuidof (IDWriteFactory),
                                         reinterpret_cast<IUnknown**> (&dwrite_))) ||
            ! dwrite_)
            return false;
        if (FAILED (CoCreateInstance (CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      __uuidof (IWICImagingFactory), reinterpret_cast<void**> (&wic_))) ||
            ! wic_)
            return false;
        return true;
    }

    void Shutdown ()
    {
        ReleaseTarget ();
        ClearFormats ();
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

    void SetFamily (const std::wstring& family)
    {
        const std::wstring next = family.empty () ? std::wstring (L"Segoe UI") : family;
        if (next != family_)
        {
            family_ = next;
            ClearFormats ();
        }
    }

    void ClearFormats ()
    {
        for (auto& kv : formats_)
            if (kv.second)
                kv.second->Release ();
        formats_.clear ();
    }

    // flags: 1 wrap, 2 ellipsis, 4 alignCenter, 8 valignCenter, 16 alignTrailing, 32 mono
    IDWriteTextFormat* Format (float sizeDip, int weight, int flags)
    {
        const FmtKey key {static_cast<int> (std::lround (sizeDip * 10.f)), weight, flags};
        auto it = formats_.find (key);
        if (it != formats_.end ())
            return it->second;
        if (! dwrite_)
            return nullptr;
        const std::wstring family = (flags & 32) ? std::wstring (L"Consolas") : family_;
        IDWriteTextFormat* fmt = nullptr;
        if (FAILED (dwrite_->CreateTextFormat (family.c_str (), nullptr, static_cast<DWRITE_FONT_WEIGHT> (weight),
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
        if (! dwrite_ || ! fmt || text.empty ())
            return D2D1_SIZE_F {0.f, 0.f};
        if (maxWidth < 1.f)
            maxWidth = 1.f;
        IDWriteTextLayout* layout = nullptr;
        if (FAILED (dwrite_->CreateTextLayout (text.c_str (), static_cast<UINT32> (text.size ()), fmt, maxWidth, 10000.f,
                                               &layout)) ||
            ! layout)
            return D2D1_SIZE_F {0.f, 0.f};
        DWRITE_TEXT_METRICS m {};
        layout->GetMetrics (&m);
        layout->Release ();
        D2D1_SIZE_F s {m.widthIncludingTrailingWhitespace, m.height};
        if (s.width <= 0.f)
            s.width = m.width;
        return s;
    }

    bool EnsureHwndTarget (HWND hwnd, UINT pxW, UINT pxH, UINT dpi)
    {
        if (! d2d_ || ! hwnd || pxW == 0 || pxH == 0)
            return false;
        if (! rt_)
        {
            D2D1_RENDER_TARGET_PROPERTIES props {};
            props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
            props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
            props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
            props.dpiX = static_cast<float> (dpi);
            props.dpiY = static_cast<float> (dpi);
            props.usage = D2D1_RENDER_TARGET_USAGE_NONE;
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
            return true;
        }
        rt_->SetDpi (static_cast<float> (dpi), static_cast<float> (dpi));
        const D2D1_SIZE_U cur = rt_->GetPixelSize ();
        if (cur.width != pxW || cur.height != pxH)
        {
            const D2D1_SIZE_U size {pxW, pxH};
            rt_->Resize (&size);
        }
        return true;
    }

    void ReleaseTarget ()
    {
        if (rt_)
        {
            rt_->Release ();
            rt_ = nullptr;
        }
    }

    ID2D1RenderTarget* Target () const { return rt_; }

private:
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

    ID2D1Factory* d2d_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;
    IWICImagingFactory* wic_ = nullptr;
    ID2D1HwndRenderTarget* rt_ = nullptr;
    std::wstring family_ = L"Segoe UI";
    std::map<FmtKey, IDWriteTextFormat*> formats_;
};

enum class WKind
{
    Stage,
    Progress,
    Result,
    Cover,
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
};

} // namespace

enum Widget
{
    WNone = 0,
    WSettings,
    WParse,
    WClear,
    WCancel,
    WBannerClose,
    WDrop,
    WScrim,
    WSettingsClose,
    WSave,
    WClearCache,
};

struct NativeUi::Impl
{
    HWND hwnd = nullptr;
    HWND parentHwnd = nullptr;
    HWND editLink = nullptr;
    HWND editCookie = nullptr;
    HWND comboQuality = nullptr;
    HWND comboFont = nullptr;
    WNDPROC editLinkProc = nullptr;
    WNDPROC editCookieProc = nullptr;
    WNDPROC comboQualityProc = nullptr;
    WNDPROC comboFontProc = nullptr;
    bool comboExpandedQuality = false;
    bool comboExpandedFont = false;
    HFONT fontUi = nullptr;
    HFONT fontMono = nullptr;
    HBRUSH brushSurface = nullptr;
    HBRUSH brushElevated = nullptr;
    HBRUSH brushSel = nullptr;

    std::function<void (const std::wstring&)> log;
    UiGraphics gfx;
    ID2D1StrokeStyle* dashStyle = nullptr;

    int pxW = 0;
    int pxH = 0;
    UINT dpi = 96;
    float scale = 1.f;
    float W = 760.f;
    float H = 560.f;
    bool initialized = false;
    bool layoutDirty = true;
    bool ready = false;
    bool readyLogged = false;
    bool snapshotDone = false;
    std::wstring snapshotPath;

    Config config;
    std::vector<std::wstring> fonts;
    std::vector<std::wstring> fontNames;  // display names, index 0 = "系统默认"
    std::vector<std::wstring> fontValues; // config values, index 0 = ""
    std::wstring dataDir;
    bool fontsLoaded = false;

    std::wstring footerStatus = L"就绪";
    bool busy = false;
    std::atomic<bool> cancelFlag {false};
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

    bool bannerVisible = false;
    int bannerLevel = 0; // 0 error, 1 warn, 2 info
    std::wstring bannerText;

    bool dragging = false;

    bool settingsOpen = false;
    float drawerAnim = 0.f;
    float drawerTarget = 0.f;
    float drawerFrom = 0.f;
    uint64_t animStart = 0;
    float drawerScroll = 0.f;
    float drawerScrollMax = 0.f;
    bool animating = false;
    std::wstring saveStatus;
    int saveStatusKind = 0; // 0 none, 1 ok, 2 err

    std::wstring coverUrl;
    uint64_t coverToken = 0;
    std::atomic<uint64_t> coverTokenLatest {0};
    std::thread coverThread;
    std::vector<uint32_t> coverPixels;
    int coverW = 0;
    int coverH = 0;
    bool coverFailed = false;
    Com<ID2D1Bitmap> coverBitmap;
    uint64_t bitmapToken = 0;

    int hover = WNone;
    int active = WNone;
    bool trackingMouse = false;

    std::wstring cookieHint;
    std::wstring qualityHint;
    std::wstring fontHint;

    // main layout (DIPs)
    D2D1_RECT_F rBrandIcon {};
    D2D1_RECT_F rSettingsBtn {};
    D2D1_RECT_F rAuthPill {};
    D2D1_RECT_F rLinkBox {};
    D2D1_RECT_F rLinkEdit {};
    D2D1_RECT_F rClearBtn {};
    D2D1_RECT_F rParseBtn {};
    D2D1_RECT_F rStatusStrip {};
    D2D1_RECT_F rProgressTrack {};
    D2D1_RECT_F rCancelBtn {};
    D2D1_RECT_F rBanner {};
    D2D1_RECT_F rBannerIcon {};
    D2D1_RECT_F rBannerText {};
    D2D1_RECT_F rBannerClose {};
    D2D1_RECT_F rEmptyArt {};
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

    // drawer layout (DIPs, base coordinates = fully open, unscrolled)
    float drawerWidth = 342.f;
    D2D1_RECT_F rDrawerHeader {};
    D2D1_RECT_F rDrawerTitle {};
    D2D1_RECT_F rDrawerClose {};
    D2D1_RECT_F rCookieLabel {};
    D2D1_RECT_F rCookieBox {};
    D2D1_RECT_F rCookieEdit {};
    D2D1_RECT_F rCookieHint {};
    D2D1_RECT_F rQualityLabel {};
    D2D1_RECT_F rQualityCombo {};
    D2D1_RECT_F rQualityHint {};
    D2D1_RECT_F rFontLabel {};
    D2D1_RECT_F rFontCombo {};
    D2D1_RECT_F rFontHint {};
    D2D1_RECT_F rDataLabel {};
    D2D1_RECT_F rDataBox {};
    D2D1_RECT_F rSaveBtn {};
    D2D1_RECT_F rClearCacheBtn {};
    D2D1_RECT_F rSaveStatus {};

    explicit Impl (std::function<void (const std::wstring&)> logger) : log (std::move (logger))
    {
        cookieHint = L"用于获取无损 FLAC（需黑胶 VIP）。可粘贴完整 Cookie、MUSIC_U=... 或裸 token。以明文保存在本机 .runtime\\config.json，不会上传。";
        qualityHint = L"无 VIP 时自动降级为 320k MP3；始终保留网易云原格式，不转 WAV。";
        fontHint = L"列表来自系统字体枚举（EnumFontFamiliesExW）。";
    }
    ~Impl () { Destroy (); }

    void Log (const std::wstring& line)
    {
        if (log && ! line.empty ())
            log (line);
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

    void EnsureLayout ()
    {
        if (layoutDirty)
        {
            layoutDirty = false;
            ComputeLayout ();
        }
    }

    void ComputeLayout ()
    {
        W = pxW * 96.f / static_cast<float> (dpi);
        H = pxH * 96.f / static_cast<float> (dpi);
        if (W < 1.f)
            W = 1.f;
        if (H < 1.f)
            H = 1.f;
        const float pad = 16.f;

        const float topH = 48.f;
        const float iconS = 27.f;
        rBrandIcon = {pad, (topH - iconS) / 2.f, pad + iconS, (topH + iconS) / 2.f};
        IDWriteTextFormat* fSettings = gfx.Format (12.f, 400, 4 | 8);
        const float settingsW = gfx.Measure (L"设置", fSettings, 400.f).width + 24.f;
        rSettingsBtn = {W - pad - settingsW, (topH - 30.f) / 2.f, W - pad, (topH + 30.f) / 2.f};
        IDWriteTextFormat* fAuth = gfx.Format (11.f, 400, 0);
        const std::wstring authText = config.cookie.empty () ? L"未登录" : L"已设置登录态";
        const float authW = 6.f + 6.f + gfx.Measure (authText, fAuth, 400.f).width + 20.f;
        rAuthPill = {rSettingsBtn.left - 8.f - authW, (topH - 26.f) / 2.f, rSettingsBtn.left - 8.f, (topH + 26.f) / 2.f};

        const float searchTop = topH + 14.f;
        const float rowH = 36.f;
        IDWriteTextFormat* fPrimary = gfx.Format (13.f, 700, 4 | 8);
        float parseW = gfx.Measure (L"解析", fPrimary, 200.f).width + 36.f;
        if (parseW < 64.f)
            parseW = 64.f;
        rParseBtn = {W - pad - parseW, searchTop, W - pad, searchTop + rowH};
        rLinkBox = {pad, searchTop, rParseBtn.left - 10.f, searchTop + rowH};
        if (rLinkBox.right - rLinkBox.left < 80.f)
            rLinkBox.right = rLinkBox.left + 80.f;
        rLinkEdit = {rLinkBox.left + 12.f, rLinkBox.top + 3.f, rLinkBox.right - 36.f, rLinkBox.bottom - 3.f};
        rClearBtn = {rLinkBox.right - 30.f, searchTop + (rowH - 24.f) / 2.f, rLinkBox.right - 6.f,
                     searchTop + (rowH + 24.f) / 2.f};
        float y = searchTop + rowH + 10.f;

        if (busy)
        {
            const float stripH = 52.f;
            rStatusStrip = {pad, y, W - pad, y + stripH};
            IDWriteTextFormat* fCancel = gfx.Format (11.f, 400, 4 | 8);
            float cancelW = gfx.Measure (L"取消中…", fCancel, 200.f).width + 20.f;
            if (cancelW < 48.f)
                cancelW = 48.f;
            rCancelBtn = {rStatusStrip.right - 12.f - cancelW, rStatusStrip.top + (stripH - 26.f) / 2.f,
                          rStatusStrip.right - 12.f, rStatusStrip.top + (stripH + 26.f) / 2.f};
            rProgressTrack = {rStatusStrip.left + 12.f, rStatusStrip.top + 34.f, rCancelBtn.left - 12.f,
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
            float textW = W - pad * 2.f - 12.f * 2.f - 18.f - 9.f - 24.f - 8.f;
            if (textW < 80.f)
                textW = 80.f;
            const float textH = bannerText.empty () ? 17.f : gfx.Measure (bannerText, fBanner, textW).height;
            float bannerH = textH + 18.f;
            if (bannerH < 38.f)
                bannerH = 38.f;
            if (bannerH > 150.f)
                bannerH = 150.f;
            rBanner = {pad, y, W - pad, y + bannerH};
            rBannerIcon = {rBanner.left + 12.f, rBanner.top + 10.f, rBanner.left + 30.f, rBanner.top + 28.f};
            rBannerText = {rBannerIcon.right + 9.f, rBanner.top + 9.f, rBanner.right - 12.f - 24.f - 8.f,
                           rBanner.bottom - 9.f};
            rBannerClose = {rBanner.right - 12.f - 20.f, rBanner.top + 9.f, rBanner.right - 12.f, rBanner.top + 29.f};
            y += bannerH + 10.f;
        }
        else
        {
            rBanner = D2D1_RECT_F {};
            rBannerIcon = D2D1_RECT_F {};
            rBannerText = D2D1_RECT_F {};
            rBannerClose = D2D1_RECT_F {};
        }

        const float footerH = 26.f;
        rFooter = {0.f, H - footerH, W, H};
        rFooterStatus = {pad, rFooter.top, W * 0.54f, rFooter.bottom};
        rFooterDir = {W * 0.54f, rFooter.top, W - pad, rFooter.bottom};
        const float contentBottom = H - footerH - 10.f;
        const float contentTop = y;
        float avail = contentBottom - contentTop;
        if (avail < 72.f)
            avail = 72.f;

        if (hasTrack)
        {
            IDWriteTextFormat* fTitle = gfx.Format (17.f, 700, 1 | 2);
            const float infoX = pad + 14.f + 108.f + 14.f;
            const float infoW = std::max (120.f, (W - pad - 14.f) - infoX);
            const std::wstring titleText = trTitle.empty () ? L"未知曲目" : trTitle;
            const D2D1_SIZE_F tm = gfx.Measure (titleText, fTitle, infoW);
            float titleH = tm.height;
            if (titleH > 46.f)
                titleH = 46.f;
            if (titleH < 20.f)
                titleH = 20.f;
            float cardH = 108.f + 28.f;
            const float infoH = titleH + 4.f + 19.f + 2.f + 16.f + 4.f + 19.f +
                                (trQualityNote.empty () ? 0.f : 4.f + 34.f);
            if (infoH + 28.f > cardH)
                cardH = infoH + 28.f;
            if (cardH > avail - 90.f && avail - 90.f > 120.f)
                cardH = avail - 90.f;
            if (cardH < 110.f)
                cardH = 110.f;
            rCard = {pad, contentTop, W - pad, contentTop + cardH};
            rCover = {rCard.left + 14.f, rCard.top + 14.f, rCard.left + 14.f + 108.f, rCard.top + 14.f + 108.f};
            rTitle = {infoX, rCard.top + 14.f, W - pad - 14.f, rCard.top + 14.f + titleH};
            rArtists = {infoX, rTitle.bottom + 4.f, W - pad - 14.f, rTitle.bottom + 4.f + 19.f};
            rAlbum = {infoX, rArtists.bottom + 2.f, W - pad - 14.f, rArtists.bottom + 2.f + 16.f};
            rMeta = {infoX, rAlbum.bottom + 4.f, W - pad - 14.f, rAlbum.bottom + 4.f + 19.f};
            const float noteTop = rMeta.bottom + 4.f;
            const float noteBottom = rCard.bottom - 14.f;
            rNote = {infoX, noteTop, W - pad - 14.f, std::max (noteTop + 16.f, noteBottom)};
            rDropZone = {pad, rCard.bottom + 10.f, W - pad, contentBottom};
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
            const float half = std::max (80.f, (avail - 10.f) / 2.f);
            const float artTop = contentTop + std::max (6.f, (half - 46.f - 8.f - 19.f - 6.f - 40.f) / 2.f);
            rEmptyArt = {(W - 46.f) / 2.f, artTop, (W + 46.f) / 2.f, artTop + 46.f};
            rEmptyTitle = {pad, rEmptyArt.bottom + 8.f, W - pad, rEmptyArt.bottom + 8.f + 19.f};
            rEmptySub = {W / 2.f - 200.f, rEmptyTitle.bottom + 6.f, W / 2.f + 200.f, rEmptyTitle.bottom + 6.f + 40.f};
            if (rEmptySub.left < pad)
                rEmptySub.left = pad;
            if (rEmptySub.right > W - pad)
                rEmptySub.right = W - pad;
            rDropZone = {pad, contentTop + half + 10.f, W - pad, contentBottom};
        }
        if (rDropZone.bottom < rDropZone.top + 60.f)
            rDropZone.bottom = rDropZone.top + 60.f;

        // drawer (fully open base coordinates)
        drawerWidth = std::min (342.f, W * 0.88f);
        const float dx = W - drawerWidth;
        rDrawerHeader = {dx, 0.f, W, 46.f};
        rDrawerTitle = {dx + 16.f, 0.f, W - 80.f, 46.f};
        IDWriteTextFormat* fClose = gfx.Format (11.f, 400, 4 | 8);
        const float closeW = gfx.Measure (L"关闭", fClose, 100.f).width + 20.f;
        rDrawerClose = {W - 16.f - closeW, (46.f - 26.f) / 2.f, W - 16.f, (46.f + 26.f) / 2.f};

        IDWriteTextFormat* fHint = gfx.Format (10.5f, 400, 1);
        IDWriteTextFormat* fMono = gfx.Format (10.5f, 400, 1 | 32);
        const float bx = dx + 16.f;
        const float bw = drawerWidth - 32.f;
        const float labelH = 16.f;
        float by = 46.f + 14.f;

        rCookieLabel = {bx, by, bx + bw, by + labelH};
        by += labelH + 6.f;
        rCookieBox = {bx, by, bx + bw, by + 84.f};
        rCookieEdit = {bx + 10.f, by + 8.f, bx + bw - 10.f, by + 84.f - 8.f};
        by += 84.f + 6.f;
        const float ch = gfx.Measure (cookieHint, fHint, bw).height;
        rCookieHint = {bx, by, bx + bw, by + ch};
        by += ch + 14.f;

        rQualityLabel = {bx, by, bx + bw, by + labelH};
        by += labelH + 6.f;
        rQualityCombo = {bx, by, bx + bw, by + 34.f};
        by += 34.f + 6.f;
        const float qh = gfx.Measure (qualityHint, fHint, bw).height;
        rQualityHint = {bx, by, bx + bw, by + qh};
        by += qh + 14.f;

        rFontLabel = {bx, by, bx + bw, by + labelH};
        by += labelH + 6.f;
        rFontCombo = {bx, by, bx + bw, by + 34.f};
        by += 34.f + 6.f;
        const float fh = gfx.Measure (fontHint, fHint, bw).height;
        rFontHint = {bx, by, bx + bw, by + fh};
        by += fh + 14.f;

        rDataLabel = {bx, by, bx + bw, by + labelH};
        by += labelH + 6.f;
        const float dataH = std::max (30.f, gfx.Measure (dataDir, fMono, bw - 18.f).height + 14.f);
        rDataBox = {bx, by, bx + bw, by + dataH};
        by += dataH + 14.f;

        rSaveBtn = {bx, by, bx + (bw - 10.f) * 0.56f, by + 34.f};
        rClearCacheBtn = {rSaveBtn.right + 10.f, by, bx + bw, by + 34.f};
        by += 34.f + 10.f;
        float saveH = 16.f;
        if (! saveStatus.empty ())
            saveH = std::max (16.f, gfx.Measure (saveStatus, gfx.Format (11.f, 400, 1), bw).height);
        rSaveStatus = {bx, by, bx + bw, by + saveH};
        by += saveH + 18.f;
        drawerScrollMax = std::max (0.f, by - H);
        if (drawerScroll > drawerScrollMax)
            drawerScroll = drawerScrollMax;
        if (drawerScroll < 0.f)
            drawerScroll = 0.f;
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
        SetWindowPos (ctl, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    HFONT MakeFont (const std::wstring& family, float sizeDip, bool bold)
    {
        LOGFONTW lf {};
        lf.lfHeight = -MulDiv (static_cast<int> (std::lround (sizeDip)), static_cast<int> (dpi), 96);
        if (lf.lfHeight == 0)
            lf.lfHeight = -12;
        lf.lfWeight = bold ? FW_SEMIBOLD : FW_NORMAL;
        lf.lfCharSet = DEFAULT_CHARSET;
        lf.lfQuality = CLEARTYPE_QUALITY;
        wcsncpy (lf.lfFaceName, family.c_str (), LF_FACESIZE - 1);
        return CreateFontIndirectW (&lf);
    }

    void ApplyFonts ()
    {
        const std::wstring family = config.font.empty () ? std::wstring (L"Segoe UI") : config.font;
        if (fontUi)
            DeleteObject (fontUi);
        if (fontMono)
            DeleteObject (fontMono);
        fontUi = MakeFont (family, 13.f, false);
        fontMono = MakeFont (L"Consolas", 11.f, false);
        if (editLink)
            SendMessageW (editLink, WM_SETFONT, reinterpret_cast<WPARAM> (fontUi), TRUE);
        if (editCookie)
            SendMessageW (editCookie, WM_SETFONT, reinterpret_cast<WPARAM> (fontUi), TRUE);
        if (comboQuality)
            SendMessageW (comboQuality, WM_SETFONT, reinterpret_cast<WPARAM> (fontUi), TRUE);
        if (comboFont)
            SendMessageW (comboFont, WM_SETFONT, reinterpret_cast<WPARAM> (fontUi), TRUE);
        gfx.SetFamily (config.font);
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
        if (comboFont)
        {
            int sel = 0;
            for (size_t i = 0; i < fontValues.size (); ++i)
            {
                if (fontValues[i] == config.font)
                {
                    sel = static_cast<int> (i);
                    break;
                }
            }
            SendMessageW (comboFont, CB_SETCURSEL, static_cast<WPARAM> (sel), 0);
        }
    }

    void LoadFonts ()
    {
        if (fontsLoaded)
            return;
        fontsLoaded = true;
        fonts = Fonts::List ();
        fontValues.clear ();
        fontNames.clear ();
        fontValues.push_back (L"");
        fontNames.push_back (L"系统默认");
        for (const auto& f : fonts)
        {
            fontValues.push_back (f);
            fontNames.push_back (f);
        }
        if (! config.font.empty ())
        {
            bool found = false;
            for (const auto& v : fontValues)
                if (v == config.font)
                    found = true;
            if (! found)
            {
                fontValues.push_back (config.font);
                fontNames.push_back (config.font);
            }
        }
        if (comboFont)
        {
            SendMessageW (comboFont, CB_RESETCONTENT, 0, 0);
            for (const auto& name : fontNames)
                SendMessageW (comboFont, CB_ADDSTRING, 0, reinterpret_cast<LPARAM> (name.c_str ()));
        }
        PopulateCombos ();
        Log (L"event=fonts count=" + std::to_wstring (fonts.size ()));
    }

    void UpdateChildren ()
    {
        if (! hwnd || ! initialized)
            return;
        EnsureLayout ();
        const bool covered = drawerAnim > 0.02f;
        if (editLink)
        {
            if (covered)
                ShowWindow (editLink, SW_HIDE);
            else
            {
                MoveDip (editLink, rLinkEdit);
                ShowWindow (editLink, SW_SHOW);
            }
        }
        const float deltaX = drawerWidth * (1.f - drawerAnim);
        const bool showDrawer = drawerAnim > 0.35f;
        auto place = [&] (HWND ctl, const D2D1_RECT_F& base, bool expanded)
        {
            if (! ctl)
                return;
            D2D1_RECT_F r = base;
            r.left += deltaX;
            r.right += deltaX;
            r.top -= drawerScroll;
            r.bottom -= drawerScroll;
            const bool visible = showDrawer && r.bottom > rDrawerHeader.bottom + 1.f && r.top < H - 1.f;
            if (! visible)
            {
                ShowWindow (ctl, SW_HIDE);
                return;
            }
            int hOverride = -1;
            if (expanded)
                hOverride = static_cast<int> (std::lround ((r.bottom - r.top) * scale)) +
                            static_cast<int> (std::lround (280.f * scale));
            MoveDip (ctl, r, hOverride);
            ShowWindow (ctl, SW_SHOW);
        };
        place (editCookie, rCookieEdit, false);
        place (comboQuality, rQualityCombo, comboExpandedQuality);
        place (comboFont, rFontCombo, comboExpandedFont);
    }

    void ExpandCombo (HWND ctl)
    {
        if (! ctl || ! hwnd)
            return;
        bool* flag = nullptr;
        if (ctl == comboQuality)
            flag = &comboExpandedQuality;
        else if (ctl == comboFont)
            flag = &comboExpandedFont;
        if (! flag || *flag)
            return;
        *flag = true;
        RECT rc {};
        GetWindowRect (ctl, &rc);
        const int w = rc.right - rc.left;
        const int closedH = static_cast<int> (std::lround (34.f * scale));
        SetWindowPos (ctl, nullptr, 0, 0, w, closedH + static_cast<int> (std::lround (280.f * scale)),
                      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void CollapseCombo (HWND ctl)
    {
        if (! ctl || ! hwnd)
            return;
        bool* flag = nullptr;
        if (ctl == comboQuality)
            flag = &comboExpandedQuality;
        else if (ctl == comboFont)
            flag = &comboExpandedFont;
        if (! flag || ! *flag)
            return;
        *flag = false;
        RECT rc {};
        GetWindowRect (ctl, &rc);
        const int w = rc.right - rc.left;
        const int closedH = static_cast<int> (std::lround (34.f * scale));
        SetWindowPos (ctl, nullptr, 0, 0, w, closedH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    bool CreateControls ()
    {
        const HINSTANCE inst = reinterpret_cast<HINSTANCE> (ModuleForCode (reinterpret_cast<const void*> (&kPropName)));
        editLink = CreateWindowExW (0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_LEFT,
                                    0, 0, 10, 10, hwnd, reinterpret_cast<HMENU> (static_cast<INT_PTR> (kIdLink)), inst,
                                    nullptr);
        editCookie = CreateWindowExW (0, L"EDIT", L"",
                                      WS_CHILD | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_LEFT |
                                          WS_VSCROLL,
                                      0, 0, 10, 10, hwnd, reinterpret_cast<HMENU> (static_cast<INT_PTR> (kIdCookie)), inst,
                                      nullptr);
        comboQuality = CreateWindowExW (0, L"COMBOBOX", L"",
                                        WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS | CBS_DROPDOWNLIST |
                                            CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
                                        0, 0, 100, 200, hwnd, reinterpret_cast<HMENU> (static_cast<INT_PTR> (kIdQuality)),
                                        inst, nullptr);
        comboFont = CreateWindowExW (0, L"COMBOBOX", L"",
                                     WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED |
                                         CBS_HASSTRINGS,
                                     0, 0, 100, 200, hwnd, reinterpret_cast<HMENU> (static_cast<INT_PTR> (kIdFont)), inst,
                                     nullptr);
        if (! editLink || ! editCookie || ! comboQuality || ! comboFont)
            return false;
        SendMessageW (editCookie, EM_SETLIMITTEXT, 8192, 0);
        SendMessageW (editLink, kEmSetCueBanner, TRUE, reinterpret_cast<LPARAM> (L"粘贴网易云音乐分享链接或整段分享文案"));
        const wchar_t* qualityItems[] = {L"无损 FLAC（优先，需黑胶 VIP）", L"320k MP3", L"128k MP3"};
        SendMessageW (comboQuality, kCbSetMinVisible, 9, 0);
        for (const wchar_t* item : qualityItems)
            SendMessageW (comboQuality, CB_ADDSTRING, 0, reinterpret_cast<LPARAM> (item));
        SendMessageW (comboFont, kCbSetMinVisible, 9, 0);
        const int closedSel = static_cast<int> (std::lround (32.f * scale));
        const int itemH = static_cast<int> (std::lround (26.f * scale));
        SendMessageW (comboQuality, CB_SETITEMHEIGHT, static_cast<WPARAM> (-1), closedSel);
        SendMessageW (comboQuality, CB_SETITEMHEIGHT, 0, itemH);
        SendMessageW (comboFont, CB_SETITEMHEIGHT, static_cast<WPARAM> (-1), closedSel);
        SendMessageW (comboFont, CB_SETITEMHEIGHT, 0, itemH);

        editLinkProc = reinterpret_cast<WNDPROC> (
            SetWindowLongPtrW (editLink, GWLP_WNDPROC, reinterpret_cast<LONG_PTR> (&Impl::SubclassProc)));
        editCookieProc = reinterpret_cast<WNDPROC> (
            SetWindowLongPtrW (editCookie, GWLP_WNDPROC, reinterpret_cast<LONG_PTR> (&Impl::SubclassProc)));
        comboQualityProc = reinterpret_cast<WNDPROC> (
            SetWindowLongPtrW (comboQuality, GWLP_WNDPROC, reinterpret_cast<LONG_PTR> (&Impl::SubclassProc)));
        comboFontProc = reinterpret_cast<WNDPROC> (
            SetWindowLongPtrW (comboFont, GWLP_WNDPROC, reinterpret_cast<LONG_PTR> (&Impl::SubclassProc)));
        SetPropW (editLink, kPropName, this);
        SetPropW (editCookie, kPropName, this);
        SetPropW (comboQuality, kPropName, this);
        SetPropW (comboFont, kPropName, this);
        return true;
    }

    int HitTest (float x, float y) const
    {
        if (drawerAnim > 0.02f)
        {
            const float dx = W - drawerWidth * drawerAnim;
            if (x < dx)
                return WScrim;
            if (InRect(D2D1_RECT_F{dx, 0.f, dx + drawerWidth, 46.f}, x, y))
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
            if (InRect (drawerRect (rSaveBtn), x, y))
                return WSave;
            if (InRect (drawerRect (rClearCacheBtn), x, y))
                return WClearCache;
            return WNone;
        }
        if (InRect (rSettingsBtn, x, y))
            return WSettings;
        if (InRect (rParseBtn, x, y) && ! busy)
            return WParse;
        if (InRect (rClearBtn, x, y) && LinkHasText ())
            return WClear;
        if (busy && InRect (rCancelBtn, x, y) && ! cancelPending)
            return WCancel;
        if (bannerVisible && InRect (rBannerClose, x, y))
            return WBannerClose;
        if (hasTrack && ! trFilePath.empty () && ! dragging && InRect (rDropZone, x, y))
            return WDrop;
        return WNone;
    }

    int CursorFor (float x, float y) const
    {
        const int w = HitTest (x, y);
        return w == WNone ? 0 : 1;
    }

    static LRESULT CALLBACK SubclassProc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK WndProc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    bool Create (HWND parent, int widthPx, int heightPx);
    void Destroy ();
    void Resize (int widthPx, int heightPx);
    void Focus ();

    void HandleEscape ();
    void ShowBanner (int level, const std::wstring& text);
    void HideBanner ();

    void StartResolve ();
    void OnFetchStage (const std::wstring& stageName);
    void OnFetchProgress (uint64_t gotBytes, uint64_t totalBytes);
    void OnFetchResult (Fetch::Result&& result);
    void StartCover ();
    void OnWorker (WorkerMsg* msg);

    void OpenSettings ();
    void CloseSettings ();
    void StartDrawerAnim (float target);
    void SaveSettingsAction ();
    void ClearCacheAction ();

    void StartDrag ();
    void UpdateHover (float x, float y);
    void OnLButtonDown (float x, float y);
    void OnLButtonUp (float x, float y);
    void OnMouseMove (float x, float y);
    void OnMouseLeave ();
    void OnMouseWheel (int delta);
    void OnCommand (int id, int code, HWND ctl);
    LRESULT OnCtlColor (HDC hdc, HWND ctl, bool listBox);
    void OnDrawItem (const DRAWITEMSTRUCT* dis);
    void OnMeasureItem (MEASUREITEMSTRUCT* mis);
    void OnTimer (UINT_PTR id);
    void OnPaint ();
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
    brushSurface = CreateSolidBrush (RGB (0x0D, 0x0B, 0x14));
    brushElevated = CreateSolidBrush (RGB (0x17, 0x13, 0x24));
    brushSel = CreateSolidBrush (RGB (0x24, 0x1E, 0x3A));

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
    scale = dpi / 96.f;

    if (! CreateControls ())
    {
        Log (L"event=native-error controls-failed");
        return false;
    }
    LoadFonts ();
    ApplyFonts ();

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
    Log (L"event=native-create size=" + std::to_wstring (widthPx) + L"x" + std::to_wstring (heightPx) +
         L" dpi=" + std::to_wstring (dpi) + L" hwnd=" +
         std::to_wstring (reinterpret_cast<uintptr_t> (hwnd) & 0xFFFFFFFFu));
    Log (L"event=layout width=" + std::to_wstring (static_cast<int> (std::lround (W))) + L" height=" +
         std::to_wstring (static_cast<int> (std::lround (H))) + L" px=" + std::to_wstring (widthPx) + L"x" +
         std::to_wstring (heightPx) + L" dpi=" + std::to_wstring (dpi));
    Log (L"event=controls edit=2 combo=2");
    InvalidateRect (hwnd, nullptr, FALSE);
    return true;
}

void NativeUi::Impl::Destroy ()
{
    cancelFlag = true;
    if (worker.joinable ())
        worker.join ();
    if (coverThread.joinable ())
        coverThread.join ();
    if (hwnd)
    {
        KillTimer (hwnd, kTimerDrawer);
        KillTimer (hwnd, kTimerProgress);
        KillTimer (hwnd, kTimerSync);
        MSG msg;
        while (PeekMessageW (&msg, hwnd, kMsgWorker, kMsgWorker, PM_REMOVE))
            delete reinterpret_cast<WorkerMsg*> (msg.lParam);
        HWND old = hwnd;
        hwnd = nullptr;
        DestroyWindow (old);
    }
    initialized = false;
    editLink = nullptr;
    editCookie = nullptr;
    comboQuality = nullptr;
    comboFont = nullptr;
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
    if (brushSurface)
    {
        DeleteObject (brushSurface);
        brushSurface = nullptr;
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
    gfx.Shutdown ();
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
    cancelFlag = false;
    workerDone = false;
    footerStatus = L"解析中…";
    if (worker.joinable ())
        worker.join ();
    const Config cfg = config;
    Log (L"event=resolve-start");
    if (hwnd)
        SetTimer (hwnd, kTimerProgress, 33, nullptr);
    worker = std::thread ([this, text, cfg] () {
        int lastPercent = -2;
        Fetch::Callbacks cb;
        cb.cancel = &cancelFlag;
        cb.onStage = [this] (const std::wstring& stageName) {
            WorkerMsg* m = new WorkerMsg ();
            m->kind = WKind::Stage;
            m->stage = stageName;
            if (! PostMessageW (hwnd, kMsgWorker, 0, reinterpret_cast<LPARAM> (m)))
                delete m;
        };
        cb.onProgress = [this, lastPercent] (uint64_t g, uint64_t t) mutable {
            const int pct = t > 0 ? static_cast<int> ((g * 100) / t) : -1;
            if (pct == lastPercent)
                return;
            lastPercent = pct;
            WorkerMsg* m = new WorkerMsg ();
            m->kind = WKind::Progress;
            m->got = g;
            m->total = t;
            if (! PostMessageW (hwnd, kMsgWorker, 0, reinterpret_cast<LPARAM> (m)))
                delete m;
        };
        Fetch::Result result = Fetch::Run (text, cfg, cb);
        WorkerMsg* m = new WorkerMsg ();
        m->kind = WKind::Result;
        m->result = std::move (result);
        if (! PostMessageW (hwnd, kMsgWorker, 0, reinterpret_cast<LPARAM> (m)))
            delete m;
        workerDone = true;
    });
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
    cancelPending = false;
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

void NativeUi::Impl::OnFetchResult (Fetch::Result&& r)
{
    busy = false;
    cancelPending = false;
    indeterminate = false;
    if (hwnd)
        KillTimer (hwnd, kTimerProgress);
    if (worker.joinable ())
        worker.join ();
    Log (std::wstring (L"event=fetchResult ok=") + (r.ok ? L"1" : L"0"));
    if (r.ok)
    {
        HideBanner ();
        hasTrack = true;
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
        StartCover ();
        InvalidateUi ();
        return;
    }
    const std::wstring kind = r.errorKind.empty () ? std::wstring (L"api") : r.errorKind;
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
    }
    else if (kind == L"busy")
    {
        ShowBanner (1, text.empty () ? L"已有任务正在进行，请稍候" : text);
        footerStatus = L"任务进行中";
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
    if (coverThread.joinable ())
        coverThread.join ();
    if (coverUrl.empty ())
        return;
    const std::wstring url = coverUrl;
    coverThread = std::thread ([this, url, token] () {
        std::vector<uint32_t> pixels;
        int w = 0, h = 0;
        bool ok = false;
        Http::Result res = Http::Get (url, L"", 8u * 1024u * 1024u, true);
        if (res.ok && ! res.body.empty ())
            ok = DecodeImageBytes (res.body, pixels, w, h);
        if (coverTokenLatest.load () != token)
            return;
        WorkerMsg* m = new WorkerMsg ();
        m->kind = WKind::Cover;
        m->token = token;
        m->coverOk = ok;
        m->coverW = w;
        m->coverH = h;
        m->pixels = std::move (pixels);
        if (! PostMessageW (hwnd, kMsgWorker, 0, reinterpret_cast<LPARAM> (m)))
            delete m;
    });
}

void NativeUi::Impl::OnWorker (WorkerMsg* msg)
{
    if (! msg)
        return;
    switch (msg->kind)
    {
    case WKind::Stage:
        OnFetchStage (msg->stage);
        break;
    case WKind::Progress:
        OnFetchProgress (msg->got, msg->total);
        break;
    case WKind::Result:
    {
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
            }
            else
            {
                coverFailed = true;
            }
            if (hwnd)
                InvalidateRect (hwnd, nullptr, FALSE);
        }
        break;
    }
    delete msg;
}

void NativeUi::Impl::OpenSettings ()
{
    if (settingsOpen)
        return;
    settingsOpen = true;
    if (editCookie)
        SetWindowTextW (editCookie, config.cookie.c_str ());
    PopulateCombos ();
    saveStatus.clear ();
    saveStatusKind = 0;
    drawerScroll = 0.f;
    drawerAnim = 0.f;
    StartDrawerAnim (1.f);
    Log (L"event=open-settings");
    InvalidateUi ();
}

void NativeUi::Impl::CloseSettings ()
{
    if (! settingsOpen)
        return;
    settingsOpen = false;
    StartDrawerAnim (0.f);
    Log (L"event=close-settings");
    InvalidateUi ();
}

void NativeUi::Impl::StartDrawerAnim (float target)
{
    if (! hwnd)
        return;
    drawerTarget = target;
    drawerFrom = drawerAnim;
    animStart = GetTickCount64 ();
    animating = true;
    SetTimer (hwnd, kTimerDrawer, 15, nullptr);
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
    std::wstring font;
    if (comboFont)
    {
        const int sel = static_cast<int> (SendMessageW (comboFont, CB_GETCURSEL, 0, 0));
        if (sel > 0 && static_cast<size_t> (sel) < fontValues.size ())
            font = fontValues[static_cast<size_t> (sel)];
    }
    Config next = config;
    next.cookie = cookieText;
    next.quality = quality;
    next.font = font;
    std::wstring err;
    if (! next.Save (&err))
    {
        saveStatus = err.empty () ? L"保存失败" : err;
        saveStatusKind = 2;
        InvalidateUi ();
        return;
    }
    config = next;
    if (editCookie)
        SetWindowTextW (editCookie, config.cookie.c_str ());
    ApplyFonts ();
    PopulateCombos ();
    saveStatus = L"已保存 · 音质 " + QualitySettingLabel (config.quality);
    saveStatusKind = 1;
    Log (L"event=saveSettings ok=1 quality=" + config.quality + L" font=" + config.font +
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
    const int removed = Runtime::ClearCache ();
    saveStatus = L"已清理缓存：删除 " + std::to_wstring (removed) + L" 个文件";
    saveStatusKind = 1;
    Log (L"event=clearCache removed=" + std::to_wstring (removed));
    if (hasTrack)
    {
        trFilePath.clear ();
        trCached = false;
        trDowngraded = false;
        trFileSize = 0;
        trUrlSize = 0;
        trQualityNote = L"缓存已清空，如需继续拖拽请重新解析该曲目";
        footerStatus = L"缓存已清理，请重新解析";
    }
    InvalidateUi ();
}

void NativeUi::Impl::StartDrag ()
{
    if (! hasTrack || trFilePath.empty () || dragging)
        return;
    std::error_code ec;
    const Path path (trFilePath);
    if (! std::filesystem::exists (path, ec) || ! std::filesystem::is_regular_file (path, ec))
    {
        Log (L"event=drag-rejected reason=missing");
        ShowBanner (0, L"音频文件不存在，请先解析并下载曲目");
        footerStatus = L"拖拽失败";
        InvalidateUi ();
        return;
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
        return;
    }
    const std::wstring finalPath = filePath.wstring ();
    dragging = true;
    footerStatus = L"拖拽中… 将文件拖到 FL Studio 轨道或播放列表";
    InvalidateUi ();
    if (hwnd)
        RedrawWindow (hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    Log (L"event=drag-start file=" + BaseName (finalPath));
    const HRESULT oleHr = OleInitialize (nullptr);
    DWORD effect = 0;
    const HRESULT hr = Drag::DoDragFiles ({finalPath}, &effect);
    if (SUCCEEDED (oleHr))
        OleUninitialize ();
    Log (L"event=drag-end hr=0x" + Hex32 (static_cast<unsigned long> (hr)) + L" effect=" + std::to_wstring (effect));
    dragging = false;
    if (hr == DRAGDROP_S_DROP)
        footerStatus = std::wstring (L"已拖出音频文件") + (effect == DROPEFFECT_COPY ? L" · 复制到目标" : L"");
    else
        footerStatus = L"拖拽已取消";
    InvalidateUi ();
}

void NativeUi::Impl::UpdateHover (float x, float y)
{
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
            CloseSettings ();
            return;
        }
        if (w == WSettingsClose || w == WSave || w == WClearCache)
        {
            active = w;
            SetCapture (hwnd);
            InvalidateRect (hwnd, nullptr, FALSE);
        }
        return;
    }
    if (w == WDrop)
    {
        StartDrag ();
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
    if (GetCapture () == hwnd)
        ReleaseCapture ();
    if (a == WNone)
        return;
    const int w = HitTest (x, y);
    if (w != a)
    {
        InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
    switch (a)
    {
    case WSettings:
        OpenSettings ();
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
        if (busy && ! cancelPending)
        {
            cancelFlag = true;
            cancelPending = true;
            InvalidateUi ();
        }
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
    UpdateHover (x, y);
}

void NativeUi::Impl::OnMouseLeave ()
{
    trackingMouse = false;
    if (hover != WNone)
    {
        hover = WNone;
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
    }
}

void NativeUi::Impl::OnMouseWheel (int delta)
{
    if (drawerAnim <= 0.5f || ! hwnd)
        return;
    EnsureLayout ();
    const float steps = static_cast<float> (delta) / static_cast<float> (WHEEL_DELTA);
    drawerScroll -= steps * 48.f;
    if (drawerScroll < 0.f)
        drawerScroll = 0.f;
    if (drawerScroll > drawerScrollMax)
        drawerScroll = drawerScrollMax;
    UpdateChildren ();
    InvalidateRect (hwnd, nullptr, FALSE);
}

void NativeUi::Impl::OnCommand (int id, int code, HWND ctl)
{
    (void) ctl;
    if (id == kIdLink && code == EN_CHANGE)
    {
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
    if ((id == kIdQuality || id == kIdFont) && code == CBN_SELCHANGE)
    {
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
        return;
    }
    if ((id == kIdQuality || id == kIdFont) && code == CBN_CLOSEUP)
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
        SetTextColor (hdc, RGB (0xF4, 0xF2, 0xFF));
        SetBkColor (hdc, RGB (0x17, 0x13, 0x24));
        return reinterpret_cast<LRESULT> (brushElevated);
    }
    SetTextColor (hdc, RGB (0xF4, 0xF2, 0xFF));
    if (ctl == editCookie)
    {
        SetBkColor (hdc, RGB (0x17, 0x13, 0x24));
        return reinterpret_cast<LRESULT> (brushElevated);
    }
    SetBkColor (hdc, RGB (0x0D, 0x0B, 0x14));
    return reinterpret_cast<LRESULT> (brushSurface);
}

void NativeUi::Impl::OnDrawItem (const DRAWITEMSTRUCT* dis)
{
    if (! dis || ! dis->hwndItem)
        return;
    if (dis->hwndItem != comboQuality && dis->hwndItem != comboFont)
        return;
    HDC hdc = dis->hDC;
    const bool isSelField = dis->itemID == static_cast<UINT> (-1);
    const bool selected = (dis->itemState & ODS_SELECTED) != 0;
    std::wstring text;
    wchar_t buf[512] {};
    if (isSelField)
    {
        const int cur = static_cast<int> (SendMessageW (dis->hwndItem, CB_GETCURSEL, 0, 0));
        if (cur >= 0)
        {
            const int n = static_cast<int> (SendMessageW (dis->hwndItem, CB_GETLBTEXT, static_cast<WPARAM> (cur),
                                                          reinterpret_cast<LPARAM> (buf)));
            if (n > 0)
                text.assign (buf, static_cast<size_t> (n));
        }
    }
    else
    {
        const int n = static_cast<int> (SendMessageW (dis->hwndItem, CB_GETLBTEXT, dis->itemID,
                                                      reinterpret_cast<LPARAM> (buf)));
        if (n > 0)
            text.assign (buf, static_cast<size_t> (n));
    }
    HBRUSH bg = (selected && ! isSelField) ? brushSel : brushElevated;
    FillRect (hdc, &dis->rcItem, bg);
    SetBkMode (hdc, TRANSPARENT);
    if (isSelField)
        SetTextColor (hdc, RGB (0xF4, 0xF2, 0xFF));
    else
        SetTextColor (hdc, selected ? RGB (0xF4, 0xF2, 0xFF) : RGB (0xB8, 0xB3, 0xCC));
    HGDIOBJ oldFont = nullptr;
    if (fontUi)
        oldFont = SelectObject (hdc, fontUi);
    RECT r = dis->rcItem;
    r.left += static_cast<int> (std::lround (10.f * scale));
    r.right -= static_cast<int> (std::lround (26.f * scale));
    if (r.right < r.left + 8)
        r.right = r.left + 8;
    DrawTextW (hdc, text.c_str (), static_cast<int> (text.size ()), &r,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (isSelField)
    {
        const int cx = dis->rcItem.right - static_cast<int> (std::lround (15.f * scale));
        const int cy = (dis->rcItem.top + dis->rcItem.bottom) / 2;
        const int s = static_cast<int> (std::lround (4.f * scale));
        HPEN pen = CreatePen (PS_SOLID, static_cast<int> (std::max (1.f, 1.3f * scale)), RGB (0xB8, 0xB3, 0xCC));
        HGDIOBJ oldPen = SelectObject (hdc, pen);
        MoveToEx (hdc, cx - s, cy - s / 2, nullptr);
        LineTo (hdc, cx, cy + s);
        LineTo (hdc, cx + s, cy - s / 2);
        SelectObject (hdc, oldPen);
        DeleteObject (pen);
    }
    if (oldFont)
        SelectObject (hdc, oldFont);
}

void NativeUi::Impl::OnMeasureItem (MEASUREITEMSTRUCT* mis)
{
    if (! mis)
        return;
    if (mis->CtlType == ODT_COMBOBOX || mis->CtlType == ODT_LISTBOX)
        mis->itemHeight = static_cast<UINT> (std::lround (26.f * scale));
}

void NativeUi::Impl::OnTimer (UINT_PTR id)
{
    if (id == kTimerDrawer)
    {
        const double elapsed = static_cast<double> (GetTickCount64 () - animStart) / 180.0;
        const float k = static_cast<float> (std::min (1.0, elapsed));
        const float eased = 1.f - (1.f - k) * (1.f - k);
        drawerAnim = drawerFrom + (drawerTarget - drawerFrom) * eased;
        if (drawerAnim < 0.001f)
            drawerAnim = 0.f;
        if (drawerAnim > 0.999f)
            drawerAnim = 1.f;
        UpdateChildren ();
        if (hwnd)
            InvalidateRect (hwnd, nullptr, FALSE);
        if (k >= 1.f)
        {
            animating = false;
            drawerAnim = drawerTarget;
            if (hwnd)
                KillTimer (hwnd, kTimerDrawer);
            UpdateChildren ();
            if (hwnd)
                InvalidateRect (hwnd, nullptr, FALSE);
        }
    }
    else if (id == kTimerProgress)
    {
        if (busy && indeterminate)
        {
            if (hwnd)
                InvalidateRect (hwnd, nullptr, FALSE);
        }
        else if (hwnd)
        {
            KillTimer (hwnd, kTimerProgress);
        }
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
    }
}

void NativeUi::Impl::OnPaint ()
{
    PAINTSTRUCT ps {};
    HDC hdc = BeginPaint (hwnd, &ps);
    if (initialized && gfx.EnsureHwndTarget (hwnd, static_cast<UINT> (pxW), static_cast<UINT> (pxH), dpi))
    {
        ID2D1RenderTarget* rt = gfx.Target ();
        if (rt)
        {
            EnsureLayout ();
            rt->BeginDraw ();
            Render (rt);
            const HRESULT hr = rt->EndDraw ();
            if (hr == D2DERR_RECREATE_TARGET)
            {
                gfx.ReleaseTarget ();
                coverBitmap.Reset ();
                bitmapToken = 0;
                InvalidateRect (hwnd, nullptr, FALSE);
            }
            else if (SUCCEEDED (hr))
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
    EndPaint (hwnd, &ps);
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
    scale = dpi / 96.f;
    if (comboQuality)
    {
        SendMessageW (comboQuality, CB_SETITEMHEIGHT, static_cast<WPARAM> (-1),
                      static_cast<LPARAM> (std::lround (32.f * scale)));
        SendMessageW (comboQuality, CB_SETITEMHEIGHT, 0, static_cast<LPARAM> (std::lround (26.f * scale)));
    }
    if (comboFont)
    {
        SendMessageW (comboFont, CB_SETITEMHEIGHT, static_cast<WPARAM> (-1),
                      static_cast<LPARAM> (std::lround (32.f * scale)));
        SendMessageW (comboFont, CB_SETITEMHEIGHT, 0, static_cast<LPARAM> (std::lround (26.f * scale)));
    }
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
    const bool isComboF = hwnd == self->comboFont;
    WNDPROC old = nullptr;
    if (isLink)
        old = self->editLinkProc;
    else if (isCookie)
        old = self->editCookieProc;
    else if (isComboQ)
        old = self->comboQualityProc;
    else if (isComboF)
        old = self->comboFontProc;

    if ((isLink || isCookie) && msg == WM_KEYDOWN)
    {
        if (wp == VK_RETURN && isLink)
        {
            self->StartResolve ();
            return 0;
        }
        if (wp == VK_ESCAPE)
        {
            self->HandleEscape ();
            return 0;
        }
    }
    if (isLink && msg == WM_CHAR && (wp == L'\r' || wp == L'\n'))
        return 0;
    if ((isComboQ || isComboF) &&
        (msg == WM_LBUTTONDOWN ||
         (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_SPACE || wp == VK_F4 || wp == VK_DOWN || wp == VK_UP))))
    {
        self->ExpandCombo (hwnd);
    }
    if ((isLink || isCookie || isComboQ || isComboF) && (msg == WM_SETFOCUS || msg == WM_KILLFOCUS))
    {
        const LRESULT r = old ? CallWindowProcW (old, hwnd, msg, wp, lp) : DefWindowProcW (hwnd, msg, wp, lp);
        if (self->hwnd)
            InvalidateRect (self->hwnd, nullptr, FALSE);
        return r;
    }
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
    switch (msg)
    {
    case WM_NCDESTROY:
        SetWindowLongPtrW (hwnd, GWLP_USERDATA, 0);
        self->hwnd = nullptr;
        return DefWindowProcW (hwnd, msg, wp, lp);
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
        self->OnMouseMove (MouseX (lp) * 96.f / self->dpi, MouseY (lp) * 96.f / self->dpi);
        return 0;
    case WM_MOUSELEAVE:
        self->OnMouseLeave ();
        return 0;
    case WM_LBUTTONDOWN:
        self->OnLButtonDown (MouseX (lp) * 96.f / self->dpi, MouseY (lp) * 96.f / self->dpi);
        return 0;
    case WM_LBUTTONUP:
        self->OnLButtonUp (MouseX (lp) * 96.f / self->dpi, MouseY (lp) * 96.f / self->dpi);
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
            const int c = self->CursorFor (pt.x * 96.f / self->dpi, pt.y * 96.f / self->dpi);
            SetCursor (LoadCursorW (nullptr, c ? IDC_HAND : IDC_ARROW));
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
        self->OnDrawItem (reinterpret_cast<DRAWITEMSTRUCT*> (lp));
        return TRUE;
    case WM_MEASUREITEM:
        self->OnMeasureItem (reinterpret_cast<MEASUREITEMSTRUCT*> (lp));
        return TRUE;
    case WM_TIMER:
        self->OnTimer (static_cast<UINT_PTR> (wp));
        return 0;
    case kMsgWorker:
        self->OnWorker (reinterpret_cast<WorkerMsg*> (lp));
        return 0;
    case kMsgOpenSettings:
        if (wp)
            self->OpenSettings ();
        else
            self->CloseSettings ();
        return 0;
    case kMsgSnapshot:
        self->WriteSnapshot ();
        return 0;
    default:
        break;
    }
    return DefWindowProcW (hwnd, msg, wp, lp);
}

void NativeUi::Impl::RenderTopbar (ID2D1RenderTarget* rt)
{
    FillRect (rt, D2D1_RECT_F {0.f, 47.f, W, 48.f}, Pal::Border);
    FillRound (rt, rBrandIcon, 8.f, Pal::AccentMuted);
    StrokeRound (rt, rBrandIcon, 8.f, Pal::Border, 1.f);
    DrawUiText (rt, L"♪", rBrandIcon, gfx.Format (15.f, 700, 4 | 8), Pal::Accent);

    IDWriteTextFormat* fBrand = gfx.Format (14.f, 700, 8);
    const float brandX = rBrandIcon.right + 9.f;
    const float brandW = gfx.Measure (L"Netmusic", fBrand, 200.f).width;
    DrawUiText (rt, L"Netmusic", D2D1_RECT_F {brandX, 0.f, brandX + brandW + 4.f, 48.f}, fBrand, Pal::TextPrimary);

    IDWriteTextFormat* fVer = gfx.Format (10.f, 400, 4 | 8);
    const std::wstring verText = L"v0.1.0";
    const float verW = gfx.Measure (verText, fVer, 100.f).width + 14.f;
    const D2D1_RECT_F verRect {brandX + brandW + 8.f, 15.f, brandX + brandW + 8.f + verW, 33.f};
    FillRound (rt, verRect, 9.f, Pal::Surface);
    StrokeRound (rt, verRect, 9.f, Pal::Border, 1.f);
    DrawUiText (rt, verText, verRect, fVer, Pal::TextTertiary);

    const bool authed = ! config.cookie.empty ();
    FillRound (rt, rAuthPill, 13.f, Pal::Surface);
    StrokeRound (rt, rAuthPill, 13.f, Pal::Border, 1.f);
    const float dotCx = rAuthPill.left + 13.f;
    const float midY = (rAuthPill.top + rAuthPill.bottom) * 0.5f;
    if (authed)
        FillEllipse (rt, dotCx, midY, 5.f, 5.f, WithAlpha (Pal::Success, 0.14f));
    FillEllipse (rt, dotCx, midY, 3.f, 3.f, authed ? Pal::Success : Pal::TextTertiary);
    IDWriteTextFormat* fAuth = gfx.Format (11.f, 400, 8);
    DrawUiText (rt, authed ? L"已设置登录态" : L"未登录",
                D2D1_RECT_F {dotCx + 9.f, rAuthPill.top, rAuthPill.right - 10.f, rAuthPill.bottom}, fAuth,
                authed ? Pal::TextSecondary : Pal::TextTertiary);

    const bool hovered = hover == WSettings;
    const bool pressed = active == WSettings;
    D2D1_RECT_F r = rSettingsBtn;
    if (pressed)
    {
        r.top += 1.f;
        r.bottom += 1.f;
    }
    if (hovered)
        FillRound (rt, r, 8.f, Pal::AccentMuted);
    StrokeRound (rt, r, 8.f, hovered ? Pal::Accent : Pal::Border, 1.f);
    DrawUiText (rt, L"设置", r, gfx.Format (12.f, 400, 4 | 8), hovered ? Pal::TextPrimary : Pal::TextSecondary);
}

void NativeUi::Impl::RenderSearch (ID2D1RenderTarget* rt)
{
    const bool linkFocused = editLink && GetFocus () == editLink;
    FillRound (rt, rLinkBox, 8.f, Pal::Surface);
    StrokeRound (rt, rLinkBox, 8.f, linkFocused ? Pal::Accent : Pal::Border, linkFocused ? 1.5f : 1.f);
    if (LinkHasText ())
    {
        const bool hovered = hover == WClear;
        if (hovered)
            FillRound (rt, rClearBtn, 6.f, Pal::Elevated);
        DrawUiText (rt, L"×", rClearBtn, gfx.Format (16.f, 400, 4 | 8),
                    hovered ? Pal::TextPrimary : Pal::TextTertiary);
    }
    const bool disabled = busy;
    const bool hovered = hover == WParse && ! disabled;
    const bool pressed = active == WParse && ! disabled;
    D2D1_RECT_F r = rParseBtn;
    if (pressed)
    {
        r.top += 1.f;
        r.bottom += 1.f;
    }
    const D2D1_COLOR_F bg = disabled ? WithAlpha (Pal::Accent, 0.45f) : (hovered ? Pal::AccentStrong : Pal::Accent);
    const D2D1_COLOR_F fg = disabled ? WithAlpha (Pal::OnAccent, 0.55f) : (hovered ? Pal::TextPrimary : Pal::OnAccent);
    FillRound (rt, r, 8.f, bg);
    DrawUiText (rt, L"解析", r, gfx.Format (13.f, 700, 4 | 8), fg);
}

void NativeUi::Impl::RenderStatus (ID2D1RenderTarget* rt)
{
    FillRound (rt, rStatusStrip, 10.f, Pal::Surface);
    StrokeRound (rt, rStatusStrip, 10.f, Pal::Border, 1.f);
    IDWriteTextFormat* fStage = gfx.Format (12.f, 700, 0);
    const std::wstring stageText = StageLabel (stage);
    const D2D1_RECT_F stageRect {rStatusStrip.left + 12.f, rStatusStrip.top + 10.f, rStatusStrip.left + 150.f,
                                 rStatusStrip.top + 28.f};
    DrawUiText (rt, stageText, stageRect, fStage, Pal::TextPrimary);
    const float stageW = gfx.Measure (stageText, fStage, 200.f).width;
    std::wstring detail;
    if (stage == L"download" && total > 0)
    {
        const int pct = static_cast<int> (std::min<uint64_t> (100, (got * 100) / total));
        detail = std::to_wstring (pct) + L"% · " + FormatBytes (got) + L" / " + FormatBytes (total);
    }
    else if (stage == L"download" && got > 0)
    {
        detail = FormatBytes (got);
    }
    if (! detail.empty ())
    {
        const D2D1_RECT_F detailRect {stageRect.left + stageW + 8.f, rStatusStrip.top + 10.f, rCancelBtn.left - 10.f,
                                      rStatusStrip.top + 28.f};
        DrawUiText (rt, detail, detailRect, gfx.Format (11.f, 400, 2), Pal::TextTertiary);
    }
    FillRound (rt, rProgressTrack, 2.f, Pal::Border);
    const float trackW = rProgressTrack.right - rProgressTrack.left;
    if (trackW > 0.f)
    {
        D2D1_RECT_F fillR = rProgressTrack;
        if (indeterminate)
        {
            const float phase = static_cast<float> ((GetTickCount64 () % 1150) / 1150.0);
            const float p = phase < 0.5f ? phase * 2.f : (1.f - phase) * 2.f;
            const float fillW = trackW * 0.30f;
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
            FillRound (rt, fillR, 2.f, Pal::Accent);
    }
    const bool hovered = hover == WCancel && ! cancelPending;
    const bool pressed = active == WCancel;
    D2D1_RECT_F r = rCancelBtn;
    if (pressed)
    {
        r.top += 1.f;
        r.bottom += 1.f;
    }
    if (hovered)
        FillRound (rt, r, 8.f, Pal::AccentMuted);
    StrokeRound (rt, r, 8.f, hovered ? Pal::Accent : Pal::Border, 1.f);
    const D2D1_COLOR_F fg =
        cancelPending ? WithAlpha (Pal::TextSecondary, 0.5f) : (hovered ? Pal::TextPrimary : Pal::TextSecondary);
    DrawUiText (rt, cancelPending ? L"取消中…" : L"取消", r, gfx.Format (11.f, 400, 4 | 8), fg);
}

void NativeUi::Impl::RenderBanner (ID2D1RenderTarget* rt)
{
    const D2D1_COLOR_F borderC = bannerLevel == 0 ? Pal::Danger : (bannerLevel == 1 ? Pal::Warning : Pal::Border);
    FillRound (rt, rBanner, 9.f, Pal::Surface);
    StrokeRound (rt, rBanner, 9.f, borderC, 1.f);
    D2D1_COLOR_F iconBg;
    D2D1_COLOR_F iconFg;
    if (bannerLevel == 0)
    {
        iconBg = Pal::Danger;
        iconFg = Pal::Bg;
    }
    else if (bannerLevel == 1)
    {
        iconBg = Pal::Warning;
        iconFg = Pal::Bg;
    }
    else
    {
        iconBg = Pal::Accent;
        iconFg = Pal::OnAccent;
    }
    FillEllipse (rt, (rBannerIcon.left + rBannerIcon.right) * 0.5f, (rBannerIcon.top + rBannerIcon.bottom) * 0.5f,
                 (rBannerIcon.right - rBannerIcon.left) * 0.5f, (rBannerIcon.bottom - rBannerIcon.top) * 0.5f,
                 iconBg);
    DrawUiText (rt, bannerLevel == 2 ? L"i" : L"!", rBannerIcon, gfx.Format (11.f, 700, 4 | 8), iconFg);
    DrawUiText (rt, bannerText, rBannerText, gfx.Format (12.f, 400, 1), Pal::TextSecondary);
    const bool hovered = hover == WBannerClose;
    if (hovered)
        FillRound (rt, rBannerClose, 6.f, Pal::Elevated);
    DrawUiText (rt, L"×", rBannerClose, gfx.Format (15.f, 400, 4 | 8),
                hovered ? Pal::TextPrimary : Pal::TextTertiary);
}

void NativeUi::Impl::RenderEmpty (ID2D1RenderTarget* rt)
{
    const float cxc = (rEmptyArt.left + rEmptyArt.right) * 0.5f;
    const float cyc = (rEmptyArt.top + rEmptyArt.bottom) * 0.5f;
    FillEllipse (rt, cxc, cyc, (rEmptyArt.right - rEmptyArt.left) * 0.5f, (rEmptyArt.bottom - rEmptyArt.top) * 0.5f,
                 Pal::AccentMuted);
    DrawUiText (rt, L"♪", rEmptyArt, gfx.Format (22.f, 400, 4 | 8), Pal::Accent);
    DrawUiText (rt, L"粘贴网易云音乐单曲分享链接", rEmptyTitle, gfx.Format (13.f, 700, 4 | 8), Pal::TextSecondary);
    DrawUiText (rt, L"解析后会下载原格式音频（FLAC / MP3），再从下方拖拽区拖入 FL Studio 轨道或播放列表。", rEmptySub,
                gfx.Format (11.f, 400, 1 | 4), Pal::TextTertiary);
}

void NativeUi::Impl::RenderCard (ID2D1RenderTarget* rt)
{
    FillRound (rt, rCard, 12.f, Pal::Surface);
    StrokeRound (rt, rCard, 12.f, Pal::Border, 1.f);
    FillRound (rt, rCover, 10.f, Pal::Elevated);
    ID2D1Bitmap* bmp = nullptr;
    if (! coverPixels.empty () && coverW > 0 && coverH > 0)
    {
        if (! coverBitmap || bitmapToken != coverToken)
        {
            coverBitmap.Reset ();
            coverBitmap.Reset (CreateBitmapFromPixels (rt, coverPixels, coverW, coverH));
            bitmapToken = coverToken;
        }
        bmp = coverBitmap.Get ();
    }
    ID2D1RoundedRectangleGeometry* geom = nullptr;
    const D2D1_ROUNDED_RECT rr {rCover, 10.f, 10.f};
    if (SUCCEEDED (gfx.Factory ()->CreateRoundedRectangleGeometry (&rr, &geom)) && geom)
    {
        D2D1_LAYER_PARAMETERS lp {};
        lp.contentBounds = D2D1_RECT_F {-1e7f, -1e7f, 1e7f, 1e7f};
        lp.geometricMask = geom;
        lp.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
        lp.maskTransform = D2D1_MATRIX_3X2_F {1.f, 0.f, 0.f, 1.f, 0.f, 0.f};
        lp.opacity = 1.f;
        lp.opacityBrush = nullptr;
        lp.layerOptions = D2D1_LAYER_OPTIONS_NONE;
        rt->PushLayer (&lp, nullptr);
        if (bmp)
        {
            const D2D1_RECT_F dst = rCover;
            rt->DrawBitmap (bmp, &dst, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
        }
        else
        {
            DrawUiText (rt, L"♪", rCover, gfx.Format (36.f, 400, 4 | 8), Pal::Accent);
        }
        rt->PopLayer ();
        geom->Release ();
    }
    StrokeRound (rt, rCover, 10.f, Pal::Border, 1.f);

    Netease::UrlInfo urlInfo;
    urlInfo.type = trType;
    urlInfo.br = trBr;
    const std::wstring badgeText = QualityBadge (urlInfo);
    const bool isFlac = Text::ToLower (trType) == L"flac";
    IDWriteTextFormat* fBadge = gfx.Format (10.f, 700, 4 | 8);
    const float bw = gfx.Measure (badgeText, fBadge, 200.f).width + 14.f;
    const D2D1_RECT_F badge {rCover.left + 6.f, rCover.bottom - 6.f - 17.f, rCover.left + 6.f + bw, rCover.bottom - 6.f};
    FillRound (rt, badge, 8.5f, isFlac ? Pal::AccentStrong : Pal::Accent);
    DrawUiText (rt, badgeText, badge, fBadge, isFlac ? Pal::TextPrimary : Pal::OnAccent);

    DrawUiText (rt, trTitle.empty () ? L"未知曲目" : trTitle, rTitle, gfx.Format (17.f, 700, 1 | 2), Pal::TextPrimary);
    DrawUiText (rt, trArtists.empty () ? L"未知歌手" : trArtists, rArtists, gfx.Format (13.f, 400, 2),
                Pal::TextSecondary);
    if (! trAlbum.empty ())
        DrawUiText (rt, L"专辑 · " + trAlbum, rAlbum, gfx.Format (11.f, 400, 2), Pal::TextTertiary);

    struct Chip
    {
        std::wstring text;
        D2D1_COLOR_F color;
    };
    std::vector<Chip> chips;
    chips.push_back ({L"时长 " + FormatDuration (trDurationMs), Pal::TextSecondary});
    const uint64_t sizeForChip = trFileSize > 0 ? trFileSize : static_cast<uint64_t> (std::max<int64_t> (0, trUrlSize));
    chips.push_back ({FormatBytes (sizeForChip), Pal::TextSecondary});
    if (trCached)
        chips.push_back ({L"已缓存", Pal::Success});
    if (trDowngraded)
        chips.push_back ({L"降级音质", Pal::Warning});
    IDWriteTextFormat* fChip = gfx.Format (10.5f, 400, 4 | 8);
    float cx = rMeta.left;
    const float chipTop = rMeta.top + 1.f;
    const float chipH = 17.f;
    for (const auto& chip : chips)
    {
        const float cw = gfx.Measure (chip.text, fChip, 200.f).width + 16.f;
        if (cx + cw > rMeta.right && cx > rMeta.left)
            break;
        const D2D1_RECT_F cr {cx, chipTop, cx + cw, chipTop + chipH};
        FillRound (rt, cr, 8.5f, Pal::Elevated);
        StrokeRound (rt, cr, 8.5f, Pal::Border, 1.f);
        DrawUiText (rt, chip.text, cr, fChip, chip.color);
        cx += cw + 6.f;
    }
    if (! trQualityNote.empty ())
        DrawUiText (rt, trQualityNote, rNote, gfx.Format (11.f, 400, 1), Pal::TextSecondary);
}

void NativeUi::Impl::RenderDropZone (ID2D1RenderTarget* rt)
{
    const bool enabled = hasTrack && ! trFilePath.empty ();
    const bool hovered = hover == WDrop && enabled;
    const float alpha = enabled ? 1.f : 0.55f;
    const D2D1_COLOR_F fill =
        enabled ? (dragging || hovered ? Pal::AccentMuted : WithAlpha (Pal::Accent, 0.08f)) : Pal::Surface;
    FillRound (rt, rDropZone, 12.f, fill);
    D2D1_COLOR_F borderC = enabled ? (dragging ? Pal::AccentStrong : Pal::Accent) : WithAlpha (Pal::Border, 0.55f);
    StrokeRound (rt, rDropZone, 12.f, borderC, dragging ? 1.5f : 1.0f, dragging ? nullptr : dashStyle);

    const float cx = (rDropZone.left + rDropZone.right) * 0.5f;
    const float zoneH = rDropZone.bottom - rDropZone.top;
    const bool showFile = enabled;
    std::wstring fileName;
    if (showFile)
    {
        fileName = BaseName (trFilePath);
        if (fileName.empty ())
            fileName = L"音频文件";
    }
    std::wstring sub;
    if (dragging)
        sub = L"正在拖出音频文件…";
    else if (enabled)
        sub = L"按住文件拖入 FL Studio 轨道或播放列表";
    else
        sub = L"解析成功后可从此处按住拖入 FL Studio 轨道或播放列表";

    const float iconSize = 34.f;
    const float titleH = 18.f;
    const float subH = 16.f;
    const float chipH = 25.f;
    float blockH = iconSize + 4.f + titleH + 2.f + subH + (showFile ? 6.f + chipH : 0.f);
    if (blockH > zoneH - 10.f)
        blockH = std::max (10.f, zoneH - 10.f);
    float top = rDropZone.top + (zoneH - blockH) * 0.5f;
    const D2D1_RECT_F iconRect {cx - iconSize * 0.5f, top, cx + iconSize * 0.5f, top + iconSize};
    FillRound (rt, iconRect, 10.f, enabled ? WithAlpha (Pal::Accent, alpha) : WithAlpha (Pal::Elevated, 0.55f));
    DrawUiText (rt, L"↓", iconRect, gfx.Format (18.f, 700, 4 | 8),
                enabled ? Pal::OnAccent : WithAlpha (Pal::TextTertiary, 0.55f));
    top += iconSize + 4.f;
    DrawUiText (rt, L"拖拽区", D2D1_RECT_F {rDropZone.left + 12.f, top, rDropZone.right - 12.f, top + titleH},
                gfx.Format (13.f, 700, 4 | 8), WithAlpha (Pal::TextPrimary, alpha));
    top += titleH + 2.f;
    DrawUiText (rt, sub, D2D1_RECT_F {rDropZone.left + 12.f, top, rDropZone.right - 12.f, top + subH},
                gfx.Format (11.f, 400, 4), WithAlpha (Pal::TextTertiary, alpha));
    top += subH;
    if (showFile)
    {
        top += 6.f;
        IDWriteTextFormat* fName = gfx.Format (11.f, 400, 2);
        IDWriteTextFormat* fSize = gfx.Format (11.f, 400, 0);
        const float maxChipW = (rDropZone.right - rDropZone.left) * 0.94f;
        const std::wstring sizeText = FormatBytes (trFileSize);
        const float sizeW = gfx.Measure (sizeText, fSize, 120.f).width;
        float nameW = gfx.Measure (fileName, fName, 340.f).width;
        const float chipPad = 10.f;
        const float gap = 8.f;
        float chipW = chipPad * 2.f + nameW + gap + sizeW;
        if (chipW > maxChipW)
        {
            chipW = maxChipW;
            nameW = std::max (20.f, chipW - chipPad * 2.f - gap - sizeW);
        }
        const D2D1_RECT_F chip {cx - chipW * 0.5f, top, cx + chipW * 0.5f, top + chipH};
        FillRound (rt, chip, 8.f, Pal::Elevated);
        StrokeRound (rt, chip, 8.f, Pal::Border, 1.f);
        const D2D1_RECT_F nameRect {chip.left + chipPad, chip.top, chip.left + chipPad + nameW, chip.bottom};
        DrawUiText (rt, fileName, nameRect, fName, Pal::TextPrimary);
        const D2D1_RECT_F sizeRect {nameRect.right + gap, chip.top, chip.right - chipPad, chip.bottom};
        DrawUiText (rt, sizeText, sizeRect, fSize, Pal::TextTertiary);
    }
}

void NativeUi::Impl::RenderFooter (ID2D1RenderTarget* rt)
{
    FillRect (rt, D2D1_RECT_F {0.f, rFooter.top, W, rFooter.top + 1.f}, Pal::Border);
    D2D1_RECT_F sr = rFooterStatus;
    sr.right = rFooterDir.left - 12.f;
    DrawUiText (rt, footerStatus, sr, gfx.Format (10.5f, 400, 2 | 8), Pal::TextSecondary);
    DrawUiText (rt, dataDir, rFooterDir, gfx.Format (10.5f, 400, 2 | 8 | 16), Pal::TextTertiary);
}

void NativeUi::Impl::RenderDrawer (ID2D1RenderTarget* rt)
{
    const float a = drawerAnim;
    if (a <= 0.001f)
        return;
    const float drawerX = W - drawerWidth * a;
    const float deltaX = drawerX - (W - drawerWidth);
    FillRect (rt, D2D1_RECT_F {0.f, 0.f, W, H}, Hex (0x000000, 0.6f * a));
    for (int i = 0; i < 6; ++i)
    {
        const float sw = static_cast<float> (6 - i) * 3.f;
        FillRect (rt, D2D1_RECT_F {drawerX - sw, 0.f, drawerX - sw + 3.f, H}, Hex (0x000000, 0.05f * a));
    }
    FillRect (rt, D2D1_RECT_F {drawerX, 0.f, drawerX + drawerWidth, H}, Pal::Surface);
    FillRect (rt, D2D1_RECT_F {drawerX, 0.f, drawerX + 1.f, H}, Pal::Border);

    auto shifted = [&] (const D2D1_RECT_F& base)
    {
        D2D1_RECT_F r = base;
        r.left += deltaX;
        r.right += deltaX;
        r.top -= drawerScroll;
        r.bottom -= drawerScroll;
        return r;
    };

    const D2D1_RECT_F bodyClip {drawerX, 46.f, drawerX + drawerWidth, H};
    rt->PushAxisAlignedClip (&bodyClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    IDWriteTextFormat* fLabel = gfx.Format (12.f, 700, 0);
    IDWriteTextFormat* fHint = gfx.Format (10.5f, 400, 1);
    IDWriteTextFormat* fMono = gfx.Format (10.5f, 400, 1 | 32);

    DrawUiText (rt, L"登录态 Cookie", shifted (rCookieLabel), fLabel, Pal::TextSecondary);
    const D2D1_RECT_F cookieBox = shifted (rCookieBox);
    FillRound (rt, cookieBox, 8.f, Pal::Elevated);
    const bool cookieFocus = editCookie && GetFocus () == editCookie;
    StrokeRound (rt, cookieBox, 8.f, cookieFocus ? Pal::Accent : Pal::Border, cookieFocus ? 1.5f : 1.f);
    DrawUiText (rt, cookieHint, shifted (rCookieHint), fHint, Pal::TextTertiary);

    DrawUiText (rt, L"音质档位", shifted (rQualityLabel), fLabel, Pal::TextSecondary);
    DrawUiText (rt, qualityHint, shifted (rQualityHint), fHint, Pal::TextTertiary);

    DrawUiText (rt, L"界面字体", shifted (rFontLabel), fLabel, Pal::TextSecondary);
    DrawUiText (rt, fontHint, shifted (rFontHint), fHint, Pal::TextTertiary);

    DrawUiText (rt, L"运行时目录", shifted (rDataLabel), fLabel, Pal::TextSecondary);
    const D2D1_RECT_F dataBox = shifted (rDataBox);
    FillRound (rt, dataBox, 8.f, Pal::Elevated);
    StrokeRound (rt, dataBox, 8.f, Pal::Border, 1.f);
    D2D1_RECT_F dataTextR = dataBox;
    dataTextR.left += 9.f;
    dataTextR.right -= 9.f;
    dataTextR.top += 7.f;
    dataTextR.bottom -= 7.f;
    DrawUiText (rt, dataDir, dataTextR, fMono, Pal::TextSecondary);

    D2D1_RECT_F sr = shifted (rSaveBtn);
    const bool saveHover = hover == WSave;
    if (active == WSave)
    {
        sr.top += 1.f;
        sr.bottom += 1.f;
    }
    FillRound (rt, sr, 8.f, saveHover ? Pal::AccentStrong : Pal::Accent);
    DrawUiText (rt, L"保存设置", sr, gfx.Format (12.f, 700, 4 | 8), saveHover ? Pal::TextPrimary : Pal::OnAccent);

    D2D1_RECT_F cr = shifted (rClearCacheBtn);
    const bool clearHover = hover == WClearCache;
    if (active == WClearCache)
    {
        cr.top += 1.f;
        cr.bottom += 1.f;
    }
    if (clearHover)
        FillRound (rt, cr, 8.f, Hex (0xF87171, 0.10f));
    StrokeRound (rt, cr, 8.f, clearHover ? Pal::Danger : Pal::Border, 1.f);
    DrawUiText (rt, L"清理缓存", cr, gfx.Format (12.f, 700, 4 | 8), Pal::Danger);

    if (! saveStatus.empty ())
    {
        D2D1_COLOR_F sc = Pal::TextSecondary;
        if (saveStatusKind == 1)
            sc = Pal::Success;
        else if (saveStatusKind == 2)
            sc = Pal::Danger;
        DrawUiText (rt, saveStatus, shifted (rSaveStatus), gfx.Format (11.f, 400, 1), sc);
    }
    rt->PopAxisAlignedClip ();

    if (drawerScrollMax > 0.5f && H > 80.f)
    {
        const float viewport = H - 46.f;
        const float totalH = viewport + drawerScrollMax;
        const float thumbH = std::max (28.f, viewport * (viewport / totalH));
        const float maxThumbY = H - 8.f - thumbH;
        const float minThumbY = 46.f + 8.f;
        const float thumbY = minThumbY + (maxThumbY - minThumbY) * (drawerScroll / drawerScrollMax);
        FillRound (rt,
                   D2D1_RECT_F {drawerX + drawerWidth - 7.f, thumbY, drawerX + drawerWidth - 3.f, thumbY + thumbH},
                   2.f, Pal::Border);
    }

    FillRect (rt, D2D1_RECT_F {drawerX, 0.f, drawerX + drawerWidth, 46.f}, Pal::Surface);
    FillRect (rt, D2D1_RECT_F {drawerX, 45.f, drawerX + drawerWidth, 46.f}, Pal::Border);
    DrawUiText (rt, L"设置", D2D1_RECT_F {drawerX + 16.f, 0.f, drawerX + drawerWidth - 80.f, 46.f},
                gfx.Format (14.f, 700, 8), Pal::TextPrimary);
    D2D1_RECT_F closeR = rDrawerClose;
    closeR.left += deltaX;
    closeR.right += deltaX;
    const bool closeHover = hover == WSettingsClose;
    if (active == WSettingsClose)
    {
        closeR.top += 1.f;
        closeR.bottom += 1.f;
    }
    if (closeHover)
        FillRound (rt, closeR, 8.f, Pal::AccentMuted);
    StrokeRound (rt, closeR, 8.f, closeHover ? Pal::Accent : Pal::Border, 1.f);
    DrawUiText (rt, L"关闭", closeR, gfx.Format (11.f, 400, 4 | 8),
                closeHover ? Pal::TextPrimary : Pal::TextSecondary);
}

void NativeUi::Impl::Render (ID2D1RenderTarget* rt)
{
    FillRect (rt, D2D1_RECT_F {0.f, 0.f, W, H}, Pal::Bg);
    RenderTopbar (rt);
    RenderSearch (rt);
    if (busy)
        RenderStatus (rt);
    if (bannerVisible)
        RenderBanner (rt);
    if (hasTrack)
        RenderCard (rt);
    else
        RenderEmpty (rt);
    RenderDropZone (rt);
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
        snapshotPath, static_cast<UINT> (pxW), static_cast<UINT> (pxH), dpi, gfx.Wic (), gfx.Factory (),
        [this] (ID2D1RenderTarget* rt) { Render (rt); });
    Log (std::wstring (L"event=snapshot ok=") + (ok ? L"1" : L"0") + L" path=" + snapshotPath);
}

NativeUi::NativeUi (std::function<void (const std::wstring&)> logger) : impl_ (new Impl (std::move (logger))) {}

NativeUi::~NativeUi ()
{
    if (impl_)
        impl_->Destroy ();
}

bool NativeUi::Create (HWND parent, int widthPx, int heightPx)
{
    return impl_->Create (parent, widthPx, heightPx);
}

void NativeUi::Destroy ()
{
    if (impl_)
        impl_->Destroy ();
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
