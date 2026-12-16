#include "netmusic.h"

#include "ui/editor.h"

#include "base/source/fstreamer.h"
#include "pluginterfaces/vst/vstspeaker.h"
#include "public.sdk/source/vst/vstaudioprocessoralgo.h"

#include <algorithm>
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace Netmusic {

namespace {
constexpr int32 kStateVersion = 1;
}

Plugin::Plugin () {}
Plugin::~Plugin () {}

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

tresult PLUGIN_API Plugin::process (ProcessData& data)
{
    if (data.numInputs == 0 || data.numOutputs == 0)
        return kResultOk;

    const int32 numChannels = std::min (data.inputs[0].numChannels, data.outputs[0].numChannels);
    const size_t bytesPerSample =
        processSetup.symbolicSampleSize == kSample64 ? sizeof (double) : sizeof (float);
    const size_t bytes = static_cast<size_t> (data.numSamples) * bytesPerSample;

    void** in = getChannelBuffersPointer (processSetup, data.inputs[0]);
    void** out = getChannelBuffersPointer (processSetup, data.outputs[0]);

    // Silent input: zero the outputs and forward the silence flags.
    if (data.inputs[0].silenceFlags == getChannelMask (data.inputs[0].numChannels))
    {
        data.outputs[0].silenceFlags = data.inputs[0].silenceFlags;
        for (int32 i = 0; i < data.outputs[0].numChannels; ++i)
            if (out[i])
                std::memset (out[i], 0, bytes);
        return kResultOk;
    }

    data.outputs[0].silenceFlags = 0;
    for (int32 i = 0; i < numChannels; ++i)
        if (in[i] && out[i] && in[i] != out[i])
            std::memmove (out[i], in[i], bytes);
    for (int32 i = numChannels; i < data.outputs[0].numChannels; ++i)
        if (out[i])
            std::memset (out[i], 0, bytes);
    return kResultOk;
}

IPlugView* PLUGIN_API Plugin::createView (FIDString name)
{
    // Hosts request the default editor with nullptr, ViewType::kEditor ("editor") or our
    // own "view" name; accept all of them so FL Studio's Fruity Wrapper can embed the UI.
    if (name && *name && std::strcmp (name, "view") != 0 && std::strcmp (name, "editor") != 0)
        return nullptr;
    return new EditorView ();
}

tresult PLUGIN_API Plugin::getState (IBStream* state)
{
    if (!state)
        return kInvalidArgument;
    IBStreamer streamer (state, kLittleEndian);
    if (!streamer.writeInt32 (kStateVersion))
        return kResultFalse;
    return kResultOk;
}

tresult PLUGIN_API Plugin::setState (IBStream* state)
{
    if (!state)
        return kInvalidArgument;
    IBStreamer streamer (state, kLittleEndian);
    int32 version = 0;
    streamer.readInt32 (version);
    return kResultOk;
}

} // namespace Netmusic
