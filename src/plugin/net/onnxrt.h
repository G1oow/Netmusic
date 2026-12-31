// Minimal ONNX Runtime loader for the local beat/key models.
// onnxruntime.dll is loaded at runtime from the plugin directory (no import library, no
// system-wide install); only the small subset of the C API used by the models is resolved.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

struct OrtApi;

namespace Netmusic::Onnx {

// Directory containing the current module (the plugin DLL or the test executable).
std::wstring ModuleDir ();

// Lazily loads onnxruntime.dll (NETMUSIC_ONNXRUNTIME_DLL, then <module dir>\onnxruntime.dll).
// Returns nullptr when the runtime is unavailable.
const OrtApi* Api ();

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

    // One float input (by name) -> all float outputs, flattened, with their shapes.
    // A per-call OrtRunOptions terminates the inference when cancel flips to true while it runs.
    bool Run (const char* inputName, const float* input, const int64_t* shape, size_t rank,
              std::vector<std::vector<float>>& outputs, std::vector<std::vector<int64_t>>& shapes,
              std::wstring& error, const std::atomic<bool>* cancel = nullptr);

private:
    void* session_ = nullptr;
    std::vector<std::string> outputNames_;
};

} // namespace Netmusic::Onnx
