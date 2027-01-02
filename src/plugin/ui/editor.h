// IPlugView implementation: hosts the native Direct2D/DirectWrite UI in a child HWND.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "public.sdk/source/common/pluginview.h"

#include <memory>
#include <string>

namespace Netmusic {

class NativeUi;
class ProjectStateStore;

class EditorView final : public Steinberg::CPluginView
{
public:
    static constexpr int kMinWidth = 560;
    static constexpr int kMinHeight = 460;
    static constexpr int kDefaultWidth = 760;
    static constexpr int kDefaultHeight = 560;

    explicit EditorView (std::shared_ptr<ProjectStateStore> projectState = nullptr);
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
    void Log (const std::wstring& line);
    void OnNativeDestroyed ();

    std::wstring logPath_;
    bool comInitialized_ = false;
    bool deferredRemoved_ = false;
    bool selfRefHeld_ = false; // keeps this view alive across a deferred OLE drag teardown
    int lastWidth_ = -1;
    int lastHeight_ = -1;
    std::shared_ptr<ProjectStateStore> projectState_;
    // Declared last so a deferred teardown still sees logPath_ while shutting down.
    std::unique_ptr<NativeUi> ui_;
};

} // namespace Netmusic
