// Native (Direct2D / DirectWrite / WIC) frontend hosted in a child HWND of the editor view.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <functional>
#include <memory>
#include <string>

namespace Netmusic {

class ProjectStateStore;

class NativeUi
{
public:
    explicit NativeUi (std::function<void (const std::wstring&)> logger,
                       std::function<void ()> onDestroyed = {},
                       std::shared_ptr<ProjectStateStore> projectStore = nullptr);
    ~NativeUi ();

    NativeUi (const NativeUi&) = delete;
    NativeUi& operator= (const NativeUi&) = delete;

    // Creates the child window inside parent and initializes UI state.
    bool Create (HWND parent, int widthPx, int heightPx);
    // Returns false while an OLE drag modal loop defers teardown; onDestroyed runs later.
    bool Destroy ();
    void Resize (int widthPx, int heightPx);
    void Focus ();
    HWND Hwnd () const;
    bool Ready () const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace Netmusic
