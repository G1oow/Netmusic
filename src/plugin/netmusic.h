// Netmusic VST3 — combined processor + edit controller (single component effect).
#pragma once

#include "public.sdk/source/vst/vstsinglecomponenteffect.h"

#include <atomic>
#include <memory>

namespace Netmusic {

class ProjectStateStore;

// Audio pass-through effect: the plugin never alters audio, it only hosts the
// native UI that resolves Netease share links and exposes a drag source.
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
    Steinberg::tresult PLUGIN_API activateBus (Steinberg::Vst::MediaType type,
                                               Steinberg::Vst::BusDirection dir, Steinberg::int32 index,
                                               Steinberg::TBool state) SMTG_OVERRIDE;

    //--- from IEditController (vtable slots renamed by vstsinglecomponenteffect.h) ---
    Steinberg::tresult PLUGIN_API setComponentState (Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setEditorState (Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API getEditorState (Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::IPlugView* PLUGIN_API createView (Steinberg::FIDString name) SMTG_OVERRIDE;

    //--- from IAudioProcessor -------------------------------------------------
    Steinberg::tresult PLUGIN_API setBusArrangements (Steinberg::Vst::SpeakerArrangement* inputs,
                                                      Steinberg::int32 numIns,
                                                      Steinberg::Vst::SpeakerArrangement* outputs,
                                                      Steinberg::int32 numOuts) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API canProcessSampleSize (Steinberg::int32 symbolicSampleSize) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API process (Steinberg::Vst::ProcessData& data) SMTG_OVERRIDE;

private:
    std::shared_ptr<ProjectStateStore> projectState_;
    std::atomic<bool> inputBusActive_ {true};
};

} // namespace Netmusic
