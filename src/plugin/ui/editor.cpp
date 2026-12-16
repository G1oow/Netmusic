#include "editor.h"

#include "drag.h"
#include "fetch.h"
#include "fonts.h"
#include "json.h"
#include "netease.h"
#include "runtime.h"
#include "text.h"
#include "webview.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <string>
#include <utility>

namespace Netmusic {

namespace {

constexpr UINT kMsgWorkerEvent = WM_APP + 0x40;
constexpr const wchar_t* kVersionString = L"0.1.0";

HMODULE ModuleHandleForCode ()
{
    HMODULE mod = nullptr;
    GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                        reinterpret_cast<LPCWSTR> (&ModuleHandleForCode), &mod);
    return mod;
}

std::wstring Sanitize (const std::wstring& s)
{
    std::wstring out;
    out.reserve (s.size ());
    for (wchar_t ch : s)
    {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t' || ch == 0)
            out.push_back (L' ');
        else
            out.push_back (ch);
    }
    return out;
}

// Log-safe token: no whitespace or control characters.
std::wstring SanitizeToken (const std::wstring& s)
{
    std::wstring out;
    out.reserve (s.size ());
    for (wchar_t ch : s)
    {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t' || ch == 0 || ch == L' ')
            out.push_back (L'_');
        else
            out.push_back (ch);
    }
    return out;
}

std::string Q (const std::wstring& s)
{
    return Json::Quote (Text::ToUtf8 (s));
}

std::string QuoteAscii (const wchar_t* s)
{
    return Json::Quote (Text::ToUtf8 (s));
}

std::wstring Hex (unsigned long value)
{
    wchar_t buf[16];
    swprintf (buf, 16, L"%08lX", value);
    return std::wstring (buf);
}

std::wstring PayloadString (const Json::Value* payload, const char* key)
{
    if (! payload)
        return {};
    const auto* v = payload->find (key);
    return v ? Text::ToWide (v->str ()) : std::wstring {};
}

bool BoolField (const Json::Value& obj, const char* key, bool fallback)
{
    const auto* v = obj.find (key);
    if (! v)
        return fallback;
    if (v->type == Json::Type::Bool)
        return v->boolean;
    if (v->type == Json::Type::Number)
        return v->number != 0.0;
    return fallback;
}

int64_t IntField (const Json::Value* obj, const char* key, int64_t fallback)
{
    if (! obj)
        return fallback;
    const auto* v = obj->find (key);
    if (! v)
        return fallback;
    if (v->type == Json::Type::Number)
        return v->integer (fallback);
    if (v->type == Json::Type::Bool)
        return v->boolean ? 1 : 0;
    return fallback;
}

std::string SettingsJson (const wchar_t* type, bool withId, int64_t id, const Config& cfg,
                          const std::vector<std::wstring>& fonts)
{
    std::string json = "{\"type\":";
    json += QuoteAscii (type);
    if (withId)
        json += ",\"id\":" + std::to_string (id);
    json += ",\"payload\":{";
    json += "\"cookie\":" + Q (cfg.cookie);
    json += ",\"quality\":" + Q (cfg.quality);
    json += ",\"font\":" + Q (cfg.font);
    json += ",\"fonts\":[";
    for (size_t i = 0; i < fonts.size (); ++i)
    {
        if (i)
            json += ",";
        json += Q (fonts[i]);
    }
    json += "]";
    json += ",\"version\":" + QuoteAscii (kVersionString);
    json += ",\"dataDir\":" + Q (Runtime::DataDir ().wstring ());
    json += ",\"cacheDir\":" + Q (Runtime::CacheDir ().wstring ());
    json += "}}";
    return json;
}

std::string DragResultJson (int64_t id, bool ok, DWORD effect, const std::wstring& message)
{
    std::string json = "{\"type\":\"dragResult\",\"id\":" + std::to_string (id);
    json += ",\"ok\":";
    json += ok ? "true" : "false";
    json += ",\"effect\":" + std::to_string (static_cast<unsigned long> (effect));
    json += ",\"message\":" + Q (message);
    json += "}";
    return json;
}

std::string FetchResultJson (int64_t id, const Fetch::Result& r)
{
    std::string json = "{\"type\":\"fetchResult\",\"id\":" + std::to_string (id);
    json += ",\"ok\":";
    json += r.ok ? "true" : "false";
    json += ",\"errorKind\":" + Q (r.errorKind);
    json += ",\"message\":" + Q (r.message);
    json += ",\"filePath\":" + Q (r.filePath);
    json += ",\"fileSize\":" + std::to_string (r.fileSize);
    json += ",\"cached\":";
    json += r.cached ? "true" : "false";
    json += ",\"downgraded\":";
    json += r.downgraded ? "true" : "false";
    json += ",\"qualityNote\":" + Q (r.qualityNote);
    json += ",\"track\":{\"id\":" + std::to_string (r.track.id);
    json += ",\"title\":" + Q (r.track.title);
    json += ",\"artists\":[";
    for (size_t i = 0; i < r.track.artists.size (); ++i)
    {
        if (i)
            json += ",";
        json += Q (r.track.artists[i]);
    }
    json += "]";
    json += ",\"artistsText\":" + Q (r.track.ArtistsText ());
    json += ",\"album\":" + Q (r.track.album);
    json += ",\"coverUrl\":" + Q (r.track.coverUrl);
    json += ",\"durationMs\":" + std::to_string (r.track.durationMs);
    json += ",\"fee\":" + std::to_string (r.track.fee);
    json += "}";
    json += ",\"url\":{\"br\":" + std::to_string (r.url.br);
    json += ",\"type\":" + Q (r.url.type);
    json += ",\"size\":" + std::to_string (r.url.size);
    json += "}}";
    return json;
}

struct ProgressState
{
    int lastPercent = -2;
};

} // namespace

EditorView::EditorView ()
{
    wchar_t buf[4096];
    const DWORD n = GetEnvironmentVariableW (L"NETMUSIC_BRIDGE_LOG", buf, static_cast<DWORD> (sizeof buf / sizeof buf[0]));
    if (n > 0 && n < sizeof buf / sizeof buf[0])
        logPath_.assign (buf, n);
    rect = {0, 0, kDefaultWidth, kDefaultHeight};
}

EditorView::~EditorView ()
{
    if (childWnd_ || webview_ || worker_.joinable ())
        removed ();
}

void EditorView::Log (const std::wstring& line)
{
    if (logPath_.empty () || line.empty ())
        return;
    const std::string utf8 = Text::ToUtf8 (line) + "\n";
    HANDLE file = CreateFileW (logPath_.c_str (), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile (file, utf8.data (), static_cast<DWORD> (utf8.size ()), &written, nullptr);
    CloseHandle (file);
}

std::wstring EditorView::UiFolder () const
{
    wchar_t buf[4096];
    const DWORD n = GetEnvironmentVariableW (L"NETMUSIC_UI_DIR", buf, static_cast<DWORD> (sizeof buf / sizeof buf[0]));
    if (n > 0 && n < sizeof buf / sizeof buf[0])
        return std::wstring (buf, n);
    const Path moduleDir = Runtime::ModuleDir ();
    if (moduleDir.empty ())
        return {};
    return (moduleDir.parent_path () / L"Resources" / L"ui").wstring ();
}

const std::vector<std::wstring>& EditorView::FontList ()
{
    if (! fontsLoaded_)
    {
        fonts_ = Fonts::List ();
        fontsLoaded_ = true;
    }
    return fonts_;
}

void EditorView::PostJson (const std::wstring& json)
{
    if (webview_)
        webview_->PostJson (json);
}

void EditorView::PostJsonUtf8 (const std::string& utf8)
{
    PostJson (Text::ToWide (utf8));
}

Steinberg::tresult PLUGIN_API EditorView::isPlatformTypeSupported (Steinberg::FIDString type)
{
    return (type && std::strcmp (type, Steinberg::kPlatformTypeHWND) == 0) ? Steinberg::kResultTrue
                                                                         : Steinberg::kResultFalse;
}

Steinberg::tresult PLUGIN_API EditorView::attached (void* parent, Steinberg::FIDString type)
{
    if (! parent || ! type || std::strcmp (type, Steinberg::kPlatformTypeHWND) != 0)
        return Steinberg::kResultFalse;
    if (childWnd_)
        return Steinberg::kResultOk;

    static const wchar_t* kWindowClass = L"NetmusicEditorHost";
    static bool classRegistered = false;
    if (! classRegistered)
    {
        WNDCLASSEXW wc {};
        wc.cbSize = sizeof (wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &EditorView::ChildWndProc;
        wc.hInstance = ModuleHandleForCode ();
        wc.hCursor = LoadCursorW (nullptr, IDC_ARROW);
        wc.hbrBackground = static_cast<HBRUSH> (GetStockObject (BLACK_BRUSH));
        wc.lpszClassName = kWindowClass;
        if (RegisterClassExW (&wc) || GetLastError () == ERROR_CLASS_ALREADY_EXISTS)
            classRegistered = true;
    }
    if (! classRegistered)
        return Steinberg::kResultFalse;

    HWND parentHwnd = static_cast<HWND> (parent);
    RECT rc {};
    GetClientRect (parentHwnd, &rc);
    int width = rc.right - rc.left;
    int height = rc.bottom - rc.top;
    if (width < kMinWidth || height < kMinHeight)
    {
        width = (std::max) (width, static_cast<int> (kDefaultWidth));
        height = (std::max) (height, static_cast<int> (kDefaultHeight));
    }
    width = (std::max) (width, static_cast<int> (kMinWidth));
    height = (std::max) (height, static_cast<int> (kMinHeight));
    rect = {0, 0, width, height};

    childWnd_ = CreateWindowExW (0, kWindowClass, L"Netmusic UI", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, width,
                                 height, parentHwnd, nullptr, ModuleHandleForCode (), nullptr);
    if (! childWnd_)
        return Steinberg::kResultFalse;
    SetWindowLongPtrW (childWnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR> (this));
    systemWindow = parent;

    const std::wstring uiDir = UiFolder ();
    if (uiDir.empty ())
    {
        Log (L"event=webview-error no-ui-dir");
        return Steinberg::kResultFalse;
    }

    WebViewCallbacks cb;
    cb.onCreated = [this] () {
        Log (L"event=webview-created version=" + SanitizeToken (webview_ ? webview_->BrowserVersion () : L""));
    };
    cb.onMessage = [this] (const std::wstring& json) { HandleMessage (json); };
    cb.onNavigationCompleted = [this] (bool ok, int status, const std::wstring&) {
        Log (std::wstring (L"event=nav ok=") + (ok ? L"1" : L"0") + L" status=" + std::to_wstring (status));
    };
    cb.onError = [this] (const std::wstring& message) { Log (L"event=webview-error " + Sanitize (message)); };

    const std::wstring userData = (Runtime::DataDir () / L"WebView2").wstring ();
    webview_ = WebViewHost::Create (childWnd_, uiDir, userData, std::move (cb));
    if (! webview_)
        return Steinberg::kResultFalse;
    Log (L"event=attached ui=" + Sanitize (uiDir));
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API EditorView::removed ()
{
    cancel_ = true;
    if (worker_.joinable ())
        worker_.join ();
    fetchRunning_ = false;
    fetchRequestId_ = -1;
    workerDone_ = true;
    if (childWnd_)
        DrainWorkerMessages ();
    if (webview_)
    {
        webview_->Close ();
        webview_.reset ();
    }
    if (childWnd_)
    {
        DestroyWindow (childWnd_);
        childWnd_ = nullptr;
    }
    systemWindow = nullptr;
    Log (L"event=detached");
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API EditorView::getSize (Steinberg::ViewRect* size)
{
    if (! size)
        return Steinberg::kInvalidArgument;
    if (rect.right - rect.left <= 0 || rect.bottom - rect.top <= 0)
        rect = {0, 0, kDefaultWidth, kDefaultHeight};
    *size = rect;
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API EditorView::onSize (Steinberg::ViewRect* newSize)
{
    if (! newSize)
        return Steinberg::kInvalidArgument;
    Steinberg::ViewRect r = *newSize;
    if (r.right - r.left < kMinWidth)
        r.right = r.left + kMinWidth;
    if (r.bottom - r.top < kMinHeight)
        r.bottom = r.top + kMinHeight;
    rect = r;
    const int width = r.right - r.left;
    const int height = r.bottom - r.top;
    if (childWnd_)
        MoveWindow (childWnd_, 0, 0, width, height, TRUE);
    if (webview_)
        webview_->Resize (width, height);
    *newSize = r;
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API EditorView::onFocus (Steinberg::TBool state)
{
    if (state && childWnd_)
    {
        SetFocus (childWnd_);
        if (webview_)
            webview_->Focus ();
    }
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API EditorView::canResize ()
{
    return Steinberg::kResultTrue;
}

Steinberg::tresult PLUGIN_API EditorView::checkSizeConstraint (Steinberg::ViewRect* r)
{
    if (! r)
        return Steinberg::kInvalidArgument;
    if (r->right - r->left < kMinWidth)
        r->right = r->left + kMinWidth;
    if (r->bottom - r->top < kMinHeight)
        r->bottom = r->top + kMinHeight;
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API EditorView::setFrame (Steinberg::IPlugFrame* frame)
{
    return CPluginView::setFrame (frame);
}

LRESULT CALLBACK EditorView::ChildWndProc (HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == kMsgWorkerEvent)
    {
        auto* payload = reinterpret_cast<std::wstring*> (lParam);
        auto* view = reinterpret_cast<EditorView*> (GetWindowLongPtrW (hwnd, GWLP_USERDATA));
        if (view && payload)
            view->OnWorkerEvent (*payload);
        delete payload;
        return 0;
    }
    if (msg == WM_ERASEBKGND)
    {
        RECT rc {};
        GetClientRect (hwnd, &rc);
        FillRect (reinterpret_cast<HDC> (wParam), &rc, static_cast<HBRUSH> (GetStockObject (BLACK_BRUSH)));
        return 1;
    }
    return DefWindowProcW (hwnd, msg, wParam, lParam);
}

void EditorView::HandleMessage (const std::wstring& jsonText)
{
    Json::Value msg;
    if (! Json::Parse (Text::ToUtf8 (jsonText), msg) || ! msg.isObject ())
    {
        Log (L"event=bad-message");
        return;
    }
    const auto* typeValue = msg.find ("type");
    const std::string type = typeValue ? typeValue->str () : std::string ();
    const auto* idValue = msg.find ("id");
    const int64_t id = idValue ? idValue->integer (-1) : -1;
    const Json::Value* payload = msg.find ("payload");

    if (type == "ready")
    {
        readyReceived_ = true;
        Log (L"event=ready");
        SendSettings ();
    }
    else if (type == "settingsAck")
    {
        settingsAckReceived_ = true;
        const bool ok = BoolField (msg, "ok", true);
        const std::wstring quality = PayloadString (payload, "quality");
        const std::wstring font = PayloadString (payload, "font");
        const int64_t fontCount = IntField (payload, "fontCount", -1);
        Log (std::wstring (L"event=settingsAck ok=") + (ok ? L"1" : L"0") + L" quality=" + SanitizeToken (quality) +
             L" font=" + SanitizeToken (font) + L" fontCount=" + std::to_wstring (fontCount));
    }
    else if (type == "layout")
    {
        const int64_t width = IntField (payload, "width", 0);
        const int64_t height = IntField (payload, "height", 0);
        Log (L"event=layout width=" + std::to_wstring (width) + L" height=" + std::to_wstring (height));
    }
    else if (type == "getSettings")
    {
        const Config cfg = Config::Load ();
        const auto& fonts = FontList ();
        PostJsonUtf8 (SettingsJson (L"settingsResult", true, id, cfg, fonts));
    }
    else if (type == "saveSettings")
    {
        Config cfg = Config::Load ();
        if (payload)
        {
            if (payload->find ("cookie"))
                cfg.cookie = Text::NormalizeCookie (Text::ToWide (payload->find ("cookie")->str ()));
            if (payload->find ("quality"))
            {
                const std::wstring q = Text::ToLower (Text::Trim (Text::ToWide (payload->find ("quality")->str ())));
                if (q == L"lossless" || q == L"exhigh" || q == L"standard")
                    cfg.quality = q;
            }
            if (payload->find ("font"))
                cfg.font = Text::Trim (Text::ToWide (payload->find ("font")->str ()));
        }
        std::wstring error;
        const bool ok = cfg.Save (&error);
        std::string json = "{\"type\":\"saveSettingsResult\",\"id\":" + std::to_string (id);
        json += ",\"ok\":";
        json += ok ? "true" : "false";
        json += ",\"quality\":" + Q (cfg.quality);
        json += ",\"font\":" + Q (cfg.font);
        if (! ok)
            json += ",\"message\":" + Q (error);
        json += "}";
        PostJsonUtf8 (json);
        Log (std::wstring (L"event=saveSettings ok=") + (ok ? L"1" : L"0") + L" quality=" + SanitizeToken (cfg.quality) +
             L" font=" + SanitizeToken (cfg.font) + L" cookieSet=" + (cfg.cookie.empty () ? L"0" : L"1"));
    }
    else if (type == "getFonts")
    {
        const auto& fonts = FontList ();
        std::string json = "{\"type\":\"fontsResult\",\"id\":" + std::to_string (id) + ",\"payload\":{\"fonts\":[";
        for (size_t i = 0; i < fonts.size (); ++i)
        {
            if (i)
                json += ",";
            json += Q (fonts[i]);
        }
        json += "]}}";
        PostJsonUtf8 (json);
    }
    else if (type == "clearCache")
    {
        if (fetchRunning_ && ! workerDone_.load ())
        {
            std::string json = "{\"type\":\"clearCacheResult\",\"id\":" + std::to_string (id);
            json += ",\"ok\":false,\"removedFiles\":0,\"message\":" + Q (L"正在下载，请稍后再试") + "}";
            PostJsonUtf8 (json);
        }
        else
        {
            const int removed = Runtime::ClearCache ();
            std::string json = "{\"type\":\"clearCacheResult\",\"id\":" + std::to_string (id);
            json += ",\"ok\":true,\"removedFiles\":" + std::to_string (removed) + "}";
            PostJsonUtf8 (json);
            Log (L"event=clearCache removed=" + std::to_wstring (removed));
        }
    }
    else if (type == "resolve")
    {
        HandleResolve (msg, id);
    }
    else if (type == "cancel")
    {
        cancel_ = true;
        Log (L"event=cancel");
    }
    else if (type == "beginDrag")
    {
        HandleBeginDrag (PayloadString (payload, "path"), id);
    }
    else
    {
        Log (L"event=unknown type=" + SanitizeToken (Text::ToWide (type)));
    }
}

void EditorView::SendSettings ()
{
    const Config cfg = Config::Load ();
    const auto& fonts = FontList ();
    PostJsonUtf8 (SettingsJson (L"settings", false, -1, cfg, fonts));
    settingsSent_ = true;
    Log (L"event=settings-out quality=" + SanitizeToken (cfg.quality) + L" font=" + SanitizeToken (cfg.font) +
         L" fontCount=" + std::to_wstring (fonts.size ()) + L" cookieSet=" + (cfg.cookie.empty () ? L"0" : L"1"));
}

void EditorView::HandleResolve (const Json::Value& msg, int64_t id)
{
    if (fetchRunning_ && ! workerDone_.load ())
    {
        std::string json = "{\"type\":\"fetchResult\",\"id\":" + std::to_string (id);
        json += ",\"ok\":false,\"errorKind\":\"busy\",\"message\":" + Q (L"已有下载任务正在进行，请稍候") + "}";
        PostJsonUtf8 (json);
        return;
    }
    if (worker_.joinable ())
        worker_.join ();
    fetchRunning_ = false;
    workerDone_ = true;

    const Json::Value* payload = msg.find ("payload");
    const std::wstring text = PayloadString (payload, "text");
    if (Text::Trim (text).empty ())
    {
        std::string json = "{\"type\":\"fetchResult\",\"id\":" + std::to_string (id);
        json += ",\"ok\":false,\"errorKind\":\"parse\",\"message\":" + Q (L"请粘贴网易云音乐分享链接") + "}";
        PostJsonUtf8 (json);
        return;
    }

    cancel_ = false;
    workerDone_ = false;
    fetchRunning_ = true;
    fetchRequestId_ = id;
    const Config config = Config::Load ();
    Log (L"event=resolve-start id=" + std::to_wstring (id));
    worker_ = std::thread ([this, text, config, id] () { RunFetch (text, config, id); });
}

void EditorView::RunFetch (std::wstring text, Config config, int64_t id)
{
    auto progressState = std::make_shared<ProgressState> ();
    Fetch::Callbacks cb;
    cb.cancel = &cancel_;
    cb.onStage = [this, id] (const std::wstring& stage) {
        const std::string json = "{\"type\":\"fetchEvent\",\"id\":" + std::to_string (id) +
                                 ",\"event\":\"stage\",\"stage\":" + Q (stage) + "}";
        PostWorkerEvent (Text::ToWide (json));
    };
    cb.onProgress = [this, id, progressState] (uint64_t got, uint64_t total) {
        const int percent = total > 0 ? static_cast<int> ((got * 100) / total) : -1;
        if (percent == progressState->lastPercent)
            return;
        progressState->lastPercent = percent;
        const std::string json = "{\"type\":\"fetchEvent\",\"id\":" + std::to_string (id) +
                                 ",\"event\":\"progress\",\"got\":" + std::to_string (got) +
                                 ",\"total\":" + std::to_string (total) + "}";
        PostWorkerEvent (Text::ToWide (json));
    };
    Fetch::Result result = Fetch::Run (text, config, cb);
    PostWorkerEvent (Text::ToWide (FetchResultJson (id, result)));
    workerDone_ = true;
}

void EditorView::PostWorkerEvent (const std::wstring& json)
{
    HWND hwnd = childWnd_;
    if (! hwnd)
        return;
    auto* payload = new std::wstring (json);
    if (! PostMessageW (hwnd, kMsgWorkerEvent, 0, reinterpret_cast<LPARAM> (payload)))
        delete payload;
}

void EditorView::DrainWorkerMessages ()
{
    if (! childWnd_)
        return;
    MSG msg;
    while (PeekMessageW (&msg, childWnd_, kMsgWorkerEvent, kMsgWorkerEvent, PM_REMOVE))
        delete reinterpret_cast<std::wstring*> (msg.lParam);
}

void EditorView::OnWorkerEvent (const std::wstring& json)
{
    if (json.find (L"\"type\":\"fetchResult\"") != std::wstring::npos)
    {
        fetchRunning_ = false;
        fetchRequestId_ = -1;
        Json::Value v;
        bool ok = false;
        if (Json::Parse (Text::ToUtf8 (json), v))
            ok = BoolField (v, "ok", false);
        Log (std::wstring (L"event=fetchResult ok=") + (ok ? L"1" : L"0"));
    }
    PostJson (json);
}

void EditorView::HandleBeginDrag (const std::wstring& rawPath, int64_t id)
{
    std::error_code ec;
    const Path path (rawPath);
    if (rawPath.empty () || ! std::filesystem::exists (path, ec) || ! std::filesystem::is_regular_file (path, ec))
    {
        Log (L"event=drag-rejected reason=missing");
        PostJsonUtf8 (DragResultJson (id, false, 0, L"音频文件不存在，请先解析并下载曲目"));
        return;
    }

    const Path cacheRoot = std::filesystem::weakly_canonical (Runtime::CacheDir (), ec);
    ec.clear ();
    const Path filePath = std::filesystem::weakly_canonical (path, ec);
    const std::wstring rootLower = Text::ToLower (cacheRoot.wstring ());
    const std::wstring fileLower = Text::ToLower (filePath.wstring ());
    const bool inside =
        ! rootLower.empty () && fileLower.size () > rootLower.size () &&
        fileLower.compare (0, rootLower.size (), rootLower) == 0 &&
        (fileLower[rootLower.size ()] == L'\\' || fileLower[rootLower.size ()] == L'/');
    if (! inside)
    {
        Log (L"event=drag-rejected reason=outside-cache");
        PostJsonUtf8 (DragResultJson (id, false, 0, L"仅允许拖拽缓存目录中的音频文件"));
        return;
    }

    const std::wstring finalPath = filePath.wstring ();
    Log (L"event=drag-start file=" + SanitizeToken (filePath.filename ().wstring ()));
    DWORD effect = 0;
    const HRESULT hr = Drag::DoDragFiles ({finalPath}, &effect);
    Log (std::wstring (L"event=drag-end hr=0x") + Hex (static_cast<unsigned long> (hr)) + L" effect=" +
         std::to_wstring (effect));
    const bool dropped = hr == DRAGDROP_S_DROP;
    PostJsonUtf8 (DragResultJson (id, dropped, effect, dropped ? L"" : L"拖拽已取消"));
}

} // namespace Netmusic
