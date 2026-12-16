#include "webview.h"

#include "runtime.h"
#include "text.h"

#include "WebView2.h"

#include <objbase.h>

#include <atomic>
#include <cwchar>
#include <filesystem>
#include <string>
#include <utility>

namespace Netmusic {

namespace {

template <typename T>
class ComPtr
{
public:
    ComPtr () = default;
    ~ComPtr () { Reset (); }
    ComPtr (const ComPtr&) = delete;
    ComPtr& operator= (const ComPtr&) = delete;

    T* Get () const { return ptr_; }
    T* operator-> () const { return ptr_; }
    explicit operator bool () const { return ptr_ != nullptr; }

    // Takes ownership of an already AddRef'ed pointer.
    void Reset (T* p = nullptr)
    {
        if (ptr_)
            ptr_->Release ();
        ptr_ = p;
    }

private:
    T* ptr_ = nullptr;
};

std::wstring Hex (unsigned long value)
{
    wchar_t buf[16];
    std::swprintf (buf, 16, L"%08lX", value);
    return std::wstring (buf);
}

template <typename Interface, typename Fn>
class ComCallbackBase : public Interface
{
public:
    ComCallbackBase (const IID& iid, Fn fn) : iid_ (iid), fn_ (std::move (fn)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface (REFIID riid, void** ppv) override
    {
        if (! ppv)
            return E_POINTER;
        if (riid == __uuidof (IUnknown) || riid == iid_)
        {
            *ppv = static_cast<Interface*> (this);
            AddRef ();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef () override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release () override
    {
        const ULONG n = --refs_;
        if (n == 0)
            delete this;
        return n;
    }

protected:
    IID iid_ {};
    Fn fn_;

private:
    std::atomic<ULONG> refs_ {1};
};

using EnvFn = std::function<void (HRESULT, ICoreWebView2Environment*)>;
class EnvCompleted final : public ComCallbackBase<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, EnvFn>
{
public:
    explicit EnvCompleted (EnvFn fn)
        : ComCallbackBase (__uuidof (ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler), std::move (fn))
    {
    }
    HRESULT STDMETHODCALLTYPE Invoke (HRESULT errorCode, ICoreWebView2Environment* result) override
    {
        fn_ (errorCode, result);
        return S_OK;
    }
};

using ControllerFn = std::function<void (HRESULT, ICoreWebView2Controller*)>;
class ControllerCompleted final
    : public ComCallbackBase<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, ControllerFn>
{
public:
    explicit ControllerCompleted (ControllerFn fn)
        : ComCallbackBase (__uuidof (ICoreWebView2CreateCoreWebView2ControllerCompletedHandler), std::move (fn))
    {
    }
    HRESULT STDMETHODCALLTYPE Invoke (HRESULT errorCode, ICoreWebView2Controller* result) override
    {
        fn_ (errorCode, result);
        return S_OK;
    }
};

using MessageFn = std::function<void (ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*)>;
class MessageReceived final
    : public ComCallbackBase<ICoreWebView2WebMessageReceivedEventHandler, MessageFn>
{
public:
    explicit MessageReceived (MessageFn fn)
        : ComCallbackBase (__uuidof (ICoreWebView2WebMessageReceivedEventHandler), std::move (fn))
    {
    }
    HRESULT STDMETHODCALLTYPE Invoke (ICoreWebView2* sender, ICoreWebView2WebMessageReceivedEventArgs* args) override
    {
        fn_ (sender, args);
        return S_OK;
    }
};

using NavFn = std::function<void (ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*)>;
class NavigationCompleted final
    : public ComCallbackBase<ICoreWebView2NavigationCompletedEventHandler, NavFn>
{
public:
    explicit NavigationCompleted (NavFn fn)
        : ComCallbackBase (__uuidof (ICoreWebView2NavigationCompletedEventHandler), std::move (fn))
    {
    }
    HRESULT STDMETHODCALLTYPE Invoke (ICoreWebView2* sender, ICoreWebView2NavigationCompletedEventArgs* args) override
    {
        fn_ (sender, args);
        return S_OK;
    }
};

using CreateEnvFn = HRESULT (STDMETHODCALLTYPE*) (PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
                                                 ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
using BrowserVersionFn = HRESULT (STDMETHODCALLTYPE*) (PCWSTR, LPWSTR*);

std::wstring FileUrlFor (const Path& file)
{
    const std::string utf8 = Text::ToUtf8 (file.lexically_normal ().generic_wstring ());
    static const char* kHex = "0123456789ABCDEF";
    std::string out = "file:///";
    for (unsigned char c : utf8)
    {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                                c == '-' || c == '_' || c == '.' || c == '~' || c == '/' || c == ':';
        if (unreserved)
        {
            out.push_back (static_cast<char> (c));
        }
        else
        {
            out.push_back ('%');
            out.push_back (kHex[(c >> 4) & 0xF]);
            out.push_back (kHex[c & 0xF]);
        }
    }
    return Text::ToWide (out);
}

constexpr wchar_t kVirtualHost[] = L"netmusic.local";

} // namespace

struct WebViewHost::Impl
{
    HWND parent = nullptr;
    std::wstring uiFolder;
    std::wstring userDataFolder;
    WebViewCallbacks callbacks;
    std::wstring error;
    std::wstring browserVersion;
    HMODULE loader = nullptr;
    ComPtr<ICoreWebView2Environment> env;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview;
    EventRegistrationToken messageToken {};
    EventRegistrationToken navigationToken {};
    bool messageTokenSet = false;
    bool navigationTokenSet = false;
    bool ready = false;
    bool closed = false;
    int width = 0;
    int height = 0;

    void Fail (const std::wstring& message)
    {
        if (error.empty ())
            error = message;
        auto cb = callbacks.onError;
        if (cb)
            cb (message);
    }

    bool LoadLoader ()
    {
        if (loader)
            return true;
        const Path dir = Runtime::ModuleDir ();
        if (! dir.empty ())
        {
            const Path dll = dir / L"WebView2Loader.dll";
            std::error_code ec;
            if (std::filesystem::exists (dll, ec))
                loader = LoadLibraryW (dll.c_str ());
        }
        if (! loader)
            loader = LoadLibraryW (L"WebView2Loader.dll");
        if (! loader)
        {
            Fail (L"无法加载 WebView2Loader.dll（应位于插件目录）：错误 " + std::to_wstring (GetLastError ()));
            return false;
        }
        return true;
    }

    void Start (std::shared_ptr<WebViewHost> self)
    {
        if (closed)
            return;
        if (! parent || ! IsWindow (parent))
        {
            Fail (L"无效的父窗口句柄");
            return;
        }
        if (! LoadLoader ())
            return;

        auto createEnv = reinterpret_cast<CreateEnvFn> (
            reinterpret_cast<void*> (GetProcAddress (loader, "CreateCoreWebView2EnvironmentWithOptions")));
        if (! createEnv)
        {
            Fail (L"WebView2Loader.dll 缺少 CreateCoreWebView2EnvironmentWithOptions");
            return;
        }
        if (auto getVersion = reinterpret_cast<BrowserVersionFn> (
                reinterpret_cast<void*> (GetProcAddress (loader, "GetAvailableCoreWebView2BrowserVersionString"))))
        {
            PWSTR ver = nullptr;
            if (SUCCEEDED (getVersion (nullptr, &ver)) && ver)
            {
                browserVersion = ver;
                CoTaskMemFree (ver);
            }
        }

        std::error_code ec;
        if (! userDataFolder.empty ())
            std::filesystem::create_directories (userDataFolder, ec);

        auto* handler = new EnvCompleted ([this, self] (HRESULT hr, ICoreWebView2Environment* result) {
            OnEnvironmentCreated (self, hr, result);
        });
        const HRESULT hr = createEnv (nullptr, userDataFolder.empty () ? nullptr : userDataFolder.c_str (), nullptr,
                                      handler);
        handler->Release ();
        if (FAILED (hr))
            Fail (L"创建 WebView2 环境失败：0x" + Hex (static_cast<unsigned long> (hr)));
    }

    void OnEnvironmentCreated (std::shared_ptr<WebViewHost> self, HRESULT hr, ICoreWebView2Environment* result)
    {
        if (closed)
            return;
        if (FAILED (hr) || ! result)
        {
            Fail (L"WebView2 环境创建失败：0x" + Hex (static_cast<unsigned long> (hr)));
            return;
        }
        result->AddRef ();
        env.Reset (result);

        auto* handler = new ControllerCompleted ([this, self] (HRESULT hr2, ICoreWebView2Controller* ctrl) {
            OnControllerCreated (self, hr2, ctrl);
        });
        const HRESULT hr2 = env->CreateCoreWebView2Controller (parent, handler);
        handler->Release ();
        if (FAILED (hr2))
            Fail (L"创建 WebView2 控制器失败：0x" + Hex (static_cast<unsigned long> (hr2)));
    }

    void OnControllerCreated (std::shared_ptr<WebViewHost> self, HRESULT hr, ICoreWebView2Controller* ctrl)
    {
        if (closed)
        {
            if (ctrl && SUCCEEDED (hr))
                ctrl->Close ();
            return;
        }
        if (FAILED (hr) || ! ctrl)
        {
            Fail (L"WebView2 控制器创建失败：0x" + Hex (static_cast<unsigned long> (hr)));
            return;
        }
        ctrl->AddRef ();
        controller.Reset (ctrl);

        ICoreWebView2* wv = nullptr;
        if (FAILED (controller->get_CoreWebView2 (&wv)) || ! wv)
        {
            Fail (L"获取 ICoreWebView2 失败");
            return;
        }
        webview.Reset (wv);

        ConfigureSettings ();
        ConfigureBackground ();

        auto* msgHandler = new MessageReceived ([this] (ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) {
            OnWebMessage (args);
        });
        if (SUCCEEDED (webview->add_WebMessageReceived (msgHandler, &messageToken)))
            messageTokenSet = true;
        msgHandler->Release ();

        auto* navHandler = new NavigationCompleted (
            [this] (ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) { OnNavigationCompleted (args); });
        if (SUCCEEDED (webview->add_NavigationCompleted (navHandler, &navigationToken)))
            navigationTokenSet = true;
        navHandler->Release ();

        if (width > 0 && height > 0)
            controller->put_Bounds (RECT {0, 0, width, height});
        controller->put_IsVisible (TRUE);

        bool mapped = false;
        ICoreWebView2_3* wv3 = nullptr;
        if (SUCCEEDED (webview->QueryInterface (__uuidof (ICoreWebView2_3), reinterpret_cast<void**> (&wv3))) && wv3)
        {
            if (! uiFolder.empty () &&
                SUCCEEDED (wv3->SetVirtualHostNameToFolderMapping (kVirtualHost, uiFolder.c_str (),
                                                                   COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW)))
                mapped = true;
            wv3->Release ();
        }
        if (mapped)
        {
            webview->Navigate (L"https://netmusic.local/index.html");
        }
        else if (! uiFolder.empty ())
        {
            const std::wstring url = FileUrlFor (Path (uiFolder) / L"index.html");
            webview->Navigate (url.c_str ());
        }
        else
        {
            Fail (L"未找到 UI 目录");
            return;
        }

        ready = true;
        auto cb = callbacks.onCreated;
        if (cb)
            cb ();
    }

    void ConfigureSettings ()
    {
        ICoreWebView2Settings* settings = nullptr;
        if (FAILED (webview->get_Settings (&settings)) || ! settings)
            return;
        settings->put_IsWebMessageEnabled (TRUE);
        settings->put_IsScriptEnabled (TRUE);
        settings->put_IsStatusBarEnabled (FALSE);
        settings->put_AreDefaultContextMenusEnabled (FALSE);
        settings->put_AreDevToolsEnabled (FALSE);
        settings->put_IsZoomControlEnabled (FALSE);
        ICoreWebView2Settings3* s3 = nullptr;
        if (SUCCEEDED (settings->QueryInterface (__uuidof (ICoreWebView2Settings3), reinterpret_cast<void**> (&s3))) && s3)
        {
            s3->put_AreBrowserAcceleratorKeysEnabled (FALSE);
            s3->Release ();
        }
        settings->Release ();
    }

    void ConfigureBackground ()
    {
        ICoreWebView2Controller2* c2 = nullptr;
        if (SUCCEEDED (controller->QueryInterface (__uuidof (ICoreWebView2Controller2), reinterpret_cast<void**> (&c2))) &&
            c2)
        {
            const COREWEBVIEW2_COLOR black {255, 0, 0, 0}; // A,R,G,B = opaque black (AMOLED)
            c2->put_DefaultBackgroundColor (black);
            c2->Release ();
        }
    }

    void OnWebMessage (ICoreWebView2WebMessageReceivedEventArgs* args)
    {
        if (! args)
            return;
        LPWSTR raw = nullptr;
        if (FAILED (args->get_WebMessageAsJson (&raw)) || ! raw)
            return;
        std::wstring text (raw);
        CoTaskMemFree (raw);
        auto cb = callbacks.onMessage;
        if (cb)
            cb (text);
    }

    void OnNavigationCompleted (ICoreWebView2NavigationCompletedEventArgs* args)
    {
        BOOL success = FALSE;
        COREWEBVIEW2_WEB_ERROR_STATUS status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
        if (args)
        {
            args->get_IsSuccess (&success);
            args->get_WebErrorStatus (&status);
        }
        auto cb = callbacks.onNavigationCompleted;
        if (cb)
            cb (success != FALSE, static_cast<int> (status), std::wstring ());
    }

    void Close ()
    {
        if (closed)
            return;
        closed = true;
        ready = false;
        if (webview)
        {
            if (messageTokenSet)
                webview->remove_WebMessageReceived (messageToken);
            if (navigationTokenSet)
                webview->remove_NavigationCompleted (navigationToken);
            messageTokenSet = false;
            navigationTokenSet = false;
        }
        if (controller)
            controller->Close ();
        webview.Reset ();
        controller.Reset ();
        env.Reset ();
        callbacks = {};
    }
};

WebViewHost::WebViewHost () : impl_ (new Impl ()) {}

WebViewHost::~WebViewHost ()
{
    Close ();
}

std::shared_ptr<WebViewHost> WebViewHost::Create (HWND parent, const std::wstring& uiFolder,
                                                  const std::wstring& userDataFolder, WebViewCallbacks callbacks)
{
    auto host = std::shared_ptr<WebViewHost> (new WebViewHost ());
    host->impl_->parent = parent;
    host->impl_->uiFolder = uiFolder;
    host->impl_->userDataFolder = userDataFolder;
    host->impl_->callbacks = std::move (callbacks);
    host->impl_->Start (host);
    return host;
}

bool WebViewHost::IsReady () const
{
    return impl_->ready && ! impl_->closed;
}

std::wstring WebViewHost::Error () const
{
    return impl_->error;
}

std::wstring WebViewHost::BrowserVersion () const
{
    return impl_->browserVersion;
}

void WebViewHost::SetCallbacks (WebViewCallbacks callbacks)
{
    impl_->callbacks = std::move (callbacks);
}

void WebViewHost::PostJson (const std::wstring& json)
{
    if (! impl_->ready || impl_->closed || ! impl_->webview || json.empty ())
        return;
    impl_->webview->PostWebMessageAsJson (json.c_str ());
}

void WebViewHost::Resize (int width, int height)
{
    impl_->width = width;
    impl_->height = height;
    if (! impl_->closed && impl_->controller && width > 0 && height > 0)
        impl_->controller->put_Bounds (RECT {0, 0, width, height});
}

void WebViewHost::Focus ()
{
    if (! impl_->closed && impl_->controller)
        impl_->controller->MoveFocus (COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void WebViewHost::Close ()
{
    impl_->Close ();
}

} // namespace Netmusic
