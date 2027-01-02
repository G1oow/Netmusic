#include "editor.h"

#include "nativeui.h"
#include "runtime.h"
#include "text.h"

#include <objbase.h>

#include <algorithm>
#include <cwchar>
#include <cstring>
#include <filesystem>
#include <string>

namespace Netmusic {

namespace {

std::wstring Hex (unsigned long value)
{
    wchar_t buf[16];
    std::swprintf (buf, 16, L"%08lX", value);
    return std::wstring (buf);
}

} // namespace

EditorView::EditorView (std::shared_ptr<ProjectStateStore> projectState) : projectState_ (std::move (projectState))
{
    wchar_t buf[4096];
    const DWORD n = GetEnvironmentVariableW (L"NETMUSIC_BRIDGE_LOG", buf, static_cast<DWORD> (sizeof buf / sizeof buf[0]));
    if (n > 0 && n < sizeof buf / sizeof buf[0])
        logPath_.assign (buf, n);
    rect = {0, 0, kDefaultWidth, kDefaultHeight};
}

EditorView::~EditorView ()
{
    if (ui_ || comInitialized_)
        removed ();
}

void EditorView::Log (const std::wstring& line)
{
    if (line.empty ())
        return;
    std::wstring path = logPath_;
    if (path.empty ())
    {
        const Path dataDir = Runtime::DataDir ();
        if (dataDir.empty ())
            return;
        std::error_code ec;
        const Path logDir = dataDir / L"logs";
        std::filesystem::create_directories (logDir, ec);
        path = (logDir / L"plugin.log").wstring ();
    }
    const std::string utf8 = Text::ToUtf8 (line) + "\n";
    HANDLE file = CreateFileW (path.c_str (), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile (file, utf8.data (), static_cast<DWORD> (utf8.size ()), &written, nullptr);
    CloseHandle (file);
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
    if (ui_)
        return Steinberg::kResultOk;

    Log (L"event=attached-enter hwnd=" +
         Hex (static_cast<unsigned long> (reinterpret_cast<uintptr_t> (parent) & 0xFFFFFFFFu)));
    const HRESULT coHr = CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED (coHr))
        comInitialized_ = true;
    Log (std::wstring (L"event=com hr=0x") + Hex (static_cast<unsigned long> (coHr)));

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

    ui_.reset (new NativeUi ([this] (const std::wstring& line) { Log (line); },
                             [this] () { OnNativeDestroyed (); }, projectState_));
    if (! ui_->Create (parentHwnd, width, height))
    {
        Log (L"event=native-error attached-failed");
        ui_.reset ();
        if (comInitialized_)
        {
            CoUninitialize ();
            comInitialized_ = false;
        }
        return Steinberg::kResultFalse;
    }
    systemWindow = parent;
    Log (L"event=attached size=" + std::to_wstring (width) + L"x" + std::to_wstring (height));
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API EditorView::removed ()
{
    if (deferredRemoved_)
        return Steinberg::kResultOk;
    if (ui_ && ! ui_->Destroy ())
    {
        // The host re-entered removed() while an OLE drag modal loop was still on the stack.
        // Keep the UI alive until DoDragDrop returns and writes its state back; the callback
        // below then performs the single teardown and CoUninitialize. Hold a self reference so
        // a following host release() cannot destroy this view while the drag frame is active.
        deferredRemoved_ = true;
        if (! selfRefHeld_)
        {
            addRef ();
            selfRefHeld_ = true;
        }
        return Steinberg::kResultOk;
    }
    if (ui_)
        ui_.reset ();
    systemWindow = nullptr;
    Log (L"event=detached");
    if (comInitialized_)
    {
        CoUninitialize ();
        comInitialized_ = false;
    }
    return Steinberg::kResultOk;
}

void EditorView::OnNativeDestroyed ()
{
    if (! deferredRemoved_)
        return;
    deferredRemoved_ = false;
    ui_.reset ();
    systemWindow = nullptr;
    Log (L"event=detached");
    if (comInitialized_)
    {
        CoUninitialize ();
        comInitialized_ = false;
    }
    if (selfRefHeld_)
    {
        selfRefHeld_ = false;
        release (); // may delete this; no member access after
    }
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
    if (ui_)
        ui_->Resize (width, height);
    if (width != lastWidth_ || height != lastHeight_)
    {
        lastWidth_ = width;
        lastHeight_ = height;
        Log (L"event=onSize w=" + std::to_wstring (width) + L" h=" + std::to_wstring (height));
    }
    *newSize = r;
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API EditorView::onFocus (Steinberg::TBool state)
{
    if (state && ui_)
        ui_->Focus ();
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

} // namespace Netmusic
