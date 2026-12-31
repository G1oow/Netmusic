#include "onnxrt.h"

#include "runtime.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <onnxruntime_c_api.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <system_error>
#include <thread>

namespace Netmusic::Onnx {

namespace {

// Guards the module handle, API pointer, load-attempt flag, OrtEnv and the live-session count.
// Every access to these globals goes through this mutex, so concurrent first uses never observe
// a half-initialised runtime (the old lock-free "tried but API null" false miss).
std::mutex g_mutex;
HMODULE g_ortModule = nullptr;
const OrtApi* g_api = nullptr;
OrtEnv* g_env = nullptr;
bool g_triedLoad = false;
bool g_shutdownPending = false;
int g_activeSessions = 0;
int g_envCreates = 0;
std::atomic<RunObserver> g_runObserver {nullptr};

bool FileExists (const std::wstring& p)
{
    if (p.empty ())
        return false;
    const DWORD attrs = GetFileAttributesW (p.c_str ());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

// ONNX Runtime reports UTF-8 error messages; convert them to real UTF-16 code units instead of
// widening each byte into a separate wide character (which produced mojibake for non-ASCII text).
std::wstring Utf8ToWide (const char* text, size_t len)
{
    if (! text || len == 0)
        return {};
    const int inputLen = static_cast<int> (std::min<size_t> (len, static_cast<size_t> (INT_MAX)));
    UINT codePage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    int needed = MultiByteToWideChar (codePage, flags, text, inputLen, nullptr, 0);
    if (needed <= 0)
    {
        flags = 0;
        needed = MultiByteToWideChar (codePage, 0, text, inputLen, nullptr, 0);
    }
    if (needed <= 0)
    {
        codePage = CP_ACP;
        needed = MultiByteToWideChar (codePage, 0, text, inputLen, nullptr, 0);
    }
    if (needed <= 0)
        return {};
    std::wstring out (static_cast<size_t> (needed), L'\0');
    MultiByteToWideChar (codePage, flags, text, inputLen, out.data (), needed);
    return out;
}

bool Check (const OrtApi* api, OrtStatus* status, std::wstring& error)
{
    if (! status)
        return true;
    const char* msg = api->GetErrorMessage (status);
    error = L"ONNX Runtime: ";
    if (msg)
        error += Utf8ToWide (msg, std::strlen (msg));
    api->ReleaseStatus (status);
    return false;
}

std::wstring FullPath (const std::wstring& path)
{
    if (path.empty ())
        return {};
    const DWORD needed = GetFullPathNameW (path.c_str (), 0, nullptr, nullptr);
    if (needed == 0)
        return {};
    std::wstring out (needed, L'\0');
    const DWORD written = GetFullPathNameW (path.c_str (), needed, out.data (), nullptr);
    if (written == 0 || written >= needed)
        return {};
    out.resize (written);
    return out;
}

// Caller holds g_mutex. Releases the environment first (so ORT joins its worker threads) and
// then drops the module reference.
void UnloadRuntimeLocked ()
{
    if (g_env && g_api)
    {
        g_api->ReleaseEnv (g_env);
        g_env = nullptr;
    }
    if (g_ortModule)
    {
        FreeLibrary (g_ortModule);
        g_ortModule = nullptr;
    }
    g_api = nullptr;
}

// Caller holds g_mutex. Loads the DLL and resolves the API once; any partial failure (missing
// export, null API base, unsupported API version) unloads the module handle immediately so a
// failed attempt never keeps onnxruntime.dll mapped or locked.
const OrtApi* LoadLocked ()
{
    if (g_api)
        return g_api;
    if (g_triedLoad)
        return nullptr;
    g_triedLoad = true;

    std::wstring dll = Runtime::EnvString (L"NETMUSIC_ONNXRUNTIME_DLL");
    if (! FileExists (dll))
    {
        const std::wstring dir = Runtime::ModuleDir ().wstring ();
        dll = dir.empty () ? std::wstring () : dir + L"\\onnxruntime.dll";
    }
    dll = FullPath (dll);
    if (! FileExists (dll))
        return nullptr;

    // Full path plus search flags that limit dependency resolution to the DLL's own directory
    // and System32 (no current-directory / application-directory planting).
    HMODULE module = LoadLibraryExW (dll.c_str (), nullptr,
                                    LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (! module)
        return nullptr;

    using GetApiBaseFn = const OrtApiBase* (ORT_API_CALL*) ();
    auto getApiBase = reinterpret_cast<GetApiBaseFn> (
        reinterpret_cast<void*> (GetProcAddress (module, "OrtGetApiBase")));
    const OrtApiBase* base = getApiBase ? getApiBase () : nullptr;
    const OrtApi* api = base ? base->GetApi (ORT_API_VERSION) : nullptr;
    if (! api)
    {
        FreeLibrary (module);
        return nullptr;
    }
    g_ortModule = module;
    g_api = api;
    return g_api;
}

// Caller holds g_mutex. Creates the single process-wide OrtEnv on first use.
OrtEnv* EnsureEnvLocked (const OrtApi* api, std::wstring& error)
{
    if (g_env)
        return g_env;
    OrtEnv* env = nullptr;
    if (! Check (api, api->CreateEnv (ORT_LOGGING_LEVEL_WARNING, "netmusic", &env), error) || ! env)
        return nullptr;
    g_env = env;
    ++g_envCreates;
    return g_env;
}

// Caller holds g_mutex. Drops one session/runtime reference and completes a deferred shutdown
// once nothing is using the runtime anymore.
void ReleaseRuntimeLocked ()
{
    if (g_activeSessions > 0)
        --g_activeSessions;
    if (g_shutdownPending && g_activeSessions == 0)
    {
        UnloadRuntimeLocked ();
        g_shutdownPending = false;
        g_triedLoad = false;
    }
}

} // namespace

const OrtApi* Api ()
{
    std::lock_guard<std::mutex> lock (g_mutex);
    if (g_shutdownPending)
        return nullptr;
    return LoadLocked ();
}

void Shutdown ()
{
    std::lock_guard<std::mutex> lock (g_mutex);
    if (g_activeSessions > 0)
    {
        // A Session is still alive on another thread: keep the DLL mapped and only release the
        // environment after the last Session (which released its ORT session) is destroyed.
        g_shutdownPending = true;
        return;
    }
    UnloadRuntimeLocked ();
    g_shutdownPending = false;
    g_triedLoad = false;
}

int EnvCreationCountForTest ()
{
    std::lock_guard<std::mutex> lock (g_mutex);
    return g_envCreates;
}

void SetRunObserverForTest (RunObserver observer)
{
    g_runObserver.store (observer, std::memory_order_release);
}

std::wstring FindModel (const wchar_t* fileName)
{
    const std::wstring envDir = Runtime::EnvString (L"NETMUSIC_MODELS_DIR");
    if (! envDir.empty ())
    {
        // An explicit override also disables the bundled fallback (handy for testing the DSP path).
        const std::wstring candidate = envDir + L"\\" + fileName;
        return FileExists (candidate) ? candidate : std::wstring ();
    }
    const std::wstring dir = Runtime::ModuleDir ().wstring ();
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
    if (session_ && api_)
        api_->ReleaseSession (static_cast<OrtSession*> (session_));
    session_ = nullptr;
    if (holdsRuntime_)
    {
        holdsRuntime_ = false;
        std::lock_guard<std::mutex> lock (g_mutex);
        ReleaseRuntimeLocked ();
    }
}

bool Session::Load (const std::wstring& modelPath, std::wstring& error)
{
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    {
        std::lock_guard<std::mutex> lock (g_mutex);
        if (g_shutdownPending)
        {
            error = L"模型运行库正在卸载";
            return false;
        }
        api = LoadLocked ();
        if (! api)
        {
            error = L"onnxruntime.dll 未找到（应位于插件目录）";
            return false;
        }
        env = EnsureEnvLocked (api, error);
        if (! env)
            return false;
        if (! holdsRuntime_)
        {
            ++g_activeSessions;
            holdsRuntime_ = true;
            api_ = api;
        }
    }
    // From here on this Session keeps a runtime reference, so Shutdown() cannot unload the DLL
    // or release |env| until the Session (and its ORT session) has been destroyed.

    if (session_)
    {
        api->ReleaseSession (static_cast<OrtSession*> (session_));
        session_ = nullptr;
        outputNames_.clear ();
    }

    OrtSessionOptions* options = nullptr;
    if (! Check (api, api->CreateSessionOptions (&options), error) || ! options)
        return false;
    struct SessionOptionsGuard
    {
        const OrtApi* api;
        OrtSessionOptions* options;
        ~SessionOptionsGuard ()
        {
            if (options)
                api->ReleaseSessionOptions (options);
        }
    } optionsGuard {api, options};
    if (! Check (api, api->SetIntraOpNumThreads (options, 2), error))
        return false;
    if (! Check (api, api->SetSessionGraphOptimizationLevel (options, ORT_ENABLE_ALL), error))
        return false;

    OrtSession* session = nullptr;
    OrtStatus* status = api->CreateSession (env, modelPath.c_str (), options, &session);
    if (! Check (api, status, error) || ! session)
        return false;
    api->ReleaseSessionOptions (options);
    optionsGuard.options = nullptr;
    session_ = session;

    OrtAllocator* allocator = nullptr;
    if (! Check (api, api->GetAllocatorWithDefaultOptions (&allocator), error) || ! allocator)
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
    if (outputNames_.empty ())
    {
        error = L"模型没有输出张量";
        return false;
    }
    return true;
}

bool Session::Run (const char* inputName, const float* input, const int64_t* shape, size_t rank,
                   const std::vector<size_t>& expectedOutputElements,
                   std::vector<std::vector<float>>& outputs, std::vector<std::vector<int64_t>>& shapes,
                   std::wstring& error, const std::atomic<bool>* cancel)
{
    const OrtApi* api = api_;
    outputs.clear ();
    shapes.clear ();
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

    const size_t outputCount = outputNames_.size ();
    if (expectedOutputElements.size () != outputCount)
    {
        error = L"ONNX 输出期望配置无效";
        return false;
    }
    for (size_t expected : expectedOutputElements)
    {
        if (expected == 0)
        {
            error = L"ONNX 输出期望配置无效";
            return false;
        }
    }
    if (! input || ! shape || rank == 0 || rank > 8)
    {
        error = L"ONNX 输入尺寸无效";
        return false;
    }
    uint64_t count = 1;
    for (size_t i = 0; i < rank; ++i)
    {
        if (shape[i] <= 0)
        {
            error = L"ONNX 输入尺寸无效";
            return false;
        }
        const uint64_t dim = static_cast<uint64_t> (shape[i]);
        if (count > (std::numeric_limits<uint64_t>::max) () / dim)
        {
            error = L"ONNX 输入尺寸无效";
            return false;
        }
        count *= dim;
    }
    if (count == 0 || count > (std::numeric_limits<size_t>::max) () / sizeof (float))
    {
        error = L"ONNX 输入尺寸无效";
        return false;
    }

    // One OrtRunOptions per inference call: it is released when this call returns. A tiny watcher
    // calls RunOptionsSetTerminate as soon as cancel flips so a long inference stops promptly.
    OrtRunOptions* runOptions = nullptr;
    if (! Check (api, api->CreateRunOptions (&runOptions), error) || ! runOptions)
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
    if (! Check (api, api->CreateCpuMemoryInfo (OrtArenaAllocator, OrtMemTypeDefault, &memInfo), error) ||
        ! memInfo)
        return false;

    OrtValue* inputValue = nullptr;
    OrtStatus* status = api->CreateTensorWithDataAsOrtValue (
        memInfo, const_cast<float*> (input), static_cast<size_t> (count) * sizeof (float), shape, rank,
        ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inputValue);
    api->ReleaseMemoryInfo (memInfo);
    if (! Check (api, status, error) || ! inputValue)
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
        struct InfoGuard
        {
            const OrtApi* api;
            OrtTensorTypeAndShapeInfo* info = nullptr;
            ~InfoGuard ()
            {
                if (info)
                    api->ReleaseTensorTypeAndShapeInfo (info);
            }
        } infoGuard {api};
        if (! Check (api, api->GetTensorTypeAndShape (outputValues[i], &info), error) || ! info)
        {
            if (! info && error.empty ())
                error = L"ONNX 输出张量信息不可用";
            ok = false;
            break;
        }
        infoGuard.info = info;

        ONNXTensorElementDataType elementType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        if (! Check (api, api->GetTensorElementType (info, &elementType), error))
        {
            ok = false;
            break;
        }
        size_t dims = 0;
        if (! Check (api, api->GetDimensionsCount (info, &dims), error))
        {
            ok = false;
            break;
        }
        if (dims > 8)
        {
            error = L"ONNX 输出张量维度异常";
            ok = false;
            break;
        }
        std::vector<int64_t> dimsVec (dims, 0);
        if (dims > 0 && ! Check (api, api->GetDimensions (info, dimsVec.data (), dims), error))
        {
            ok = false;
            break;
        }
        size_t reportedElements = 0;
        if (! Check (api, api->GetTensorShapeElementCount (info, &reportedElements), error))
        {
            ok = false;
            break;
        }
        // Metadata is copied out; release the intermediate shape object before validation/copy.
        api->ReleaseTensorTypeAndShapeInfo (info);
        infoGuard.info = nullptr;

        // Validate the complete tensor metadata before reading a single element of the output
        // buffer: only FLOAT tensors with non-negative dimensions whose product equals both the
        // reported element count and the caller's expectation are safe to copy.
        if (elementType != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
        {
            error = L"ONNX 输出张量类型异常";
            ok = false;
            break;
        }
        bool shapeOk = true;
        uint64_t product = 1;
        for (int64_t d : dimsVec)
        {
            if (d < 0)
            {
                shapeOk = false;
                break;
            }
            const uint64_t ud = static_cast<uint64_t> (d);
            if (ud != 0 && product > (std::numeric_limits<uint64_t>::max) () / ud)
            {
                shapeOk = false;
                break;
            }
            product *= ud;
        }
        if (! shapeOk || product != static_cast<uint64_t> (reportedElements) ||
            product != static_cast<uint64_t> (expectedOutputElements[i]))
        {
            error = L"ONNX 输出张量尺寸异常";
            ok = false;
            break;
        }

        float* data = nullptr;
        if (! Check (api, api->GetTensorMutableData (outputValues[i], reinterpret_cast<void**> (&data)), error))
        {
            ok = false;
            break;
        }
        if (! data)
        {
            error = L"ONNX 输出数据不可用";
            ok = false;
            break;
        }
        std::vector<float> values (data, data + expectedOutputElements[i]);
        outputs.push_back (std::move (values));
        shapes.push_back (std::move (dimsVec));
    }
    if (! ok)
    {
        outputs.clear ();
        shapes.clear ();
        return false;
    }
    return true;
}

} // namespace Netmusic::Onnx
