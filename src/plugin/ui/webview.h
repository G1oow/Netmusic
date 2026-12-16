// WebView2 host: creates the controller inside a parent HWND, loads the UI folder and
// exchanges JSON messages with the page (window.chrome.webview).
#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

namespace Netmusic {

struct WebViewCallbacks
{
    std::function<void ()> onCreated;
    std::function<void (const std::wstring& json)> onMessage;
    std::function<void (bool ok, int status, const std::wstring& detail)> onNavigationCompleted;
    std::function<void (const std::wstring& message)> onError;
};

class WebViewHost : public std::enable_shared_from_this<WebViewHost>
{
public:
    static std::shared_ptr<WebViewHost> Create (HWND parent, const std::wstring& uiFolder,
                                                const std::wstring& userDataFolder,
                                                WebViewCallbacks callbacks);
    ~WebViewHost ();

    WebViewHost (const WebViewHost&) = delete;
    WebViewHost& operator= (const WebViewHost&) = delete;

    bool IsReady () const;
    std::wstring Error () const;
    std::wstring BrowserVersion () const;

    void SetCallbacks (WebViewCallbacks callbacks);
    void PostJson (const std::wstring& json);
    void Resize (int width, int height);
    void Focus ();
    void Close ();

private:
    WebViewHost ();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace Netmusic
