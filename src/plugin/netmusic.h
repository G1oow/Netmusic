// Netmusic VST3 — combined processor + edit controller (single component effect).
#pragma once

#include "public.sdk/source/vst/vstsinglecomponenteffect.h"

namespace Netmusic {

// Audio pass-through effect: the plugin never alters audio, it only hosts the
// WebView2 UI that resolves Netease share links and exposes a drag source.
class Plugin final : public Steinberg::Vst::SingleComponentEffect
{
public:
    Plugin ();
    ~Plugin () override;

    static Steinberg::FUnknown* createInstance (void* context);

    //--- from IComponent ------------------------------------------------------
    Steinberg::tresult PLUGIN_API initialize (Steinberg::FUnknown* context) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API terminate () SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setState (Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API getState (Steinberg::IBStream* state) SMTG_OVERRIDE;

    //--- from IEditController -------------------------------------------------
    Steinberg::IPlugView* PLUGIN_API createView (Steinberg::FIDString name) SMTG_OVERRIDE;

    //--- from IAudioProcessor -------------------------------------------------
    Steinberg::tresult PLUGIN_API canProcessSampleSize (Steinberg::int32 symbolicSampleSize) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API process (Steinberg::Vst::ProcessData& data) SMTG_OVERRIDE;
};

} // namespace Netmusic
