#include "onnxrt.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <onnxruntime_c_api.h>

#include <algorithm>
#include <cstring>
#include <system_error>
#include <thread>

namespace Netmusic::Onnx {

namespace {

HMODULE g_ortModule = nullptr;
const OrtApi* g_api = nullptr;
bool g_triedLoad = false;
OrtEnv* g_env = nullptr;
std::atomic<RunObserver> g_runObserver {nullptr};

std::wstring ModuleDirImpl ()
{
    HMODULE mod = nullptr;
    if (! GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCWSTR> (&ModuleDirImpl), &mod))
        return {};
    wchar_t buf[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW (mod, buf, static_cast<DWORD> (sizeof buf / sizeof buf[0]));
    if (n == 0 || n >= sizeof buf / sizeof buf[0])
        return {};
    std::wstring path (buf, n);
    const size_t slash = path.find_last_of (L"\\/");
    return slash == std::wstring::npos ? std::wstring () : path.substr (0, slash);
}

std::wstring EnvVar (const wchar_t* name)
{
    wchar_t buf[MAX_PATH * 2];
    const DWORD n = GetEnvironmentVariableW (name, buf, static_cast<DWORD> (sizeof buf / sizeof buf[0]));
    return (n > 0 && n < sizeof buf / sizeof buf[0]) ? std::wstring (buf, n) : std::wstring ();
}

bool FileExists (const std::wstring& p)
{
    return ! p.empty () && GetFileAttributesW (p.c_str ()) != INVALID_FILE_ATTRIBUTES;
}

bool Check (const OrtApi* api, OrtStatus* status, std::wstring& error)
{
    if (! status)
        return true;
    const char* msg = api->GetErrorMessage (status);
    error = L"ONNX Runtime: ";
    if (msg)
    {
        const size_t len = std::strlen (msg);
        error.append (msg, msg + len);
    }
    api->ReleaseStatus (status);
    return false;
}

OrtEnv* GlobalEnv (const OrtApi* api, std::wstring& error)
{
    if (g_env)
        return g_env;
    OrtEnv* env = nullptr;
    if (! Check (api, api->CreateEnv (ORT_LOGGING_LEVEL_WARNING, "netmusic", &env), error))
        return nullptr;
    g_env = env;
    return g_env;
}

} // namespace

std::wstring ModuleDir ()
{
    static const std::wstring dir = ModuleDirImpl ();
    return dir;
}

const OrtApi* Api ()
{
    if (g_api)
        return g_api;
    if (g_triedLoad)
        return nullptr;
    g_triedLoad = true;

    std::wstring dll = EnvVar (L"NETMUSIC_ONNXRUNTIME_DLL");
    if (! FileExists (dll))
    {
        const std::wstring dir = ModuleDir ();
        dll = dir.empty () ? std::wstring () : dir + L"\\onnxruntime.dll";
    }
    if (! FileExists (dll))
        return nullptr;

    g_ortModule = LoadLibraryExW (dll.c_str (), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (! g_ortModule)
        return nullptr;

    using GetApiBaseFn = const OrtApiBase* (ORT_API_CALL*) ();
    auto getApiBase = reinterpret_cast<GetApiBaseFn> (reinterpret_cast<void*> (GetProcAddress (g_ortModule, "OrtGetApiBase")));
    if (! getApiBase)
        return nullptr;
    const OrtApiBase* base = getApiBase ();
    if (! base)
        return nullptr;
    g_api = base->GetApi (ORT_API_VERSION);
    return g_api;
}

void SetRunObserverForTest (RunObserver observer)
{
    g_runObserver.store (observer, std::memory_order_release);
}

std::wstring FindModel (const wchar_t* fileName)
{
    const std::wstring envDir = EnvVar (L"NETMUSIC_MODELS_DIR");
    if (! envDir.empty ())
    {
        // An explicit override also disables the bundled fallback (handy for testing the DSP path).
        const std::wstring candidate = envDir + L"\\" + fileName;
        return FileExists (candidate) ? candidate : std::wstring ();
    }
    const std::wstring dir = ModuleDir ();
    if (dir.empty ())
        return {};
    for (const wchar_t* rel : {L"\\..\\Resources\\", L"\\models\\"})
    {
        const std::wstring candidate = dir + rel + fileName;
        if (FileExists (candidate))
            return candidate;
    }
    return {};
}

Session::~Session ()
{
    if (session_)
    {
        if (const OrtApi* api = Api ())
            api->ReleaseSession (static_cast<OrtSession*> (session_));
        session_ = nullptr;
    }
}

bool Session::Load (const std::wstring& modelPath, std::wstring& error)
{
    const OrtApi* api = Api ();
    if (! api)
    {
        error = L"onnxruntime.dll 未找到（应位于插件目录）";
        return false;
    }
    if (session_)
    {
        api->ReleaseSession (static_cast<OrtSession*> (session_));
        session_ = nullptr;
        outputNames_.clear ();
    }
    OrtEnv* env = GlobalEnv (api, error);
    if (! env)
        return false;

    OrtSessionOptions* options = nullptr;
    if (! Check (api, api->CreateSessionOptions (&options), error))
        return false;
    api->SetIntraOpNumThreads (options, 2);
    api->SetSessionGraphOptimizationLevel (options, ORT_ENABLE_ALL);

    OrtSession* session = nullptr;
    OrtStatus* status = api->CreateSession (env, modelPath.c_str (), options, &session);
    api->ReleaseSessionOptions (options);
    if (! Check (api, status, error))
        return false;
    session_ = session;

    OrtAllocator* allocator = nullptr;
    if (! Check (api, api->GetAllocatorWithDefaultOptions (&allocator), error))
        return false;
    size_t outputCount = 0;
    if (! Check (api, api->SessionGetOutputCount (session, &outputCount), error))
        return false;
    for (size_t i = 0; i < outputCount; ++i)
    {
        char* name = nullptr;
        if (! Check (api, api->SessionGetOutputName (session, i, allocator, &name), error))
            return false;
        outputNames_.emplace_back (name ? name : "");
        if (name)
            allocator->Free (allocator, name);
    }
    return ! outputNames_.empty ();
}

bool Session::Run (const char* inputName, const float* input, const int64_t* shape, size_t rank,
                   std::vector<std::vector<float>>& outputs, std::vector<std::vector<int64_t>>& shapes,
                   std::wstring& error, const std::atomic<bool>* cancel)
{
    const OrtApi* api = Api ();
    if (! api || ! session_)
    {
        error = L"ONNX 会话不可用";
        return false;
    }
    if (cancel && cancel->load ())
    {
        error = L"已取消";
        return false;
    }
    auto* session = static_cast<OrtSession*> (session_);
    outputs.clear ();
    shapes.clear ();

    int64_t count = 1;
    for (size_t i = 0; i < rank; ++i)
        count *= shape[i];
    if (count <= 0)
    {
        error = L"ONNX 输入尺寸无效";
        return false;
    }

    // One OrtRunOptions per inference call: it is released when this call returns. A tiny watcher
    // calls RunOptionsSetTerminate as soon as cancel flips so a long inference stops promptly.
    OrtRunOptions* runOptions = nullptr;
    if (! Check (api, api->CreateRunOptions (&runOptions), error))
        return false;
    struct RunOptionsGuard
    {
        const OrtApi* api;
        OrtRunOptions* options;
        ~RunOptionsGuard ()
        {
            if (options)
                api->ReleaseRunOptions (options);
        }
    } runOptionsGuard {api, runOptions};

    OrtMemoryInfo* memInfo = nullptr;
    if (! Check (api, api->CreateCpuMemoryInfo (OrtArenaAllocator, OrtMemTypeDefault, &memInfo), error))
        return false;

    OrtValue* inputValue = nullptr;
    OrtStatus* status = api->CreateTensorWithDataAsOrtValue (
        memInfo, const_cast<float*> (input), static_cast<size_t> (count) * sizeof (float), shape, rank,
        ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inputValue);
    api->ReleaseMemoryInfo (memInfo);
    if (! Check (api, status, error))
        return false;
    // RAII holders keep every OrtValue alive / freed correctly even if allocation or thread
    // creation throws while unwinding.
    struct InputValueGuard
    {
        const OrtApi* api;
        OrtValue* value;
        ~InputValueGuard ()
        {
            if (value)
                api->ReleaseValue (value);
        }
    } inputGuard {api, inputValue};

    const size_t outputCount = outputNames_.size ();
    std::vector<const char*> outputNamePtrs (outputCount);
    for (size_t i = 0; i < outputCount; ++i)
        outputNamePtrs[i] = outputNames_[i].c_str ();
    std::vector<OrtValue*> outputValues (outputCount, nullptr);
    struct OutputValuesGuard
    {
        const OrtApi* api;
        std::vector<OrtValue*>& values;
        ~OutputValuesGuard ()
        {
            for (OrtValue* v : values)
            {
                if (v)
                    api->ReleaseValue (v);
            }
        }
    } outputGuard {api, outputValues};
    const char* inputNames[1] = {inputName};
    const OrtValue* inputs[1] = {inputValue};

    std::atomic<bool> runDone {false};
    std::thread watcher;
    struct WatcherGuard
    {
        std::atomic<bool>& done;
        std::thread& thread;
        ~WatcherGuard ()
        {
            done.store (true, std::memory_order_release);
            if (thread.joinable ())
                thread.join ();
        }
    } watcherGuard {runDone, watcher};
    if (cancel)
    {
        try
        {
            watcher = std::thread ([api, runOptions, cancel, &runDone] () {
                while (! runDone.load (std::memory_order_acquire))
                {
                    if (cancel->load (std::memory_order_acquire))
                    {
                        if (OrtStatus* term = api->RunOptionsSetTerminate (runOptions))
                            api->ReleaseStatus (term);
                        return;
                    }
                    Sleep (2);
                }
            });
        }
        catch (const std::system_error&)
        {
            error = L"无法创建推理监视线程";
            return false;
        }
    }

    const RunObserver observer = g_runObserver.load (std::memory_order_acquire);
    if (observer)
        observer (true);
    status = api->Run (session, runOptions, inputNames, inputs, 1, outputNamePtrs.data (), outputCount,
                       outputValues.data ());
    runDone.store (true, std::memory_order_release);
    if (watcher.joinable ())
        watcher.join ();
    if (observer)
        observer (false);
    if (status)
    {
        if (cancel && cancel->load ())
        {
            api->ReleaseStatus (status);
            error = L"已取消";
        }
        else
        {
            Check (api, status, error);
        }
        return false;
    }

    bool ok = true;
    for (size_t i = 0; i < outputCount && ok; ++i)
    {
        OrtTensorTypeAndShapeInfo* info = nullptr;
        ok = Check (api, api->GetTensorTypeAndShape (outputValues[i], &info), error);
        if (! ok)
            break;
        size_t dims = 0;
        ok = Check (api, api->GetDimensionsCount (info, &dims), error);
        std::vector<int64_t> dimsVec (dims, 0);
        if (ok && dims > 0)
            ok = Check (api, api->GetDimensions (info, dimsVec.data (), dims), error);
        size_t elements = 0;
        if (ok)
            ok = Check (api, api->GetTensorShapeElementCount (info, &elements), error);
        api->ReleaseTensorTypeAndShapeInfo (info);
        if (! ok)
            break;

        float* data = nullptr;
        ok = Check (api, api->GetTensorMutableData (outputValues[i], reinterpret_cast<void**> (&data)), error);
        if (! ok)
            break;
        std::vector<float> values;
        if (data && elements > 0)
            values.assign (data, data + elements);
        outputs.push_back (std::move (values));
        shapes.push_back (std::move (dimsVec));
    }
    return ok;
}

} // namespace Netmusic::Onnx
