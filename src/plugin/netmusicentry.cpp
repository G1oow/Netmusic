// VST3 module entry: exported symbols InitDll / ExitDll (public.sdk/source/main/dllmain.cpp)
// plus GetPluginFactory defined here with C linkage so hosts can resolve the plain symbol name.
#include "netmusic.h"

#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/vsttypes.h"
#include "public.sdk/source/main/pluginfactory.h"

using namespace Steinberg;

// Fixed class id for the plugin ("Netmusic" audio effect). Never change: hosts cache plugins by UID.
static const FUID kNetmusicProcessorUID (0x9C4F1A27, 0x7B3E4D52, 0x8A61C0D9, 0xE243B7F1);

// Required by public.sdk/source/main/dllmain.cpp.
bool InitModule ()
{
    return true;
}

bool DeinitModule ()
{
    return true;
}

extern "C" {

SMTG_EXPORT_SYMBOL IPluginFactory* PLUGIN_API GetPluginFactory ()
{
    if (!gPluginFactory)
    {
        static PFactoryInfo factoryInfo ("G1oow", "https://github.com/G1oow/Netmusic",
                                         "mailto:netmusic@g1oow.dev", Vst::kDefaultFactoryFlags);
        gPluginFactory = new CPluginFactory (factoryInfo);

        static PClassInfo2 componentClass (kNetmusicProcessorUID, PClassInfo::kManyInstances,
                                           kVstAudioEffectClass, "Netmusic", 0, "Fx", nullptr,
                                           "0.1.0", kVstVersionString);
        gPluginFactory->registerClass (&componentClass, Netmusic::Plugin::createInstance);
    }
    else
    {
        gPluginFactory->addRef ();
    }
    return gPluginFactory;
}

} // extern "C"
