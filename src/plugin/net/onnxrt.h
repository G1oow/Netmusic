// Minimal ONNX Runtime loader for the local beat/key models.
// onnxruntime.dll is loaded at runtime from the plugin directory (no import library, no
// system-wide install); only the small subset of the C API used by the models is resolved.
// Loading and unloading are serialized: Api() lazily loads the DLL and OrtEnv under a mutex,
// and Shutdown() releases them after every live Session has been destroyed.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

struct OrtApi;

namespace Netmusic::Onnx {

// Lazily loads onnxruntime.dll (NETMUSIC_ONNXRUNTIME_DLL, then <module dir>\onnxruntime.dll).
// Thread-safe: concurrent first calls wait for the single load attempt instead of mistaking an
// in-progress load for an unavailable runtime. Returns nullptr when the runtime is unavailable.
const OrtApi* Api ();

// Releases the OrtEnv and unloads onnxruntime.dll. Called from DeinitModule after the host has
// closed every editor view (their analysis threads are joined on teardown); if a Session is
// still alive the unload is deferred until the last Session is destroyed. Shutdown is sticky:
// Api() and Session::Load() refuse to reload until Init() re-arms the loader for a new
// InitDll/ExitDll module cycle, so a late stray thread can never re-lock the DLL after ExitDll.
// Idempotent.
void Shutdown ();

// Re-arms lazy loading for a new module cycle (InitModule / InitDll); clears the sticky
// Shutdown state without loading anything by itself.
void Init ();

// Test seam (never used in production): number of OrtEnv objects successfully created so far.
int EnvCreationCountForTest ();

// Resolves a bundled model file: NETMUSIC_MODELS_DIR, then <module>\..\Resources,
// then <module>\models. Returns an empty string when none of them exist.
std::wstring FindModel (const wchar_t* fileName);

// Test seam (never set in production): observer invoked with true right before an inference Run
// enters ONNX Runtime and false after it returns, so tests can cancel deterministically inside Run.
using RunObserver = void (*) (bool entered);
void SetRunObserverForTest (RunObserver observer);

class Session
{
public:
    Session () = default;
    ~Session ();
    Session (const Session&) = delete;
    Session& operator= (const Session&) = delete;

    bool Load (const std::wstring& modelPath, std::wstring& error);

    // One float input (by name) -> all float outputs, flattened, with their shapes. Every output
    // must be a FLOAT tensor whose rank and dimensions exactly match expectedOutputShapes[i] and
    // whose element count matches the shape's product; any mismatch fails before output data is
    // read or copied, and partial results are cleared.
    // A per-call OrtRunOptions terminates the inference when cancel flips to true while it runs.
    bool Run (const char* inputName, const float* input, const int64_t* shape, size_t rank,
              const std::vector<std::vector<int64_t>>& expectedOutputShapes,
              std::vector<std::vector<float>>& outputs, std::vector<std::vector<int64_t>>& shapes,
              std::wstring& error, const std::atomic<bool>* cancel = nullptr);

private:
    void* session_ = nullptr;
    const OrtApi* api_ = nullptr;
    bool holdsRuntime_ = false;
    std::vector<std::string> outputNames_;
};

} // namespace Netmusic::Onnx
