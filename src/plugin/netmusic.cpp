#include "netmusic.h"

#include "projectstate.h"
#include "ui/editor.h"

#include "pluginterfaces/vst/vstspeaker.h"

#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace Netmusic {

Plugin::Plugin () : projectState_ (std::make_shared<ProjectStateStore> ()) {}
Plugin::~Plugin () = default;

FUnknown* Plugin::createInstance (void* /*context*/)
{
    // Single component effect: one object is both the component and the controller.
    return static_cast<IAudioProcessor*> (new Plugin ());
}

tresult PLUGIN_API Plugin::initialize (FUnknown* context)
{
    tresult result = SingleComponentEffect::initialize (context);
    if (result != kResultOk)
        return result;

    // 2-in / 2-out pass-through. The host treats this as a VST3 effect.
    addAudioInput (STR16 ("Stereo In"), SpeakerArr::kStereo);
    addAudioOutput (STR16 ("Stereo Out"), SpeakerArr::kStereo);
    inputBusActive_.store (true, std::memory_order_relaxed);
    return result;
}

tresult PLUGIN_API Plugin::terminate ()
{
    return SingleComponentEffect::terminate ();
}

tresult PLUGIN_API Plugin::canProcessSampleSize (int32 symbolicSampleSize)
{
    return (symbolicSampleSize == kSample32 || symbolicSampleSize == kSample64) ? kResultTrue
                                                                               : kResultFalse;
}

tresult PLUGIN_API Plugin::activateBus (MediaType type, BusDirection dir, int32 index, TBool state)
{
    const tresult r = SingleComponentEffect::activateBus (type, dir, index, state);
    if (r == kResultOk && type == kAudio && dir == kInput && index == 0)
        inputBusActive_.store (state != 0, std::memory_order_relaxed);
    return r;
}

tresult PLUGIN_API Plugin::setBusArrangements (SpeakerArrangement* inputs, int32 numIns,
                                               SpeakerArrangement* outputs, int32 numOuts)
{
    // Only a single stereo input + single stereo output arrangement is supported. Reject any
    // mismatch (0-bus, null pointer array, mono/multichannel or extra channels) without touching
    // the existing AudioBus configurations.
    if (! inputs || ! outputs || numIns != 1 || numOuts != 1 || inputs[0] != SpeakerArr::kStereo ||
        outputs[0] != SpeakerArr::kStereo)
        return kResultFalse;
    return SingleComponentEffect::setBusArrangements (inputs, numIns, outputs, numOuts);
}

tresult PLUGIN_API Plugin::process (ProcessData& data)
{
    // Audio thread contract: no heap allocation, no locks, no touching project/UI state.
    if (data.numSamples < 0)
        return kResultFalse;
    if (data.numOutputs <= 0 || ! data.outputs)
        return kResultOk;
    if (data.symbolicSampleSize != kSample32 && data.symbolicSampleSize != kSample64)
        return kResultFalse;

    const bool is64 = data.symbolicSampleSize == kSample64;
    const size_t bytesPerSample = is64 ? sizeof (double) : sizeof (float);
    const size_t bytes = static_cast<size_t> (data.numSamples) * bytesPerSample;
    const bool inputBusUsable = data.numInputs > 0 && data.inputs != nullptr &&
                                inputBusActive_.load (std::memory_order_relaxed);

    for (int32 ob = 0; ob < data.numOutputs; ++ob)
    {
        AudioBusBuffers& outBus = data.outputs[ob];
        void** out = is64 ? reinterpret_cast<void**> (outBus.channelBuffers64)
                          : reinterpret_cast<void**> (outBus.channelBuffers32);
        AudioBusBuffers* inBus = (inputBusUsable && ob < data.numInputs) ? &data.inputs[ob] : nullptr;
        void** in = inBus ? (is64 ? reinterpret_cast<void**> (inBus->channelBuffers64)
                                  : reinterpret_cast<void**> (inBus->channelBuffers32))
                          : nullptr;

        uint64 outSilenceFlags = 0;
        for (int32 ch = 0; ch < outBus.numChannels; ++ch)
        {
            void* dst = out ? out[ch] : nullptr;
            const bool bitRep = ch < 64;
            const uint64 bit = bitRep ? (uint64 (1) << ch) : 0;
            bool copied = false;
            if (dst && inBus && in && ch < inBus->numChannels)
            {
                const bool inputSilent = bitRep && (inBus->silenceFlags & bit) != 0;
                void* src = in[ch];
                if (src && ! inputSilent)
                {
                    if (dst != src && bytes > 0)
                        std::memmove (dst, src, bytes);
                    copied = true;
                }
            }
            if (! copied)
            {
                if (dst && bytes > 0)
                    std::memset (dst, 0, bytes);
                if (bitRep)
                    outSilenceFlags |= bit; // channel written as silence (or has no writable buffer)
            }
        }
        outBus.silenceFlags = outSilenceFlags;
    }
    return kResultOk;
}

IPlugView* PLUGIN_API Plugin::createView (FIDString name)
{
    // Hosts request the default editor with nullptr, ViewType::kEditor ("editor") or our
    // own "view" name; accept all of them so FL Studio's Fruity Wrapper can embed the UI.
    if (name && *name && std::strcmp (name, "view") != 0 && std::strcmp (name, "editor") != 0)
        return nullptr;
    return new EditorView (projectState_);
}

tresult PLUGIN_API Plugin::getState (IBStream* state)
{
    try
    {
        return WriteProjectState (state, projectState_->Snapshot ());
    }
    catch (...)
    {
        return kResultFalse; // never let a C++ exception cross the COM boundary
    }
}

tresult PLUGIN_API Plugin::setState (IBStream* state)
{
    try
    {
        ProjectState parsed;
        const tresult r = ReadProjectState (state, parsed);
        if (r != kResultOk)
            return r;
        projectState_->ReplaceFromHost (parsed);
        return kResultOk;
    }
    catch (...)
    {
        return kResultFalse;
    }
}

tresult PLUGIN_API Plugin::setComponentState (IBStream* state)
{
    return setState (state);
}

tresult PLUGIN_API Plugin::setEditorState (IBStream* state)
{
    return setState (state);
}

tresult PLUGIN_API Plugin::getEditorState (IBStream* state)
{
    return getState (state);
}

} // namespace Netmusic
