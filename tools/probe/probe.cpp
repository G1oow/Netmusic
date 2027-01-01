// Smoke-test host: loads a VST3 bundle, checks the exported entry points, the
// plugin factory, class info, instantiation and the main interfaces.
#include "pluginterfaces/base/fplatform.h"
#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/vstspeaker.h"

#include <windows.h>
#include <winver.h>

#include "netmusic_version.h"

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

using InitDllProc = bool (*) ();
using ExitDllProc = bool (*) ();
using GetFactoryProc = IPluginFactory* (*) ();

int gFailures = 0;

bool ReadVersionString (const std::wstring& file, const wchar_t* key, std::wstring& out)
{
    DWORD dummy = 0;
    const DWORD size = GetFileVersionInfoSizeW (file.c_str (), &dummy);
    if (size == 0)
        return false;
    std::vector<unsigned char> buf (size);
    if (! GetFileVersionInfoW (file.c_str (), 0, size, buf.data ()))
        return false;
    void* ptr = nullptr;
    UINT len = 0;
    const std::wstring sub = std::wstring (L"\\StringFileInfo\\040904b0\\") + key;
    if (! VerQueryValueW (buf.data (), sub.c_str (), &ptr, &len) || ! ptr)
        return false;
    out.assign (static_cast<const wchar_t*> (ptr), len > 0 ? len - 1 : 0);
    return true;
}

void check (bool ok, const char* what)
{
    if (! ok)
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

// Minimal in-memory IBStream. Deliberately reports kResultOk on short reads/short writes so tests
// prove the plugin checks numBytesRead/numBytesWritten rather than trusting the tresult alone.
class MemStream final : public IBStream
{
public:
    std::vector<uint8_t> bytes;
    size_t pos = 0;
    size_t maxWriteBytes = static_cast<size_t> (-1);
    bool failWrite = false;
    int64_t failReadAt = -1;
    int refs = 1;

    MemStream () = default;
    explicit MemStream (const std::vector<uint8_t>& b) : bytes (b) {}

    tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
    {
        if (! obj)
            return kInvalidArgument;
        if (std::memcmp (iid, FUnknown::iid, 16) == 0 || std::memcmp (iid, IBStream::iid, 16) == 0)
        {
            *obj = static_cast<IBStream*> (this);
            addRef ();
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef () override { return static_cast<uint32> (++refs); }
    uint32 PLUGIN_API release () override { return static_cast<uint32> (--refs); }
    tresult PLUGIN_API read (void* buffer, int32 numBytes, int32* numBytesRead) override
    {
        if (! buffer || numBytes < 0)
            return kInvalidArgument;
        if (failReadAt >= 0 && static_cast<int64_t> (pos) >= failReadAt)
        {
            if (numBytesRead)
                *numBytesRead = 0;
            return kResultFalse;
        }
        const size_t avail = pos < bytes.size () ? bytes.size () - pos : 0;
        const size_t n = std::min (static_cast<size_t> (numBytes), avail);
        if (n > 0)
            std::memcpy (buffer, bytes.data () + pos, n);
        pos += n;
        if (numBytesRead)
            *numBytesRead = static_cast<int32> (n);
        return kResultOk;
    }
    tresult PLUGIN_API write (void* buffer, int32 numBytes, int32* numBytesWritten) override
    {
        if (! buffer || numBytes < 0)
            return kInvalidArgument;
        if (failWrite)
        {
            if (numBytesWritten)
                *numBytesWritten = 0;
            return kResultFalse;
        }
        const size_t allowed =
            maxWriteBytes > pos ? std::min (maxWriteBytes - pos, static_cast<size_t> (numBytes)) : size_t (0);
        const size_t endPos = pos + allowed;
        if (endPos > bytes.size ())
            bytes.resize (endPos);
        if (allowed > 0)
            std::memcpy (bytes.data () + pos, buffer, allowed);
        pos += allowed;
        if (numBytesWritten)
            *numBytesWritten = static_cast<int32> (allowed);
        return kResultOk;
    }
    tresult PLUGIN_API seek (int64 p, int32 mode, int64* result) override
    {
        int64 next = 0;
        if (mode == kIBSeekSet)
            next = p;
        else if (mode == kIBSeekCur)
            next = static_cast<int64> (pos) + p;
        else if (mode == kIBSeekEnd)
            next = static_cast<int64> (bytes.size ()) + p;
        else
            return kInvalidArgument;
        if (next < 0)
            return kResultFalse;
        pos = static_cast<size_t> (next);
        if (result)
            *result = next;
        return kResultOk;
    }
    tresult PLUGIN_API tell (int64* p) override
    {
        if (! p)
            return kInvalidArgument;
        *p = static_cast<int64> (pos);
        return kResultOk;
    }
};

template <typename T>
void RunAudioPrecision (IComponent* comp, IAudioProcessor* proc, bool is64)
{
    const int32 sampleType = is64 ? kSample64 : kSample32;
    const char* tag = is64 ? "64-bit" : "32-bit";
    ProcessSetup setup {};
    setup.processMode = kRealtime;
    setup.symbolicSampleSize = sampleType;
    setup.maxSamplesPerBlock = 512;
    setup.sampleRate = 48000;
    if (proc->setupProcessing (setup) != kResultOk)
    {
        check (false, "T13: setupProcessing failed");
        return;
    }
    constexpr int N = 257; // deliberately non-power-of-two for full-sample comparison
    constexpr int CAP = N + 16;
    const T sentinel = static_cast<T> (777.25);
    T inA[CAP], inB[CAP], outA[CAP], outB[CAP];

    struct Scenario
    {
        const char* label;
        int kind; // 0 normal, 1 numInputs=0/null arr, 2 numInputs=0/non-null, 3 null data.inputs,
                  // 4 null in.channelBuffers, 5 null in[1], 6 null out[1], 7 in.numChannels=1,
                  // 8 input bus deactivated, 9 in-place, 10 null out.channelBuffers,
                  // 11 numSamples=0, 12 numSamples<0
        uint64 inSilence;
    };
    const Scenario scenarios[] = {
        {"passthrough out-of-place", 0, 0},
        {"passthrough in-place aliased", 9, 0},
        {"no input bus (null array)", 1, 0},
        {"no input bus (numInputs=0)", 2, 0},
        {"null data.inputs pointer", 3, 0},
        {"null input channelBuffers array", 4, 0},
        {"null channel 1 input pointer", 5, 0},
        {"null channel 1 output pointer", 6, 0},
        {"input channels fewer than output", 7, 0},
        {"input bus deactivated", 8, 0},
        {"all-silent input with non-zero buffers", 0, 3},
        {"partial-silent input ch0", 0, 1},
        {"partial-silent input ch1", 0, 2},
        {"partial-silent ch0 in-place", 9, 1},
        {"null output channelBuffers array", 10, 0},
        {"zero numSamples writes nothing", 11, 0},
        {"negative numSamples rejected without touching buffers", 12, 0},
    };
    for (const auto& sc : scenarios)
    {
        for (int i = 0; i < CAP; ++i)
        {
            inA[i] = static_cast<T> (0.25 + i * 0.013);
            inB[i] = static_cast<T> (-0.5 - i * 0.017);
            outA[i] = outB[i] = sentinel;
        }
        std::vector<T> origInA (inA, inA + CAP), origInB (inB, inB + CAP);
        T* inPtrs[2] = {inA, inB};
        T* outPtrs[2] = {(sc.kind == 9) ? inA : outA, (sc.kind == 9) ? inB : outB};
        if (sc.kind == 5)
            inPtrs[1] = nullptr;
        if (sc.kind == 6)
            outPtrs[1] = nullptr;
        T expA[N] {}, expB[N] {};
        int expFlags = 0;
        const int32 inNumCh = (sc.kind == 7) ? 1 : 2;
        const bool busDataPresent =
            (sc.kind != 1 && sc.kind != 2 && sc.kind != 3 && sc.kind != 4 && sc.kind != 8);
        for (int c = 0; c < 2; ++c)
        {
            const bool dstNonNull = (sc.kind != 10) && (c == 1 ? (sc.kind != 6) : true);
            const bool hasSrc = busDataPresent && !(c == 1 && sc.kind == 5) && c < inNumCh &&
                                ((sc.inSilence & (1ull << c)) == 0) && dstNonNull;
            if (! hasSrc)
                expFlags |= (1 << c);
            for (int i = 0; i < N; ++i)
            {
                const T v = hasSrc ? (c == 0 ? origInA[i] : origInB[i]) : static_cast<T> (0);
                if (c == 0)
                    expA[i] = v;
                else
                    expB[i] = v;
            }
        }
        AudioBusBuffers inBus {}, outBus {};
        inBus.numChannels = inNumCh;
        inBus.silenceFlags = sc.inSilence;
        outBus.numChannels = 2;
        outBus.silenceFlags = 0xFF; // pre-set flags to prove impl overwrites (or preserves on reject)
        if (is64)
        {
            inBus.channelBuffers64 = reinterpret_cast<double**> (inPtrs);
            outBus.channelBuffers64 = reinterpret_cast<double**> (outPtrs);
        }
        else
        {
            inBus.channelBuffers32 = reinterpret_cast<float**> (inPtrs);
            outBus.channelBuffers32 = reinterpret_cast<float**> (outPtrs);
        }
        if (sc.kind == 4)
        {
            if (is64)
                inBus.channelBuffers64 = nullptr;
            else
                inBus.channelBuffers32 = nullptr;
        }
        if (sc.kind == 10)
        {
            if (is64)
                outBus.channelBuffers64 = nullptr;
            else
                outBus.channelBuffers32 = nullptr;
        }
        const int32 sampleCount = (sc.kind == 11) ? 0 : (sc.kind == 12 ? -7 : N);
        ProcessData data {};
        data.processMode = kRealtime;
        data.symbolicSampleSize = sampleType;
        data.numSamples = sampleCount;
        data.numInputs = (sc.kind == 1 || sc.kind == 2) ? 0 : 1;
        data.numOutputs = 1;
        data.inputs = (sc.kind == 1 || sc.kind == 3) ? nullptr : &inBus;
        data.outputs = &outBus;
        if (sc.kind == 8)
            comp->activateBus (kAudio, kInput, 0, false);
        const tresult r = proc->process (data);
        if (sc.kind == 8)
            comp->activateBus (kAudio, kInput, 0, true);
        int mismatches = 0;
        bool ok = true;
        if (sc.kind == 12)
        {
            if (r != kResultFalse || outBus.silenceFlags != 0xFF)
                ok = false;
            for (int i = 0; i < CAP; ++i)
                if (outA[i] != sentinel || outB[i] != sentinel)
                    ++mismatches;
        }
        else
        {
            if (r != kResultOk || outBus.silenceFlags != static_cast<uint64> (expFlags))
                ok = false;
            if (sc.kind == 10 || sc.kind == 11)
            {
                for (int i = 0; i < CAP; ++i)
                    if (outA[i] != sentinel || outB[i] != sentinel)
                        ++mismatches;
            }
            else
            {
                if (outPtrs[0])
                    for (int i = 0; i < N; ++i)
                        if (outPtrs[0][i] != expA[i])
                            ++mismatches;
                if (outPtrs[1])
                    for (int i = 0; i < N; ++i)
                        if (outPtrs[1][i] != expB[i])
                            ++mismatches;
                for (int i = N; i < CAP; ++i)
                    if (outA[i] != sentinel || outB[i] != sentinel)
                        ++mismatches;
            }
            for (int i = 0; i < CAP; ++i)
            {
                const T wantInA = (sc.kind == 9 && i < N) ? expA[i] : origInA[i];
                const T wantInB = (sc.kind == 9 && i < N) ? expB[i] : origInB[i];
                if (inA[i] != wantInA || inB[i] != wantInB)
                    ++mismatches;
            }
        }
        if (mismatches > 0 || ! ok)
        {
            ok = false;
            std::printf ("    T13 detail %s %s: mismatches=%d outFlags=0x%llX expFlags=0x%X hr=0x%X\n", tag,
                         sc.label, mismatches, static_cast<unsigned long long> (outBus.silenceFlags),
                         expFlags, static_cast<unsigned> (r));
        }
        check (ok, (std::string ("T13: ") + tag + " " + sc.label).c_str ());
    }
    comp->activateBus (kAudio, kInput, 0, true);
}

void RunT13Windowless (IComponent* comp, IAudioProcessor* proc, IEditController* ctrl)
{
    std::printf ("[probe] T13 audio/bus/state checks\n");
    check (proc->canProcessSampleSize (kSample32) == kResultTrue &&
               proc->canProcessSampleSize (kSample64) == kResultTrue &&
               proc->canProcessSampleSize (99) != kResultTrue,
           "T13: canProcessSampleSize accepts only 32/64-bit float");

    SpeakerArrangement st = SpeakerArr::kStereo;
    SpeakerArrangement mono = SpeakerArr::kMono;
    SpeakerArrangement multi = SpeakerArr::k51;
    SpeakerArrangement twoSt[2] = {SpeakerArr::kStereo, SpeakerArr::kStereo};
    struct BadArr
    {
        SpeakerArrangement* in;
        int32 nIn;
        SpeakerArrangement* out;
        int32 nOut;
    };
    const BadArr badCases[] = {
        {nullptr, 0, nullptr, 0}, {&st, 0, &st, 1},      {&st, 1, &st, 0},
        {&mono, 1, &st, 1},       {&st, 1, &mono, 1},    {&multi, 1, &multi, 1},
        {twoSt, 2, twoSt, 2},     {nullptr, 1, &st, 1},  {&st, 1, nullptr, 1},
        {&st, -1, &st, 1},
    };
    bool badAllFailed = true;
    bool unchangedAfterBad = true;
    auto isStereoBus = [&] (BusDirection dir) {
        SpeakerArrangement arr {};
        BusInfo bi {};
        return proc->getBusArrangement (dir, 0, arr) == kResultTrue && arr == SpeakerArr::kStereo &&
               comp->getBusInfo (kAudio, dir, 0, bi) == kResultOk && bi.channelCount == 2;
    };
    for (const auto& bc : badCases)
    {
        const tresult r = proc->setBusArrangements (bc.in, bc.nIn, bc.out, bc.nOut);
        if (r == kResultOk || r == kResultTrue)
            badAllFailed = false;
        if (! isStereoBus (kInput) || ! isStereoBus (kOutput) ||
            comp->getBusCount (kAudio, kInput) != 1 || comp->getBusCount (kAudio, kOutput) != 1)
            unchangedAfterBad = false;
    }
    check (badAllFailed, "T13: non-stereo and 0-bus setBusArrangements all return failure");
    check (unchangedAfterBad, "T13: rejected bus arrangements leave buses unchanged and queries consistent");
    const tresult goodArr = proc->setBusArrangements (&st, 1, &st, 1);
    check ((goodArr == kResultOk || goodArr == kResultTrue) && isStereoBus (kInput) && isStereoBus (kOutput),
           "T13: stereo setBusArrangements accepted and getBusArrangement matches");

    comp->setActive (true);
    RunAudioPrecision<float> (comp, proc, false);
    RunAudioPrecision<double> (comp, proc, true);
    comp->setActive (false);

    check (comp->setState (nullptr) != kResultOk && comp->getState (nullptr) != kResultOk,
           "T13: setState(nullptr)/getState(nullptr) return failure codes");
    MemStream exported;
    check (comp->getState (&exported) == kResultOk && exported.bytes.size () >= 60,
           "T13: windowless getState writes versioned record");
    MemStream viaCtrl;
    check (ctrl && ctrl->getState (&viaCtrl) == kResultOk && viaCtrl.bytes == exported.bytes,
           "T13: IEditController::getState matches IComponent::getState bytes");

    auto roundTrip = [&] (const std::vector<uint8_t>& b) {
        MemStream ms (b);
        return comp->setState (&ms);
    };
    check (roundTrip (exported.bytes) == kResultOk, "T13: valid exported state imports via IComponent::setState");
    if (ctrl)
    {
        MemStream ms1 (exported.bytes);
        check (ctrl->setComponentState (&ms1) == kResultOk,
               "T13: IEditController::setComponentState imports state");
        MemStream ms2 (exported.bytes);
        check (ctrl->setState (&ms2) == kResultOk, "T13: IEditController::setState imports state");
    }
    MemStream emptyStream;
    check (comp->setState (&emptyStream) != kResultOk, "T13: zero-byte empty stream rejected");

    int truncRejected = 0, truncTotal = 0;
    const size_t full = exported.bytes.size ();
    const size_t cuts[] = {1, 3, 4, 7, 12, 20, 40, 51, 52, 55, full / 2, full - 1};
    for (size_t c : cuts)
        if (c < full)
        {
            ++truncTotal;
            std::vector<uint8_t> sub (exported.bytes.begin (), exported.bytes.begin () + c);
            if (roundTrip (sub) != kResultOk)
                ++truncRejected;
        }
    check (truncRejected == truncTotal && truncTotal >= 10,
           "T13: all truncated state streams rejected (short read with kResultOk also caught)");

    auto mutated = [&] (size_t idx, uint8_t val) {
        std::vector<uint8_t> b = exported.bytes;
        b[idx] = val;
        return b;
    };
    check (roundTrip (mutated (4, 99)) != kResultOk && roundTrip (mutated (0, 0xFF)) != kResultOk &&
               roundTrip (mutated (8, 0x80)) != kResultOk && roundTrip (mutated (52, 0xFF)) != kResultOk,
           "T13: wrong version/magic/reserved flags/string-length overrun rejected");

    MemStream writeLimited;
    writeLimited.maxWriteBytes = 10;
    check (comp->getState (&writeLimited) != kResultOk,
           "T13: short write reported with kResultOk is still treated as failure");
    MemStream writeFail;
    writeFail.failWrite = true;
    check (comp->getState (&writeFail) != kResultOk, "T13: failing stream write returns error");
    MemStream readFail (exported.bytes);
    readFail.failReadAt = 20;
    check (comp->setState (&readFail) != kResultOk, "T13: failing stream read returns error");

    MemStream afterAll;
    check (comp->getState (&afterAll) == kResultOk && afterAll.bytes == exported.bytes,
           "T13: failed state imports leave existing state unchanged");
    auto buildPathChars = [] (size_t pathChars) {
        std::vector<uint8_t> out;
        auto u32 = [&out] (uint32_t v) {
            out.push_back (static_cast<uint8_t> (v & 0xFFu));
            out.push_back (static_cast<uint8_t> ((v >> 8) & 0xFFu));
            out.push_back (static_cast<uint8_t> ((v >> 16) & 0xFFu));
            out.push_back (static_cast<uint8_t> ((v >> 24) & 0xFFu));
        };
        auto u64 = [&u32] (uint64_t v) {
            u32 (static_cast<uint32_t> (v & 0xFFFFFFFFu));
            u32 (static_cast<uint32_t> (v >> 32));
        };
        auto str = [&out, &u32] (const std::wstring& s) {
            u32 (static_cast<uint32_t> (s.size ()));
            for (wchar_t ch : s)
            {
                out.push_back (static_cast<uint8_t> (ch & 0xFFu));
                out.push_back (static_cast<uint8_t> ((ch >> 8) & 0xFFu));
            }
        };
        u32 (0x4A504D4Eu);
        u32 (1u);
        u32 (0u); // flags: hasTrack=false, analysisDone=false
        u64 (0); // songId
        u64 (0); // durationMs
        u64 (0); // fileSize
        u32 (0u); // br
        u32 (0xFFFFFFFFu); // tonic = -1
        u64 (0); // bpm = 0.0 bits
        str (std::wstring (pathChars, L'a')); // safe single-segment relative path of exactly pathChars
        str (L"boundary");
        str (L"");
        str (L"");
        str (L"wav");
        str (L"wav");
        str (L"");
        return out;
    };
    const std::vector<uint8_t> maxStrBytes = buildPathChars (4096);
    MemStream maxStrRoundTrip;
    check (roundTrip (maxStrBytes) == kResultOk && comp->getState (&maxStrRoundTrip) == kResultOk &&
               maxStrRoundTrip.bytes == maxStrBytes,
           "T13: 4096-char max-length string round-trips byte-identically");
    const std::vector<uint8_t> overStrBytes = buildPathChars (4097);
    check (roundTrip (overStrBytes) != kResultOk,
           "T13: 4097-char string rejected by length limit even with full payload present");
}

} // namespace

int wmain (int argc, wchar_t** argv)
{
    const std::wstring widePath = argc > 1 ? argv[1] : L"dist\\Netmusic.vst3\\Contents\\x86_64-win\\Netmusic.vst3";
    std::string utf8Path;
    const int needed = WideCharToMultiByte (CP_UTF8, 0, widePath.c_str (), -1, nullptr, 0, nullptr, nullptr);
    if (needed > 0)
    {
        utf8Path.resize (static_cast<size_t> (needed));
        WideCharToMultiByte (CP_UTF8, 0, widePath.c_str (), -1, utf8Path.data (), needed, nullptr, nullptr);
        utf8Path.resize (static_cast<size_t> (needed - 1));
    }
    std::printf ("[probe] loading %s\n", utf8Path.c_str ());

    HMODULE mod = LoadLibraryW (widePath.c_str ());
    if (! mod)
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
    if (! initDll || ! exitDll || ! getFactory)
    {
        std::printf ("  FAIL  missing entry point(s)\n");
        return 2;
    }

    check (initDll (), "InitDll()");

    IPluginFactory* factory = getFactory ();
    check (factory != nullptr, "GetPluginFactory() != null");
    if (! factory)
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
    char audioClassName[128] = {};
    char audioSubCategories[128] = {};
    char audioVersion[128] = {};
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
            std::strncpy (audioClassName, ci.name, sizeof audioClassName - 1);
            std::strncpy (audioSubCategories, ci2.subCategories, sizeof audioSubCategories - 1);
            std::strncpy (audioVersion, ci2.version, sizeof audioVersion - 1);
        }
    }
    check (foundAudioClass, "found an audio effect class");
    if (! foundAudioClass)
        return 4;

    // Fixed identity (AGENTS.md "身份信息（勿改）"): hosts cache plugins by UID and name.
    // FUID(0x9C4F1A27, 0x7B3E4D52, 0x8A61C0D9, 0xE243B7F1) as stored by FUID::from4Int on Windows
    // (COM_COMPATIBLE=1), i.e. the TUID bytes hosts compare against.
    static const unsigned char kExpectedUid[16] = {0x27, 0x1A, 0x4F, 0x9C, 0x3E, 0x7B, 0x52, 0x4D,
                                                  0x8A, 0x61, 0xC0, 0xD9, 0xE2, 0x43, 0xB7, 0xF1};
    check (std::strcmp (fi.vendor, "G1oow") == 0, "factory vendor is G1oow");
    check (std::strcmp (audioClassName, "Netmusic") == 0, "audio effect class name is Netmusic");
    check (std::memcmp (audioClassUid, kExpectedUid, sizeof (TUID)) == 0,
           "audio effect UID is 9C4F1A27-7B3E4D52-8A61-C0D9E243B7F1");
    check (std::strcmp (audioSubCategories, "Fx") == 0, "audio effect subCategories is Fx");
    check (std::strcmp (audioVersion, NETMUSIC_VERSION_UTF8) == 0,
           "audio effect version matches the repo VERSION file");
    {
        const std::wstring modulePath = widePath;
        std::wstring fv, pv, pn, cn, ofn;
        const bool have = ! modulePath.empty () && ReadVersionString (modulePath, L"FileVersion", fv) &&
                          ReadVersionString (modulePath, L"ProductVersion", pv) &&
                          ReadVersionString (modulePath, L"ProductName", pn) &&
                          ReadVersionString (modulePath, L"CompanyName", cn) &&
                          ReadVersionString (modulePath, L"OriginalFilename", ofn);
        std::printf ("[probe] versioninfo FileVersion=\"%ls\" ProductVersion=\"%ls\" ProductName=\"%ls\" "
                     "CompanyName=\"%ls\" OriginalFilename=\"%ls\"\n",
                     fv.c_str (), pv.c_str (), pn.c_str (), cn.c_str (), ofn.c_str ());
        check (have, "module exposes a VERSIONINFO resource");
        check (fv == NETMUSIC_VERSION_STRING && pv == NETMUSIC_VERSION_STRING,
               "VERSIONINFO FileVersion/ProductVersion match the repo VERSION file");
        check (pn == NETMUSIC_PRODUCT_NAME && cn == NETMUSIC_VENDOR_NAME && ofn == L"Netmusic.vst3",
               "VERSIONINFO ProductName/CompanyName/OriginalFilename match the plugin identity");
    }

    IComponent* comp = nullptr;
    tresult r = factory->createInstance (audioClassUid, IComponent::iid,
                                         reinterpret_cast<void**> (&comp));
    std::printf ("[probe] createInstance(IComponent) hr=0x%X ptr=%p\n", static_cast<unsigned> (r),
                 static_cast<void*> (comp));
    check (r == kResultOk && comp != nullptr, "createInstance returned IComponent");
    if (! comp)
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
        RunT13Windowless (comp, proc, ctrl);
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
