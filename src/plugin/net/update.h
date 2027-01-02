// In-plugin updater core: GitHub Releases check, verified installer download and installer
// launch. Self-contained (http/json/text/runtime + Win32/CNG/shell) so the console tests can
// link it directly; it never references UI symbols.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

#include "http.h"

namespace Netmusic::Update {

// Test seam (same gate as NETMUSIC_API_BASE): honored only while Runtime::TestMode() is on and
// the value is an http:// loopback base URL (127.0.0.1 / localhost / [::1]).
inline constexpr wchar_t kUpdateApiBaseEnv[] = L"NETMUSIC_UPDATE_API_BASE";

// --- pure helpers (offline unit-tested) ---------------------------------------------------
struct Version
{
    int major = 0;
    int minor = 0;
    int patch = 0;
};
// Strict X.Y.Z: three non-negative decimal components, nothing else (no prefix, no suffix).
bool ParseStrictVersion (const std::wstring& text, Version& out);
// Optional single leading v/V then strict X.Y.Z (used for Release tag_name).
bool ParseTagVersion (const std::wstring& tag, Version& out);
// Numeric three-part comparison: -1 (a < b), 0 (equal), 1 (a > b).
int CompareVersions (const Version& a, const Version& b);
std::wstring FormatVersion (const Version& v);
// Current plugin version from the generated NETMUSIC_VERSION_UTF8 macro.
std::wstring CurrentVersion ();

// Production API endpoint (https only).
std::wstring ProductionApiUrl ();
// Effective API URL. Production unless Runtime::TestMode() is on AND NETMUSIC_UPDATE_API_BASE
// is an http:// loopback base; then the override is used as a BASE and the fixed suffix
// "/repos/G1oow/Netmusic/releases/latest" is appended (trailing '/' of the base is stripped).
std::wstring EffectiveApiUrl ();
// True exactly when the loopback test override above is in effect. Gates http asset URLs.
bool ApiOverrideActive ();

// True when |url| is acceptable as a release asset URL: https always; http only while
// |testLoopbackActive| is true and the host is a loopback address (127.0.0.1 / localhost / ::1).
bool IsAllowedAssetUrl (const std::wstring& url, bool testLoopbackActive, std::wstring& error);

// Parses a "<sha256>  <file>" .sha256 document: UTF-8 BOM and CRLF/LF tolerated, the first
// non-empty line must carry a 64-hex hash (case-insensitive, returned lower-case) and a file
// name token (optional leading '*' tolerated) exactly equal to |expectedSetupName|.
bool ParseSha256File (const std::string& content, const std::wstring& expectedSetupName,
                      std::wstring& outHexLower, std::wstring& error);

// CNG (bcrypt.lib) SHA-256. Lower-case 64-char hex; empty string on failure (|error| set).
std::wstring Sha256Hex (const void* data, size_t len, std::wstring* error = nullptr);
bool Sha256FileHex (const std::wstring& path, std::wstring& outHexLower, std::wstring& error);

// --- release metadata ---------------------------------------------------------------------
enum class CheckOutcome
{
    Error,
    UpToDate,       // latest == current
    Ahead,          // current > latest (development builds)
    NewerAvailable, // latest > current and both release assets were found
};
struct ReleaseInfo
{
    std::wstring tagName;
    std::wstring version;   // X.Y.Z
    std::wstring setupName; // Netmusic-<X.Y.Z>-win-x64-setup.exe (public release naming)
    std::wstring exeUrl;
    std::wstring shaUrl;
    uint64_t exeSize = 0; // 0 = asset did not carry a size
};
struct CheckResult
{
    CheckOutcome outcome = CheckOutcome::Error;
    bool cancelled = false;
    ReleaseInfo release;
    std::wstring currentVersion;
    std::wstring error;
};
// Pure parser for a GitHub "releases/latest" JSON body compared with |currentVersion|.
CheckResult ParseLatestReleaseJson (const std::string& body, const std::wstring& currentVersion);
// Performs the API request (body limit 8 MiB, connect 10 s / receive 20 s) and parses it.
CheckResult CheckLatest (const std::wstring& currentVersion, const Http::CancelToken* cancel = nullptr);

// --- download & verification ---------------------------------------------------------------
struct DownloadResult
{
    bool ok = false;
    bool cancelled = false;
    std::wstring version;
    std::wstring setupName;
    std::wstring setupPath;      // final verified file under <dataDir>/updates/
    std::wstring expectedSha256; // lower-case hex from the .sha256 asset
    uint64_t bytes = 0;
    std::wstring error;
};
// Downloads <setupName>.sha256 (<= 64 KiB) and streams the installer to <updates>\<name>.part,
// then verifies >= 1024 bytes, MZ header, asset size (when > 0) and the SHA-256 before
// atomically replacing the final file. Any failure/cancel deletes the .part file and leaves a
// previously verified final file untouched. progress is called throttled (>= 100 ms).
DownloadResult DownloadRelease (const ReleaseInfo& release, const std::wstring& dataDir,
                                const Http::CancelToken* cancel = nullptr,
                                const std::function<void (uint64_t got, uint64_t total)>& progress = {});
struct VerifyResult
{
    bool ok = false;
    std::wstring actualSha256;
    std::wstring error;
};
// Re-hashes the on-disk installer and compares it with the verified hash (case-insensitive).
VerifyResult VerifyDownloadedPackage (const std::wstring& setupPath, const std::wstring& expectedSha256);

// --- installer launch ---------------------------------------------------------------------
struct InstallLocation
{
    bool found = false;
    bool allUsers = false;
    std::wstring installDir; // InstallLocation without trailing separators (empty when unknown)
    std::wstring keyPath;    // diagnostic only
};
// Read-only lookup (KEY_READ | KEY_WOW64_64KEY): HKCU NSIS -> HKLM NSIS -> HKCU Inno -> HKLM Inno.
InstallLocation ReadInstallLocation ();
// "/CURRENTUSER|/ALLUSERS [ /DIR=\"<dir>\" ] /WAIT_PID=<pid>"; never /VERYSILENT, /SILENT or /S.
// Returns an empty string when the install directory cannot be embedded safely.
std::wstring BuildInstallerParams (const InstallLocation& loc, unsigned long pid);
struct LaunchResult
{
    bool ok = false;
    std::wstring error;
    std::wstring params;
};
// ShellExecuteW("open", setupExePath, params, SW_SHOWNORMAL); never terminates the host process.
LaunchResult LaunchInstaller (const std::wstring& setupExePath, const InstallLocation& loc, unsigned long pid);

} // namespace Netmusic::Update
