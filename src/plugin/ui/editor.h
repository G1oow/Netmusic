// IPlugView implementation: hosts the WebView2 UI inside a child HWND and bridges the
// JSON protocol between the page and the plugin backend.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "public.sdk/source/common/pluginview.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace Netmusic {

class WebViewHost;
struct Config;
namespace Json { struct Value; }

class EditorView final : public Steinberg::CPluginView
{
public:
    static constexpr int kMinWidth = 560;
    static constexpr int kMinHeight = 460;
    static constexpr int kDefaultWidth = 760;
    static constexpr int kDefaultHeight = 560;

    EditorView ();
    ~EditorView () override;

    //--- from IPlugView (via CPluginView) ---------------------------------------
    Steinberg::tresult PLUGIN_API isPlatformTypeSupported (Steinberg::FIDString type) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API attached (void* parent, Steinberg::FIDString type) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API removed () SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API getSize (Steinberg::ViewRect* size) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API onSize (Steinberg::ViewRect* newSize) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API onFocus (Steinberg::TBool state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API canResize () SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API checkSizeConstraint (Steinberg::ViewRect* rect) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setFrame (Steinberg::IPlugFrame* frame) SMTG_OVERRIDE;

private:
    static LRESULT CALLBACK ChildWndProc (HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void HandleMessage (const std::wstring& json);
    void OnWorkerEvent (const std::wstring& json);
    void PostJson (const std::wstring& json);
    void PostJsonUtf8 (const std::string& utf8);
    void SendSettings ();
    void HandleResolve (const Json::Value& msg, int64_t id);
    void HandleBeginDrag (const std::wstring& path, int64_t id);
    void RunFetch (std::wstring text, Config config, int64_t id);
    void PostWorkerEvent (const std::wstring& json);
    void DrainWorkerMessages ();
    const std::vector<std::wstring>& FontList ();
    std::wstring UiFolder () const;
    void Log (const std::wstring& line);

    std::shared_ptr<WebViewHost> webview_;
    HWND childWnd_ = nullptr;
    std::wstring logPath_;
    std::vector<std::wstring> fonts_;
    bool fontsLoaded_ = false;
    bool readyReceived_ = false;
    bool settingsSent_ = false;
    bool settingsAckReceived_ = false;
    std::thread worker_;
    std::atomic<bool> cancel_ {false};
    std::atomic<bool> workerDone_ {true};
    bool fetchRunning_ = false;
    int64_t fetchRequestId_ = -1;
};

} // namespace Netmusic
