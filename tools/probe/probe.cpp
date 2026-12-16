// Smoke-test host: loads a VST3 bundle, checks the exported entry points, the
// plugin factory, class info, instantiation and the main interfaces.
#include "pluginterfaces/base/fplatform.h"
#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

using InitDllProc = bool (*) ();
using ExitDllProc = bool (*) ();
using GetFactoryProc = IPluginFactory* (*) ();

int gFailures = 0;

void check (bool ok, const char* what)
{
    if (!ok)
    {
        ++gFailures;
        std::printf ("  FAIL  %s\n", what);
    }
    else
    {
        std::printf ("  ok    %s\n", what);
    }
}

void printUid (const TUID uid)
{
    for (int i = 0; i < 16; ++i)
        std::printf ("%02X", static_cast<unsigned char> (uid[i]));
}

} // namespace

int main (int argc, char** argv)
{
    const char* path = argc > 1 ? argv[1] : "dist\\Netmusic.vst3\\Contents\\x86_64-win\\Netmusic.vst3";
    std::printf ("[probe] loading %s\n", path);

    HMODULE mod = LoadLibraryA (path);
    if (!mod)
    {
        std::printf ("  FAIL  LoadLibrary error %lu\n", GetLastError ());
        return 1;
    }

    auto initDll = reinterpret_cast<InitDllProc> (GetProcAddress (mod, "InitDll"));
    auto exitDll = reinterpret_cast<ExitDllProc> (GetProcAddress (mod, "ExitDll"));
    auto getFactory = reinterpret_cast<GetFactoryProc> (GetProcAddress (mod, "GetPluginFactory"));
    std::printf ("[probe] exports: InitDll=%p ExitDll=%p GetPluginFactory=%p\n",
                 reinterpret_cast<void*> (initDll), reinterpret_cast<void*> (exitDll),
                 reinterpret_cast<void*> (getFactory));
    if (!initDll || !exitDll || !getFactory)
    {
        std::printf ("  FAIL  missing entry point(s)\n");
        return 2;
    }

    check (initDll (), "InitDll()");

    IPluginFactory* factory = getFactory ();
    check (factory != nullptr, "GetPluginFactory() != null");
    if (!factory)
        return 3;

    IPluginFactory2* factory2 = nullptr;
    if (factory->queryInterface (IPluginFactory2::iid, reinterpret_cast<void**> (&factory2)) != kResultOk)
        factory2 = nullptr;

    PFactoryInfo fi {};
    if (factory->getFactoryInfo (&fi) == kResultOk)
        std::printf ("[probe] factory: vendor=%s url=%s email=%s flags=%u\n", fi.vendor, fi.url,
                     fi.email, fi.flags);

    const int32 numClasses = factory->countClasses ();
    std::printf ("[probe] classes=%d\n", numClasses);
    TUID audioClassUid {};
    bool foundAudioClass = false;
    for (int32 i = 0; i < numClasses; ++i)
    {
        PClassInfo ci {};
        if (factory->getClassInfo (i, &ci) != kResultOk)
            continue;
        std::printf ("[probe] class[%d]: name=\"%s\" category=\"%s\" cardinality=%d uid=", i, ci.name,
                     ci.category, ci.cardinality);
        printUid (ci.cid);
        std::printf ("\n");

        PClassInfo2 ci2 {};
        if (factory2 && factory2->getClassInfo2 (i, &ci2) == kResultOk)
            std::printf ("[probe]   subCategories=\"%s\" version=\"%s\" sdkVersion=\"%s\"\n",
                         ci2.subCategories, ci2.version, ci2.sdkVersion);

        if (std::strcmp (ci.category, kVstAudioEffectClass) == 0)
        {
            std::memcpy (audioClassUid, ci.cid, sizeof (TUID));
            foundAudioClass = true;
        }
    }
    check (foundAudioClass, "found an audio effect class");
    if (!foundAudioClass)
        return 4;

    IComponent* comp = nullptr;
    tresult r = factory->createInstance (audioClassUid, IComponent::iid,
                                         reinterpret_cast<void**> (&comp));
    std::printf ("[probe] createInstance(IComponent) hr=0x%X ptr=%p\n", static_cast<unsigned> (r),
                 static_cast<void*> (comp));
    check (r == kResultOk && comp != nullptr, "createInstance returned IComponent");
    if (!comp)
        return 5;

    r = comp->initialize (nullptr);
    std::printf ("[probe] component.initialize hr=0x%X\n", static_cast<unsigned> (r));
    check (r == kResultOk, "IComponent::initialize");

    const int32 inBuses = comp->getBusCount (kAudio, kInput);
    const int32 outBuses = comp->getBusCount (kAudio, kOutput);
    std::printf ("[probe] audio buses: in=%d out=%d\n", inBuses, outBuses);
    check (inBuses == 1 && outBuses == 1, "1 audio input bus + 1 audio output bus");

    for (int32 dir = 0; dir < 2; ++dir)
    {
        BusInfo bi {};
        if (comp->getBusInfo (kAudio, dir == 0 ? kInput : kOutput, 0, bi) == kResultOk)
            std::printf ("[probe] %s bus[0]: channels=%d flags=%u\n",
                         dir == 0 ? "input" : "output", bi.channelCount, bi.flags);
    }

    IEditController* ctrl = nullptr;
    r = comp->queryInterface (IEditController::iid, reinterpret_cast<void**> (&ctrl));
    std::printf ("[probe] queryInterface(IEditController) hr=0x%X ptr=%p\n", static_cast<unsigned> (r),
                 static_cast<void*> (ctrl));
    check (ctrl != nullptr, "component also implements IEditController (single component)");

    IAudioProcessor* proc = nullptr;
    r = comp->queryInterface (IAudioProcessor::iid, reinterpret_cast<void**> (&proc));
    std::printf ("[probe] queryInterface(IAudioProcessor) hr=0x%X ptr=%p\n", static_cast<unsigned> (r),
                 static_cast<void*> (proc));
    check (proc != nullptr, "component also implements IAudioProcessor");

    if (ctrl)
    {
        const int32 paramCount = ctrl->getParameterCount ();
        std::printf ("[probe] parameter count=%d\n", paramCount);
        IPlugView* view = ctrl->createView ("view");
        std::printf ("[probe] createView(\"view\") ptr=%p\n", static_cast<void*> (view));
        check (view != nullptr, "IEditController::createView(\"view\")");
        if (view)
        {
            const bool supportsHwnd = view->isPlatformTypeSupported (kPlatformTypeHWND) == kResultTrue;
            std::printf ("[probe] view isPlatformTypeSupported(%s)=%s\n", kPlatformTypeHWND,
                         supportsHwnd ? "yes" : "no");
            check (supportsHwnd, "view supports kPlatformTypeHWND");
            check (view->canResize () == kResultTrue, "view canResize()");
            ViewRect size {};
            const tresult sizeResult = view->getSize (&size);
            std::printf ("[probe] view size=%dx%d\n", static_cast<int> (size.right - size.left),
                         static_cast<int> (size.bottom - size.top));
            check (sizeResult == kResultOk && size.right - size.left >= 560 && size.bottom - size.top >= 460,
                   "view getSize() >= 560x460");
            view->release ();
        }
    }

    // ProcessSetup / process smoke: one block of silence through the pass-through.
    if (proc)
    {
        ProcessSetup setup {};
        setup.processMode = kRealtime;
        setup.symbolicSampleSize = kSample32;
        setup.maxSamplesPerBlock = 128;
        setup.sampleRate = 48000;
        r = proc->setupProcessing (setup);
        std::printf ("[probe] setupProcessing hr=0x%X\n", static_cast<unsigned> (r));
        check (r == kResultOk, "IAudioProcessor::setupProcessing");

        check (comp->setActive (true) == kResultOk, "IComponent::setActive(true)");

        float inL[128] {}, inR[128] {}, outL[128] {}, outR[128] {};
        for (int i = 0; i < 128; ++i)
        {
            inL[i] = static_cast<float> (i) / 128.0f;
            inR[i] = -inL[i];
        }
        AudioBusBuffers inBus {}, outBus {};
        inBus.numChannels = 2;
        inBus.channelBuffers32 = new float*[2] {inL, inR};
        outBus.numChannels = 2;
        outBus.channelBuffers32 = new float*[2] {outL, outR};
        ProcessData data {};
        data.processMode = kRealtime;
        data.symbolicSampleSize = kSample32;
        data.numSamples = 128;
        data.numInputs = 1;
        data.numOutputs = 1;
        data.inputs = &inBus;
        data.outputs = &outBus;
        r = proc->process (data);
        bool passThrough = outL[0] == inL[0] && outR[127] == inR[127] && outL[64] == inL[64];
        std::printf ("[probe] process hr=0x%X passthrough=%s\n", static_cast<unsigned> (r),
                     passThrough ? "yes" : "no");
        check (r == kResultOk && passThrough, "process() passes audio through unchanged");
        delete[] inBus.channelBuffers32;
        delete[] outBus.channelBuffers32;
        comp->setActive (false);
        proc->release ();
    }

    if (ctrl)
        ctrl->release ();
    comp->terminate ();
    comp->release ();

    if (factory2)
        factory2->release ();
    factory->release ();
    exitDll ();
    FreeLibrary (mod);

    if (gFailures == 0)
        std::printf ("[probe] SUCCESS\n");
    else
        std::printf ("[probe] %d check(s) FAILED\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
