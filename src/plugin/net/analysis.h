// Local BPM / key estimation for a cached audio file (Media Foundation decode, Beat This! / S-KEY
// ONNX models first and a built-in DSP fallback).
#pragma once

#include <atomic>
#include <string>

namespace Netmusic::Analysis {

struct Result
{
    bool ok = false;
    double bpm = 0.0;     // raw estimate, 0.01 BPM resolution
    int bpmInt = 0;       // rounded BPM shown in the UI and copied to the clipboard
    int tonic = -1;       // 0 = C ... 11 = B
    bool minor = false;
    std::wstring keyName; // e.g. "C 大调" / "A 小调"
    std::wstring error;   // user facing (Chinese)
    bool cached = false;  // served from the sidecar cache file
};

// Analyzes audioPath. A sidecar cache next to the file (analysis.txt) is reused unless force is set.
Result AnalyzeFile (const std::wstring& audioPath, bool force = false, const std::atomic<bool>* cancel = nullptr);

std::wstring KeyName (int tonic, bool minor);

} // namespace Netmusic::Analysis
