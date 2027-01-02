// Local BPM / key estimation for a cached audio file (Media Foundation decode, Beat This! for
// tempo and drone-v2 for key, with a built-in DSP fallback).
#pragma once

#include <atomic>
#include <string>

namespace Netmusic::Analysis {

struct Result
{
    bool ok = false;
    double bpm = 0.0;     // integer BPM estimate as a double (rounded; UI and clipboard show the integer)
    int bpmInt = 0;       // the same integer BPM (diagnostics/logs)
    int tonic = -1;       // 0 = C ... 11 = B
    bool minor = false;
    std::wstring keyName; // e.g. "C 大调" / "A 小调"
    std::wstring error;   // user facing (Chinese)
    bool cached = false;  // served from the sidecar cache file
    bool bpmFromModel = false; // BPM came from Beat This! (false = DSP fallback)
    bool keyFromModel = false; // key came from drone-v2 (false = DSP fallback)
};

// Analyzes audioPath. A sidecar cache next to the file (analysis.txt) is reused unless force is set.
// The sidecar is only written for full model results (no DSP fallback in either dimension).
Result AnalyzeFile (const std::wstring& audioPath, bool force = false, const std::atomic<bool>* cancel = nullptr);

std::wstring KeyName (int tonic, bool minor);

} // namespace Netmusic::Analysis
