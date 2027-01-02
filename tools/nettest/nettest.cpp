// Console test harness for the Netease backend: build\nettest.exe <command> [args...]
#include "analysis.h"
#include "audio.h"
#include "beatmodel.h"
#include "keymodel.h"
#include "onnxrt.h"

#include "fetch.h"
#include "http.h"
#include "json.h"
#include "netease.h"
#include "qrcode.h"
#include "runtime.h"
#include "text.h"
#include "update.h"
#include "weapi.h"
#include "../testhttp/testhttp.h"
#include "../testwav/testwav.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <cwchar>
#include <filesystem>
#include <iterator>
#include <utility>
#include <fstream>
#include <sstream>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

using namespace Netmusic;

namespace {

void Print (const std::wstring& key, const std::wstring& value)
{
    const std::string line = Text::ToUtf8 (key) + "=" + Text::ToUtf8 (value) + "\n";
    std::fwrite (line.data (), 1, line.size (), stdout);
}

std::wstring Join (int argc, wchar_t** argv, int from)
{
    std::wstring s;
    for (int i = from; i < argc; ++i)
    {
        if (i > from)
            s += L" ";
        s += argv[i];
    }
    return s;
}

int CmdParse (int argc, wchar_t** argv)
{
    const Netease::ParseResult r = Netease::ParseShareText (Join (argc, argv, 2));
    Print (L"ok", r.ok ? L"true" : L"false");
    if (r.ok)
        Print (L"songId", std::to_wstring (r.songId));
    else
        Print (L"error", r.error);
    return r.ok ? 0 : 1;
}

int CmdDetail (int argc, wchar_t** argv)
{
    const int64_t id = argc > 2 ? std::wcstoll (argv[2], nullptr, 10) : 0;
    Config cfg = Config::Load ();
    if (argc > 3)
        cfg.cookie = Text::NormalizeCookie (argv[3]);
    Netease::Track track;
    std::wstring err;
    const bool ok = Netease::FetchTrack (id, cfg, track, err);
    Print (L"ok", ok ? L"true" : L"false");
    if (! ok)
    {
        Print (L"error", err);
        return 1;
    }
    Print (L"id", std::to_wstring (track.id));
    Print (L"title", track.title);
    Print (L"artists", track.ArtistsText ());
    Print (L"album", track.album);
    Print (L"cover", track.coverUrl);
    Print (L"durationMs", std::to_wstring (track.durationMs));
    Print (L"fee", std::to_wstring (track.fee));
    return 0;
}

int CmdUrl (int argc, wchar_t** argv)
{
    const int64_t id = argc > 2 ? std::wcstoll (argv[2], nullptr, 10) : 0;
    Config cfg = Config::Load ();
    const int br = argc > 3 ? static_cast<int> (std::wcstol (argv[3], nullptr, 10)) : Fetch::QualityToBr (cfg.quality);
    Netease::UrlInfo info;
    std::wstring err;
    const bool ok = Netease::FetchUrl (id, cfg, br, info, err);
    Print (L"ok", ok ? L"true" : L"false");
    if (! ok)
    {
        Print (L"error", err);
        return 1;
    }
    Print (L"requestedBr", std::to_wstring (br));
    Print (L"hasUrl", info.hasUrl ? L"true" : L"false");
    Print (L"br", std::to_wstring (info.br));
    Print (L"type", info.type);
    Print (L"size", std::to_wstring (info.size));
    Print (L"md5", info.md5);
    Print (L"code", std::to_wstring (info.code));
    Print (L"urlHead", info.url.substr (0, 80));
    return info.hasUrl ? 0 : 2;
}

int CmdFetch (int argc, wchar_t** argv)
{
    Config cfg = Config::Load ();
    if (const wchar_t* env = _wgetenv (L"NETMUSIC_TEST_COOKIE"))
        if (env[0] != 0)
            cfg.cookie = Text::NormalizeCookie (env);
    Fetch::Callbacks cb;
    cb.onStage = [] (const std::wstring& stage) { Print (L"stage", stage); };
    int lastBucket = -1;
    cb.onProgress = [&lastBucket] (uint64_t got, uint64_t total) {
        const int bucket = total ? static_cast<int> ((got * 10) / total) : 0;
        if (bucket != lastBucket)
        {
            lastBucket = bucket;
            wchar_t buf[96];
            std::swprintf (buf, 96, L"%llu/%llu", static_cast<unsigned long long> (got),
                           static_cast<unsigned long long> (total));
            Print (L"progress", buf);
        }
    };
    const Fetch::Result r = Fetch::Run (Join (argc, argv, 2), cfg, cb);
    Print (L"ok", r.ok ? L"true" : L"false");
    if (! r.ok)
    {
        Print (L"errorKind", r.errorKind);
        Print (L"errorCategory", r.errorCategory);
        Print (L"errorDetail", r.errorDetail);
        Print (L"error", r.message);
        return 1;
    }
    Print (L"songId", std::to_wstring (r.track.id));
    Print (L"title", r.track.title);
    Print (L"artists", r.track.ArtistsText ());
    Print (L"album", r.track.album);
    Print (L"cover", r.track.coverUrl);
    Print (L"durationMs", std::to_wstring (r.track.durationMs));
    Print (L"type", r.url.type);
    Print (L"br", std::to_wstring (r.url.br));
    Print (L"serverMd5", r.url.md5);
    Print (L"filePath", r.filePath);
    Print (L"fileSize", std::to_wstring (r.fileSize));
    Print (L"cached", r.cached ? L"true" : L"false");
    Print (L"downgraded", r.downgraded ? L"true" : L"false");
    Print (L"qualityTag", r.qualityTag);
    Print (L"qualityNote", r.qualityNote);
    Print (L"message", r.message);
    Print (L"fileMd5", Http::Md5File (r.filePath));
    return 0;
}

int CmdResolve (int argc, wchar_t** argv)
{
    const std::wstring url = argc > 2 ? argv[2] : L"";
    std::wstring err;
    const std::wstring headers = L"User-Agent: " + Http::UserAgent () + L"\r\nAccept: */*\r\n";
    const std::wstring finalUrl = Http::ResolveFinalUrl (url, headers, &err);
    Print (L"ok", finalUrl.empty () ? L"false" : L"true");
    Print (L"finalUrl", finalUrl);
    if (! err.empty ())
        Print (L"error", err);
    return finalUrl.empty () ? 1 : 0;
}
int CmdPaths (int argc, wchar_t** argv)
{
    Path moduleDir = Runtime::ModuleDir ();
    for (int i = 2; i < argc; ++i)
    {
        if (std::wstring (argv[i]) == L"--module-dir" && i + 1 < argc)
            moduleDir = Path (argv[++i]);
    }
    const Path repoRoot = Runtime::RepoRootForModuleDir (moduleDir);
    const Path localAppData = Runtime::LocalAppDataDir ();
    const Path defaultDataDir = Runtime::DefaultDataDirForModuleDir (moduleDir);
    const std::wstring overrideDir = Runtime::EnvString (L"NETMUSIC_DATA_DIR");
    const Path dataDir = ! overrideDir.empty () ? Path (overrideDir) : defaultDataDir;
    Print (L"moduleDir", moduleDir.wstring ());
    Print (L"repoRoot", repoRoot.wstring ());
    Print (L"fallback", repoRoot.empty () ? L"true" : L"false");
    Print (L"mode", ! overrideDir.empty () ? L"override" : (repoRoot.empty () ? L"installed" : L"repo"));
    Print (L"localAppData", localAppData.wstring ());
    Print (L"defaultDataDir", defaultDataDir.wstring ());
    Print (L"dataDir", dataDir.wstring ());
    Print (L"cacheDir", (dataDir / L"cache").wstring ());
    Print (L"configPath", (dataDir / L"config.json").wstring ());
    return 0;
}

int CmdConfig ()
{
    const Config original = Config::Load ();
    Config test;
    test.cookie = L"MUSIC_U=roundtrip_test_value; __csrf=abc";
    test.quality = L"exhigh";
    test.font = L"Microsoft YaHei";
    test.zoom = 110;
    std::wstring err;
    if (! test.SaveFields (kCfgAll, &err))
    {
        Print (L"error", err);
        return 1;
    }
    const Config loaded = Config::Load ();
    const bool ok = loaded.cookie == test.cookie && loaded.quality == test.quality && loaded.font == test.font &&
                    loaded.zoom == test.zoom;
    Print (L"cookie", loaded.cookie);
    Print (L"quality", loaded.quality);
    Print (L"font", loaded.font);
    Print (L"zoom", std::to_wstring (loaded.zoom));
    Print (L"roundtrip", ok ? L"ok" : L"MISMATCH");
    // Restore whatever was there before the test.
    original.SaveFields (kCfgAll);
    return ok ? 0 : 1;
}

// Normalized, separator-trimmed directory key for comparing NETMUSIC_DATA_DIR with the real dir.
std::wstring NormDirKey (const Path& p)
{
    std::wstring s = p.lexically_normal ().wstring ();
    while (s.size () > 1 && (s.back () == L'\\' || s.back () == L'/'))
        s.pop_back ();
    return s;
}

// True only when NETMUSIC_DATA_DIR points somewhere other than the real runtime data directory
// (an isolated test dir is cleared without --yes; the real directory always needs --yes).
bool IsIsolatedDataDir ()
{
    const std::wstring overrideDir = Runtime::EnvString (L"NETMUSIC_DATA_DIR");
    if (overrideDir.empty ())
        return false;
    const std::wstring a = NormDirKey (Path (overrideDir));
    const std::wstring b = NormDirKey (Runtime::DefaultDataDir ());
    return _wcsicmp (a.c_str (), b.c_str ()) != 0;
}

// Clear-cache CLI (T04): clearing the real data directory requires an explicit --yes; an isolated
// data directory (NETMUSIC_DATA_DIR pointing elsewhere) is cleared without confirmation.
bool ClearCacheCliAllowed (bool isolated, bool confirmed)
{
    return isolated || confirmed;
}

int CmdClearCache (int argc, wchar_t** argv)
{
    bool confirmed = false;
    for (int i = 2; i < argc; ++i)
        if (std::wstring (argv[i]) == L"--yes" || std::wstring (argv[i]) == L"-y")
            confirmed = true;
    const bool isolated = IsIsolatedDataDir ();
    if (! ClearCacheCliAllowed (isolated, confirmed))
    {
        Print (L"error", L"clear-cache 会删除当前数据目录的缓存：" + Runtime::CacheDir ().wstring () +
                             L"；请附加 --yes 显式确认（隔离测试目录免确认）");
        return 2;
    }
    const Runtime::CacheClearResult res = Runtime::ClearCache ();
    Print (L"ok", res.ok ? L"true" : L"false");
    Print (L"removedFiles", std::to_wstring (res.removedFiles));
    if (! res.error.empty ())
        Print (L"error", res.error);
    std::error_code ec;
    Print (L"cacheDirExists", std::filesystem::exists (Runtime::CacheDir (), ec) ? L"true" : L"false");
    Print (L"configStillExists", std::filesystem::exists (Runtime::ConfigPath (), ec) ? L"true" : L"false");
    return res.ok ? 0 : 1;
}

int CmdCrypto (int argc, wchar_t** argv)
{
    // nettest rsa <secret>   |   nettest aes <plain> <key16>
    if (argc > 2 && std::wstring (argv[1]) == L"rsa" && argc > 2)
    {
        Print (L"rsa", Text::ToWide (Weapi::RsaEncryptSecret (Text::ToUtf8 (argv[2]))));
        return 0;
    }
    if (argc > 3 && std::wstring (argv[1]) == L"aes")
    {
        Print (L"aes", Text::ToWide (Weapi::AesCbcBase64 (Text::ToUtf8 (argv[2]), Text::ToUtf8 (argv[3]))));
        return 0;
    }
    Print (L"error", L"usage: nettest rsa <secret> | aes <plain> <key16>");
    return 1;
}

int CmdAnalyze (int argc, wchar_t** argv)
{
    if (argc < 3)
    {
        Print (L"error", L"usage: nettest analyze <audioPath> [--force]");
        return 2;
    }
    const std::wstring path = argv[2];
    const bool force = argc > 3 && std::wstring (argv[3]) == L"--force";
    const ULONGLONG t0 = GetTickCount64 ();
    const Analysis::Result r = Analysis::AnalyzeFile (path, force, nullptr);
    Print (L"ok", r.ok ? L"true" : L"false");
    if (! r.ok)
    {
        Print (L"error", r.error);
        return 1;
    }
    wchar_t buf[64];
    std::swprintf (buf, 64, L"%.2f", r.bpm);
    Print (L"bpm", buf);
    Print (L"bpmInt", std::to_wstring (r.bpmInt));
    Print (L"tonic", std::to_wstring (r.tonic));
    Print (L"minor", r.minor ? L"true" : L"false");
    Print (L"key", r.keyName);
    Print (L"cached", r.cached ? L"true" : L"false");
    Print (L"bpmFromModel", r.bpmFromModel ? L"true" : L"false");
    Print (L"keyFromModel", r.keyFromModel ? L"true" : L"false");
    Print (L"elapsedMs", std::to_wstring (GetTickCount64 () - t0));
    return 0;
}

int CmdBeatGen (int argc, wchar_t** argv)
{
    // nettest beatgen <out.wav> <bpm> <tonic 0..11> <major|minor> [seconds]
    if (argc < 6)
    {
        Print (L"error", L"usage: nettest beatgen <out.wav> <bpm> <tonic> <major|minor> [seconds]");
        return 2;
    }
    const double bpm = std::wcstod (argv[3], nullptr);
    const int tonic = static_cast<int> (std::wcstol (argv[4], nullptr, 10));
    const bool minor = std::wstring (argv[5]) == L"minor";
    const double seconds = argc > 6 ? std::wcstod (argv[6], nullptr) : 24.0;
    const bool ok = TestWav::Write (std::filesystem::path (argv[2]), bpm, tonic, minor, seconds);
    Print (L"ok", ok ? L"true" : L"false");
    return ok ? 0 : 1;
}

int CmdLogMel (int argc, wchar_t** argv)
{
    if (argc < 3)
    {
        Print (L"error", L"usage: nettest logmel <audioPath>");
        return 2;
    }
    Audio::Pcm pcm;
    std::wstring error;
    if (! Audio::DecodeMono (argv[2], 22050, pcm, error))
    {
        Print (L"error", error);
        return 1;
    }
    int frames = 0;
    const std::vector<float> mel = BeatModel::ComputeLogMel (pcm.mono.data (), pcm.mono.size (), frames);
    Print (L"frames", std::to_wstring (frames));
    Print (L"samples", std::to_wstring (pcm.mono.size ()));
    wchar_t buf[64];
    for (int f = 0; f < 3 && f < frames; ++f)
    {
        std::wstring row;
        for (int j = 0; j < 5; ++j)
        {
            std::swprintf (buf, 64, L"%.4f", mel[static_cast<size_t> (f) * 128 + j]);
            if (j)
                row += L" ";
            row += buf;
        }
        Print (L"frame" + std::to_wstring (f), row);
    }
    return 0;
}
// Log-magnitude CQT dump for the key model front end (row-major bin * frames + frame), used to
// compare against the librosa reference in scratch: nettest keycqt <audioPath> [dump.bin].
int CmdKeyCqt (int argc, wchar_t** argv)
{
    if (argc < 3)
    {
        Print (L"error", L"usage: nettest keycqt <audioPath> [dump.bin]");
        return 2;
    }
    Audio::Pcm pcm;
    std::wstring error;
    if (! Audio::DecodeMono (argv[2], 22050, pcm, error))
    {
        Print (L"error", error);
        return 1;
    }
    int frames = 0;
    const ULONGLONG cqtStart = GetTickCount64 ();
    const std::vector<float> cqt = KeyModel::ComputeLogCqt (pcm.mono.data (), pcm.mono.size (), 22050, frames);
    const ULONGLONG cqtMs = GetTickCount64 () - cqtStart;
    Print (L"frames", std::to_wstring (frames));
    Print (L"samples", std::to_wstring (pcm.mono.size ()));
    Print (L"cqtMs", std::to_wstring (cqtMs));
    if (frames <= 0)
    {
        Print (L"error", L"key CQT failed");
        return 1;
    }
    if (argc > 3)
    {
        std::ofstream out (argv[3], std::ios::binary | std::ios::trunc);
        const int32_t frameCount = frames;
        out.write ("CQT1", 4);
        out.write (reinterpret_cast<const char*> (&frameCount), 4);
        out.write (reinterpret_cast<const char*> (cqt.data ()),
                   static_cast<std::streamsize> (cqt.size () * sizeof (float)));
        Print (L"dump", std::wstring (argv[3]) + (out ? L" ok" : L" failed"));
    }
    wchar_t buf[64];
    for (int f = 0; f < 2 && f < frames; ++f)
    {
        std::wstring row;
        for (int b = 0; b < 5; ++b)
        {
            std::swprintf (buf, 64, L"%.6f", cqt[static_cast<size_t> (b) * frames + f]);
            if (b)
                row += L" ";
            row += buf;
        }
        Print (L"frame" + std::to_wstring (f), row);
    }
    return 0;
}
int CmdQrKey ()
{
    const Netease::QrKey r = Netease::FetchQrKey ();
    Print (L"ok", r.ok ? L"true" : L"false");
    Print (L"code", std::to_wstring (r.code));
    if (r.ok)
    {
        Print (L"unikey", r.key);
        Print (L"qrUrl", Netease::QrLoginUrl (r.key));
    }
    else
    {
        Print (L"error", r.error);
    }
    return r.ok ? 0 : 1;
}

int CmdQrCheck (int argc, wchar_t** argv)
{
    const std::wstring key = argc > 2 ? argv[2] : L"";
    const Netease::QrCheck r = Netease::CheckQrLogin (key);
    const wchar_t* status = L"error";
    switch (r.status)
    {
    case Netease::QrStatus::Waiting: status = L"waiting"; break;
    case Netease::QrStatus::Scanned: status = L"scanned"; break;
    case Netease::QrStatus::Confirmed: status = L"confirmed"; break;
    case Netease::QrStatus::Expired: status = L"expired"; break;
    default: break;
    }
    Print (L"status", status);
    Print (L"code", std::to_wstring (r.code));
    Print (L"message", r.message);
    Print (L"nickname", r.nickname);
    // Never print the cookie itself: only whether a MUSIC_U session was captured.
    Print (L"cookieSet", r.cookie.empty () ? L"false" : L"true");
    Print (L"hasMusicU", r.cookie.find (L"MUSIC_U=") != std::wstring::npos ? L"true" : L"false");
    if (r.status == Netease::QrStatus::Error)
        return 1;
    return r.status == Netease::QrStatus::Confirmed && r.cookie.empty () ? 2 : 0;
}

int CmdQr (int argc, wchar_t** argv)
{
    // nettest qr <text> [out.pgm]: prints the QR summary and optionally writes a P5 PGM
    // (quiet zone 4 modules, 6 px per module) for external decoder checks (e.g. jsQR).
    if (argc < 3)
    {
        Print (L"error", L"usage: nettest qr <text> [out.pgm]");
        return 2;
    }
    QrCode::Matrix m;
    const bool ok = QrCode::Encode (Text::ToUtf8 (argv[2]), m);
    Print (L"ok", ok ? L"true" : L"false");
    if (! ok)
        return 1;
    Print (L"version", std::to_wstring (m.version));
    Print (L"size", std::to_wstring (m.size));
    int dark = 0;
    for (const uint8_t v : m.modules)
        dark += v ? 1 : 0;
    Print (L"dark", std::to_wstring (dark));
    if (argc > 3)
    {
        const int scale = 6;
        const int quiet = 4;
        const int dim = (m.size + quiet * 2) * scale;
        std::FILE* f = nullptr;
        if (_wfopen_s (&f, argv[3], L"wb") != 0 || ! f)
        {
            Print (L"pgm", L"write-failed");
            return 1;
        }
        std::fprintf (f, "P5\n%d %d\n255\n", dim, dim);
        for (int py = 0; py < dim; ++py)
        {
            for (int px = 0; px < dim; ++px)
            {
                const int mx = px / scale - quiet;
                const int my = py / scale - quiet;
                std::fputc (m.at (mx, my) ? 0 : 255, f);
            }
        }
        std::fclose (f);
        Print (L"pgm", argv[3]);
    }
    return 0;
}

int CmdSetCookie ()
{
    // Synthetic header blob: multiple Set-Cookie lines, Expires commas, unrelated cookies first.
    Http::Result r;
    r.rawHeaders = L"HTTP/1.1 200 OK\r\n"
                   L"Set-Cookie: NMTID=nm-test-value; Max-Age=315360000; Expires=Sun, 14 Dec 2036 11:22:45 GMT; Path=/; Domain=music.163.com\r\n"
                   L"Set-Cookie: MUSIC_U=music-u-test-value; Max-Age=1296000; Path=/; HttpOnly\r\n"
                   L"Set-Cookie: __csrf=csrf-test-value; Path=/\r\n"
                   L"Content-Type: application/json\r\n"
                   L"\r\n";
    const std::wstring musicU = Http::SetCookieValue (r, L"MUSIC_U");
    const std::wstring csrf = Http::SetCookieValue (r, L"__csrf");
    const std::wstring nmtid = Http::SetCookieValue (r, L"NMTID");
    const std::wstring missing = Http::SetCookieValue (r, L"NOT_THERE");
    Print (L"musicU", musicU == L"music-u-test-value" ? L"ok" : L"bad");
    Print (L"csrf", csrf == L"csrf-test-value" ? L"ok" : L"bad");
    Print (L"nmtid", nmtid == L"nm-test-value" ? L"ok" : L"bad");
    Print (L"missingEmpty", missing.empty () ? L"ok" : L"bad");
    const bool ok = musicU == L"music-u-test-value" && csrf == L"csrf-test-value" &&
                    nmtid == L"nm-test-value" && missing.empty ();
    Print (L"ok", ok ? L"true" : L"false");
    return ok ? 0 : 1;
}

void TCheck (bool& ok, const std::wstring& name, bool pass)
{
    Print (name, pass ? L"ok" : L"bad");
    if (! pass)
        ok = false;
}

int CmdCryptoTest ()
{
    bool ok = true;
    struct AesCase
    {
        const char* plain;
        const char* key;
        const char* expected;
    };
    const AesCase aesCases[] = {
        {"", "0CoJUm6Qyw8W8jud", "1xTJV2ZGPuPADQZntVnwzA=="},
        {"{\"ids\":[1333340512],\"br\":999000}", "0123456789abcdef",
         "9quzuZ7QPBPr0H4rMtzwhIGxc7I8vORVu38uHNm6GdXrkAFtmAF/SYxCO0bUZmoC"},
        {"hello netease weapi", "abcdefghijklmnop", "sbvL+YNAuz0gqMjZS23+lxrN/+rsTSYThtJgQbSCQyg="},
    };
    for (size_t i = 0; i < sizeof (aesCases) / sizeof (aesCases[0]); ++i)
    {
        const std::string got = Weapi::AesCbcBase64 (aesCases[i].plain, aesCases[i].key);
        TCheck (ok, L"aes" + std::to_wstring (i), got == aesCases[i].expected);
        if (got != aesCases[i].expected)
            Print (L"aesGot" + std::to_wstring (i), Text::ToWide (got));
    }
    const char* rsaExpected0 =
        "35701388baf89fed412e11269b9c76625d095ecaf17f03fa018abe19ea2d38b949debf242ee39a71ca1f6cda71b1b86a45aa909ee27f7e78e267d34e732f0de948206c3340a788d0003372183e2f753c1f78b66ac23d134ac1fc9b993156520ea826b8aa89a962d4491b4b8d7e08738e1da9b07aa39bf4a7ef0b1c210728cd52";
    const char* rsaExpected1 =
        "bf50d0bcf56833b06d8d1219496a452a1d860fd58a14c0aafba3e770104ca77dc6856cb310ed3309039e6865081be4ddc2df52663373b20b70ac25b4d0c6ca466daef6b50174e93536e2d580c49e70649ad1936584899e85722eb83ceddfb4f56c1172fca5e60592d0e6ee3e8e02be1fe6e53f285b0389162d8e6ddc553857cd";
    TCheck (ok, L"rsa0", Weapi::RsaEncryptSecret ("0123456789abcdef") == rsaExpected0);
    TCheck (ok, L"rsa1", Weapi::RsaEncryptSecret ("0CoJUm6Qyw8W8jud") == rsaExpected1);
    TCheck (ok, L"uri", Weapi::EncodeURIComponent ("a b/c") == "a%20b%2Fc");
    Print (L"cryptotest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

int CmdParseTest ()
{
    bool ok = true;
    struct ParseCase
    {
        const wchar_t* text;
        int64_t expected;
    };
    const ParseCase valid[] = {
        {L"https://music.163.com/song?id=1333340512", 1333340512},
        {L"https://y.music.163.com/m/song?id=186016&uct=abc", 186016},
        {L"https://music.163.com/#/song?id=1234567", 1234567},
        {L"分享周杰伦的单曲《晴天》 https://music.163.com/song?id=186016 (来自@网易云音乐)", 186016},
        {L"186016", 186016},
        {L"http://music.163.com/song?id=42", 42},
        {L"https://music.163.com:443/song?userid=1&id=77", 77},
        {L"https://music.163.com/song?id=9223372036854775807", 9223372036854775807ll},
        {L"HTTPS://MUSIC.163.COM/song?id=5", 5},
    };
    size_t idx = 0;
    for (const auto& c : valid)
    {
        const Netease::ParseResult r = Netease::ParseShareText (c.text);
        TCheck (ok, L"parse-valid-" + std::to_wstring (idx++), r.ok && r.songId == c.expected);
    }
    const wchar_t* invalid[] = {
        L"https://example.com/test",
        L"not-a-link",
        L"",
        // T06: host whitelist uses dot-boundary host matching, never substring matching.
        L"https://music.163.com.evil.com/song?id=123",
        L"https://example.com/song?id=123",
        L"https://notmusic.163.com/song?id=123",
        L"https://evil.com/music.163.com/song?id=123",
        L"https://music.163.com@evil.com/song?id=123",
        L"https://music.163.com/#/playlist?id=123",
        L"https://music.163.com/playlist?id=123",
        // T06: the track id must be a whole positive decimal number within int64.
        L"https://music.163.com/song?id=12abc",
        L"https://music.163.com/song?id=-5",
        L"https://music.163.com/song?id=0",
        L"https://music.163.com/song?id=",
        L"https://music.163.com/song?id=99999999999999999999",
        L"https://music.163.com/song?id=9223372036854775808",
        L"https://music.163.com/song?uid=12",
        // T06: short-link lookalikes must never trigger a short-link network request.
        L"https://163cn.tv.evil.com/abc",
        L"https://evil.com/?u=163cn.tv/abc",
        L"https://evil.com/url.163.com/abc",
        L"example.com/163cn.tv/abc",
        L"example.com/?u=https://163cn.tv/abc",
    };
    for (const wchar_t* t : invalid)
    {
        const Netease::ParseResult r = Netease::ParseShareText (t);
        TCheck (ok, L"parse-invalid-" + std::to_wstring (idx++), ! r.ok);
    }
    Print (L"parsetest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

int CmdHttpTest ()
{
    bool ok = true;
    TestHttp::Server a;
    TestHttp::Server b;
    TCheck (ok, L"http-listen-a", a.Start ());
    TCheck (ok, L"http-listen-b", b.Start ());
    if (! ok)
        return 1;
    TCheck (ok, L"http-distinct-ports", a.Port () != b.Port () && a.Port () > 0 && b.Port () > 0);

    TestHttp::Response jump;
    jump.status = 302;
    jump.location = Text::ToUtf8 (b.BaseUrl ()) + "/landing";
    a.Route ("/start", jump);
    TestHttp::Response landing;
    landing.body = "{\"code\":200,\"unikey\":\"local-unikey\"}";
    landing.setCookies = {"NMTID=nm-first; Path=/", "MUSIC_U=local-music-u; Path=/", "__csrf=local-csrf; Path=/"};
    b.Route ("/landing", landing);

    const std::wstring headers =
        L"User-Agent: " + Http::UserAgent () + L"\r\nX-Probe: alpha\r\nAccept: */*\r\n";
    const Http::Result r = Http::Get (a.BaseUrl () + L"/start", headers, 65536, true);
    TCheck (ok, L"http-redirect-ok", r.ok && r.status == 200);
    TCheck (ok, L"http-redirect-body", r.body.find ("local-unikey") != std::string::npos);
    TCheck (ok, L"http-redirect-final-port", r.finalUrl.find (std::to_wstring (b.Port ())) != std::wstring::npos);
    TCheck (ok, L"http-setcookie-music-u", Http::SetCookieValue (r, L"MUSIC_U") == L"local-music-u");
    TCheck (ok, L"http-setcookie-csrf", Http::SetCookieValue (r, L"__csrf") == L"local-csrf");
    TCheck (ok, L"http-setcookie-first", Http::SetCookieValue (r, L"NMTID") == L"nm-first");

    const std::vector<TestHttp::Request> reqA = a.Requests ();
    const std::vector<TestHttp::Request> reqB = b.Requests ();
    TCheck (ok, L"http-a-request-count", reqA.size () == 1 && reqA[0].target == "/start");
    TCheck (ok, L"http-a-header-xprobe", ! reqA.empty () && reqA[0].Header ("x-probe") == "alpha");
    TCheck (ok, L"http-b-request-count", reqB.size () == 1 && reqB[0].target == "/landing");
    TCheck (ok, L"http-b-header-host", ! reqB.empty () &&
                                          reqB[0].Header ("host") == "127.0.0.1:" + std::to_string (b.Port ()));

    TestHttp::Response waitResp;
    waitResp.body = "{\"code\":801}";
    TestHttp::Response scanResp;
    scanResp.body = "{\"code\":802}";
    TestHttp::Response confirmResp;
    confirmResp.body = "{\"code\":803}";
    confirmResp.setCookies = {"MUSIC_U=local-music-u; Path=/"};
    b.RouteSequence ("/api/login/qrcode/client/login", {waitResp, scanResp, confirmResp});
    const Http::Result poll1 = Http::Get (b.BaseUrl () + L"/api/login/qrcode/client/login?key=t", L"", 4096, true);
    const Http::Result poll2 = Http::Get (b.BaseUrl () + L"/api/login/qrcode/client/login?key=t", L"", 4096, true);
    const Http::Result poll3 = Http::Get (b.BaseUrl () + L"/api/login/qrcode/client/login?key=t", L"", 4096, true);
    TCheck (ok, L"http-sequence",
            poll1.body.find ("801") != std::string::npos && poll2.body.find ("802") != std::string::npos &&
                poll3.body.find ("803") != std::string::npos);
    TCheck (ok, L"http-sequence-cookie", Http::SetCookieValue (poll3, L"MUSIC_U") == L"local-music-u");

    const std::string binary = std::string (1, '\0') + "\x01\xFF\x7F" + "binary-audio-payload";
    TestHttp::Response audio;
    audio.contentType = "audio/mpeg";
    audio.body = binary;
    b.Route ("/audio", audio);
    const Http::Result bin = Http::Get (b.BaseUrl () + L"/audio", L"", 65536, true);
    TCheck (ok, L"http-binary-body", bin.ok && bin.body == binary);

    Print (L"httptest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

// Saves an environment variable so CmdEnvTest restores the caller's state exactly.
struct EnvGuard
{
    const wchar_t* name;
    bool existed = false;
    std::wstring value;
    explicit EnvGuard (const wchar_t* n) : name (n)
    {
        wchar_t buf[4096] = {};
        SetLastError (ERROR_SUCCESS);
        const DWORD len = GetEnvironmentVariableW (name, buf, 4096);
        if (len > 0 && len < 4096)
        {
            existed = true;
            value.assign (buf, len);
        }
        else
        {
            existed = GetLastError () != ERROR_ENVVAR_NOT_FOUND;
        }
    }
    ~EnvGuard ()
    {
        if (existed)
            SetEnvironmentVariableW (name, value.c_str ());
        else
            SetEnvironmentVariableW (name, nullptr);
    }
};

int CmdEnvTest ()
{
    bool ok = true;
    EnvGuard dataDirGuard (L"NETMUSIC_DATA_DIR");
    EnvGuard testModeGuard (L"NETMUSIC_EDITOR_TEST");
    EnvGuard apiBaseGuard (L"NETMUSIC_API_BASE");

    wchar_t tmp[1024] = {};
    const DWORD n = GetTempPathW (1024, tmp);
    const std::wstring tempDir = std::wstring (tmp, n) + L"netmusic-nettest-data-" +
                                 std::to_wstring (GetCurrentProcessId ()) + L"-" +
                                 std::to_wstring (GetTickCount64 ());
    SetEnvironmentVariableW (L"NETMUSIC_DATA_DIR", tempDir.c_str ());
    const bool dataRedirect = Runtime::DataDir ().wstring () == tempDir;
    SetEnvironmentVariableW (L"NETMUSIC_DATA_DIR", nullptr);
    TCheck (ok, L"env-data-dir", dataRedirect && Runtime::DataDir ().wstring () != tempDir);

    SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", nullptr);
    TCheck (ok, L"env-testmode-off", ! Runtime::TestMode ());
    SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", L"1");
    TCheck (ok, L"env-testmode-on", Runtime::TestMode ());

    SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", nullptr);
    SetEnvironmentVariableW (L"NETMUSIC_API_BASE", L"http://127.0.0.1:9");
    TCheck (ok, L"env-api-base-nontest-ignored", Netease::ApiBaseUrl () == L"https://music.163.com");
    SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", L"1");
    TCheck (ok, L"env-api-base-test-loopback", Netease::ApiBaseUrl () == L"http://127.0.0.1:9");
    SetEnvironmentVariableW (L"NETMUSIC_API_BASE", L"http://[::1]:9");
    TCheck (ok, L"env-api-base-test-ipv6-loopback", Netease::ApiBaseUrl () == L"http://[::1]:9");
    SetEnvironmentVariableW (L"NETMUSIC_API_BASE", L"http://127.0.0.1@evil.example");
    TCheck (ok, L"env-api-base-test-userinfo-ignored", Netease::ApiBaseUrl () == L"https://music.163.com");
    SetEnvironmentVariableW (L"NETMUSIC_API_BASE", L"https://music.163.com.evil.example");
    TCheck (ok, L"env-api-base-test-remote-ignored", Netease::ApiBaseUrl () == L"https://music.163.com");
    SetEnvironmentVariableW (L"NETMUSIC_API_BASE", L"http://music.163.com.evil.example");
    TCheck (ok, L"env-api-base-test-fake-loopback-ignored", Netease::ApiBaseUrl () == L"https://music.163.com");
    Print (L"envtest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

int CmdRedirectTest ()
{
    bool ok = true;

    // --- T06: URL parser & redirect policy (pure) --------------------------------
    Http::UrlParts u;
    TCheck (ok, L"t06-url-parse-basic",
            Http::ParseUrl (L"https://music.163.com:8443/song?id=1#frag", u) && u.scheme == L"https" &&
                u.host == L"music.163.com" && u.port == 8443 && u.path == L"/song" && u.query == L"id=1" &&
                u.fragment == L"frag");
    TCheck (ok, L"t06-url-parse-default-port",
            Http::ParseUrl (L"http://127.0.0.1/x", u) && u.port == 80 && u.host == L"127.0.0.1");
    TCheck (ok, L"t06-url-reject-userinfo", ! Http::ParseUrl (L"https://music.163.com@evil.com/x", u));
    TCheck (ok, L"t06-url-reject-scheme", ! Http::ParseUrl (L"javascript:alert(1)", u));

    const Http::RedirectPolicy apiPolicy = Http::ApiRedirectPolicy ();
    const Http::RedirectPolicy httpsPolicy = Http::HttpsOnlyRedirectPolicy ();
    Http::RedirectCheck chk = Http::CheckRedirect (L"https://music.163.com/weapi/a", L"/weapi/b", apiPolicy);
    TCheck (ok, L"t06-redirect-same-origin",
            chk.action == Http::RedirectAction::Follow && ! chk.crossOrigin &&
                chk.target == L"https://music.163.com/weapi/b");
    chk = Http::CheckRedirect (L"https://music.163.com/weapi/a", L"http://music.163.com/weapi/b", apiPolicy);
    TCheck (ok, L"t06-redirect-https-downgrade-refused", chk.action == Http::RedirectAction::Refuse);
    chk = Http::CheckRedirect (L"https://music.163.com/weapi/a", L"http://127.0.0.1:9/x", apiPolicy);
    TCheck (ok, L"t06-redirect-https-downgrade-cross-host-refused", chk.action == Http::RedirectAction::Refuse);
    chk = Http::CheckRedirect (L"https://music.163.com/weapi/a", L"https://interface.music.163.com/weapi/a",
                               apiPolicy);
    TCheck (ok, L"t06-redirect-cross-origin-https",
            chk.action == Http::RedirectAction::Follow && chk.crossOrigin &&
                chk.target == L"https://interface.music.163.com/weapi/a");
    chk = Http::CheckRedirect (L"https://163cn.tv/abc", L"http://music.163.com/song?id=1", httpsPolicy);
    TCheck (ok, L"t06-redirect-shortlink-http-refused", chk.action == Http::RedirectAction::Refuse);
    chk = Http::CheckRedirect (L"https://163cn.tv/abc", L"https://music.163.com/song?id=1", httpsPolicy);
    TCheck (ok, L"t06-redirect-shortlink-https-follow",
            chk.action == Http::RedirectAction::Follow && chk.crossOrigin &&
                chk.target == L"https://music.163.com/song?id=1");
    chk = Http::CheckRedirect (L"https://163cn.tv/abc", L"//music.163.com/song?id=1", httpsPolicy);
    TCheck (ok, L"t06-redirect-protocol-relative",
            chk.action == Http::RedirectAction::Follow && chk.target == L"https://music.163.com/song?id=1");
    chk = Http::CheckRedirect (L"https://163cn.tv/abc", L"javascript:alert(1)", httpsPolicy);
    TCheck (ok, L"t06-redirect-bad-scheme-refused", chk.action == Http::RedirectAction::Refuse);
    chk = Http::CheckRedirect (L"https://music.163.com/a/b/start", L"../c", apiPolicy);
    TCheck (ok, L"t06-redirect-relative-dot-segments",
            chk.action == Http::RedirectAction::Follow && ! chk.crossOrigin &&
                chk.target == L"https://music.163.com/a/c");
    chk = Http::CheckRedirect (L"https://music.163.com/a?x=1#frag", L"#section", apiPolicy);
    TCheck (ok, L"t06-redirect-fragment-only",
            chk.action == Http::RedirectAction::Follow && ! chk.crossOrigin &&
                chk.target == L"https://music.163.com/a?x=1");
    chk = Http::CheckRedirect (L"https://music.163.com/a", L"/\\evil.com/x", apiPolicy);
    TCheck (ok, L"t06-redirect-backslash-location-stays-same-origin",
            chk.action == Http::RedirectAction::Follow && ! chk.crossOrigin &&
                chk.target == L"https://music.163.com/\\evil.com/x");
    chk = Http::CheckRedirect (L"http://music.163.com/a", L"https://music.163.com/a", apiPolicy);
    TCheck (ok, L"t06-redirect-scheme-change-is-cross-origin",
            chk.action == Http::RedirectAction::Follow && chk.crossOrigin);
    chk = Http::CheckRedirect (L"https://MUSIC.163.COM/a", L"/b", apiPolicy);
    TCheck (ok, L"t06-redirect-uppercase-host-same-origin",
            chk.action == Http::RedirectAction::Follow && ! chk.crossOrigin &&
                chk.target == L"https://MUSIC.163.COM/b");
    TCheck (ok, L"t06-url-reject-trailing-dot", ! Http::ParseUrl (L"https://music.163.com./song?id=1", u));
    TCheck (ok, L"t06-url-reject-bad-port",
            ! Http::ParseUrl (L"http://127.0.0.1:0/x", u) && ! Http::ParseUrl (L"http://127.0.0.1:65536/x", u));

    // T06: short-link URL normalisation and final song-URL validation (pure helpers).
    TCheck (ok, L"t06-shortlink-upgrade-http",
            Netease::ShortLinkRequestUrl (L"http://163cn.tv/abc") == L"https://163cn.tv/abc");
    TCheck (ok, L"t06-shortlink-https-subdomain",
            Netease::ShortLinkRequestUrl (L"https://sub.url.163.com/x?y=1") == L"https://sub.url.163.com/x?y=1");
    TCheck (ok, L"t06-shortlink-reject-lookalike",
            Netease::ShortLinkRequestUrl (L"http://163cn.tv.evil.com/abc").empty () &&
                Netease::ShortLinkRequestUrl (L"http://example.com/163cn.tv/abc").empty () &&
                Netease::ShortLinkRequestUrl (L"https://music.163.com/song?id=1").empty ());
    int64_t helperId = 0;
    TCheck (ok, L"t06-song-url-valid",
            Netease::ParseSongUrl (L"https://music.163.com/song?id=9", helperId) && helperId == 9);
    TCheck (ok, L"t06-song-url-reject-targets",
            ! Netease::ParseSongUrl (L"https://music.163.com/#/playlist?id=9", helperId) &&
                ! Netease::ParseSongUrl (L"https://example.com/song?id=9", helperId) &&
                ! Netease::ParseSongUrl (L"https://music.163.com/song?id=12abc", helperId) &&
                ! Netease::ParseSongUrl (L"https://music.163.com/song#/playlist?id=123", helperId));

    // --- T06: manual redirects over two loopback origins --------------------------
    TestHttp::Server a;
    TestHttp::Server b;
    TCheck (ok, L"t06-listen-a", a.Start ());
    TCheck (ok, L"t06-listen-b", b.Start ());
    if (! ok)
        return 1;

    TestHttp::Response cross;
    cross.status = 302;
    cross.location = Text::ToUtf8 (b.BaseUrl ()) + "/landing";
    a.Route ("/cross", cross);
    TestHttp::Response landing;
    landing.body = "landing-ok";
    b.Route ("/landing", landing);
    TestHttp::Response same;
    same.status = 302;
    same.location = "/same-target";
    a.Route ("/same-start", same);
    TestHttp::Response sameTarget;
    sameTarget.body = "same-ok";
    a.Route ("/same-target", sameTarget);
    TestHttp::Response loop;
    loop.status = 302;
    loop.location = "/loop";
    a.Route ("/loop", loop);

    const std::wstring probeHeaders = L"User-Agent: " + Http::UserAgent () +
                                      L"\r\nX-Probe: alpha\r\nCookie: MUSIC_U=t06-secret-cookie; "
                                      L"__csrf=t06-csrf\r\nAccept: */*\r\n";

    const Http::Result crossRes = Http::Get (a.BaseUrl () + L"/cross", probeHeaders, 65536, true);
    const std::vector<TestHttp::Request> crossReqB = b.Requests ();
    TCheck (ok, L"t06-cross-redirect-ok", crossRes.ok && crossRes.body == "landing-ok");
    TCheck (ok, L"t06-cross-redirect-final-url", crossRes.finalUrl == b.BaseUrl () + L"/landing");
    TCheck (ok, L"t06-cross-redirect-target-reached", crossReqB.size () == 1 && crossReqB[0].target == "/landing");
    TCheck (ok, L"t06-cross-redirect-cookie-stripped", ! crossReqB.empty () && crossReqB[0].Header ("cookie").empty ());
    TCheck (ok, L"t06-cross-redirect-keeps-other-headers",
            ! crossReqB.empty () && crossReqB[0].Header ("x-probe") == "alpha");

    const Http::Result sameRes = Http::Get (a.BaseUrl () + L"/same-start", probeHeaders, 65536, true);
    const std::vector<TestHttp::Request> sameReqs = a.Requests ();
    bool sameTargetHasCookie = false;
    for (const auto& rq : sameReqs)
        if (rq.target == "/same-target")
            sameTargetHasCookie = rq.Header ("cookie").find ("t06-secret-cookie") != std::string::npos;
    TCheck (ok, L"t06-same-origin-redirect-ok", sameRes.ok && sameRes.body == "same-ok");
    TCheck (ok, L"t06-same-origin-keeps-cookie", sameTargetHasCookie);

    a.ClearRequests ();
    const Http::Result loopRes = Http::GetWithPolicy (a.BaseUrl () + L"/loop", L"", 4096, Http::SafeRedirectPolicy ());
    TCheck (ok, L"t06-redirect-hop-limit",
            ! loopRes.ok && loopRes.error.find (L"重定向次数超过上限") != std::wstring::npos);
    TCheck (ok, L"t06-redirect-hop-limit-requests", a.Requests ().size () == 6);

    const Http::Result noFollow = Http::Get (a.BaseUrl () + L"/cross", L"", 4096, false);
    TCheck (ok, L"t06-redirect-no-follow-status", ! noFollow.ok && noFollow.status == 302);

    // --- T06: lookalike addresses never trigger short-link network resolution -----
    a.ClearRequests ();
    const Netease::ParseResult look1 = Netease::ParseShareText (a.BaseUrl () + L"/163cn.tv/abc");
    const Netease::ParseResult look2 = Netease::ParseShareText (a.BaseUrl () + L"/?u=163cn.tv/abc");
    const Netease::ParseResult look3 = Netease::ParseShareText (a.BaseUrl () + L"/url.163.com/abc");
    TCheck (ok, L"t06-lookalike-not-parsed", ! look1.ok && ! look2.ok && ! look3.ok);
    TCheck (ok, L"t06-lookalike-no-network", a.Requests ().empty ());

    // --- T06: API request with login cookie redirected to another origin ---------
    {
        EnvGuard testModeGuard (L"NETMUSIC_EDITOR_TEST");
        EnvGuard apiBaseGuard (L"NETMUSIC_API_BASE");
        SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", L"1");
        SetEnvironmentVariableW (L"NETMUSIC_API_BASE", a.BaseUrl ().c_str ());

        a.ClearRequests ();
        b.ClearRequests ();
        TestHttp::Response apiJump;
        apiJump.status = 302;
        apiJump.location = Text::ToUtf8 (b.BaseUrl ()) + "/weapi/v3/song/detail";
        a.Route ("/weapi/v3/song/detail", apiJump);
        TestHttp::Response apiSong;
        apiSong.body = "{\"songs\":[{\"id\":4242,\"name\":\"Redirected Song\",\"ar\":[{\"name\":\"T06 Artist\"}],"
                       "\"al\":{\"name\":\"T06 Album\",\"picUrl\":\"\"},\"dt\":123456,\"fee\":0}]}";
        b.Route ("/weapi/v3/song/detail", apiSong);

        Config cfg;
        cfg.cookie = std::wstring (L"MUSIC_U=t06-api-secret; __csrf=t06-api-csrf");
        Netease::Track track;
        std::wstring err;
        const bool fetched = Netease::FetchTrack (4242, cfg, track, err);
        const std::vector<TestHttp::Request> apiReqA = a.Requests ();
        const std::vector<TestHttp::Request> apiReqB = b.Requests ();
        TCheck (ok, L"t06-api-redirect-fetch-ok", fetched && track.title == L"Redirected Song" && track.id == 4242);
        TCheck (ok, L"t06-api-origin-request-had-cookie",
                ! apiReqA.empty () && apiReqA[0].target == "/weapi/v3/song/detail" &&
                    apiReqA[0].Header ("cookie").find ("t06-api-secret") != std::string::npos);
        TCheck (ok, L"t06-api-redirect-target-reached", apiReqB.size () == 1);
        TCheck (ok, L"t06-api-redirect-no-music-u", ! apiReqB.empty () && apiReqB[0].Header ("cookie").empty ());
        TCheck (ok, L"t06-api-redirect-post-becomes-get",
                ! apiReqB.empty () && apiReqB[0].method == "GET" && apiReqB[0].body.empty ());
    }

    // --- T06: A -> B -> A must not restore the stripped Cookie --------------------
    TestHttp::Response back1;
    back1.status = 302;
    back1.location = Text::ToUtf8 (b.BaseUrl ()) + "/back2";
    a.Route ("/back1", back1);
    TestHttp::Response back2;
    back2.status = 302;
    back2.location = Text::ToUtf8 (a.BaseUrl ()) + "/back3";
    b.Route ("/back2", back2);
    TestHttp::Response back3;
    back3.body = "back-ok";
    a.Route ("/back3", back3);
    a.ClearRequests ();
    b.ClearRequests ();
    const Http::Result backRes = Http::Get (a.BaseUrl () + L"/back1", probeHeaders, 4096, true);
    bool back3HasCookie = false;
    for (const auto& rq : a.Requests ())
        if (rq.target == "/back3")
            back3HasCookie = ! rq.Header ("cookie").empty ();
    TCheck (ok, L"t06-redirect-back-to-origin-ok", backRes.ok && backRes.body == "back-ok");
    TCheck (ok, L"t06-redirect-back-to-origin-no-cookie", ! back3HasCookie);

    // --- T06: 307 keeps the POST method and body, still strips Cookie cross-origin -
    TestHttp::Response keepMethod;
    keepMethod.status = 307;
    keepMethod.location = Text::ToUtf8 (b.BaseUrl ()) + "/echo307";
    a.Route ("/post307", keepMethod);
    TestHttp::Response echo;
    echo.body = "echo-ok";
    b.Route ("/echo307", echo);
    b.ClearRequests ();
    const Http::Result post307 =
        Http::PostForm (a.BaseUrl () + L"/post307",
                        L"Content-Type: application/x-www-form-urlencoded\r\nCookie: sid=t06-post-cookie\r\n",
                        "payload=keep-me", 4096);
    const std::vector<TestHttp::Request> echoReqs = b.Requests ();
    bool echoHasCookie = false;
    for (const auto& rq : echoReqs)
        if (rq.target == "/echo307")
            echoHasCookie = ! rq.Header ("cookie").empty ();
    TCheck (ok, L"t06-307-post-redirect-ok", post307.ok && post307.body == "echo-ok");
    TCheck (ok, L"t06-307-keeps-method-and-body",
            echoReqs.size () == 1 && echoReqs[0].method == "POST" && echoReqs[0].body == "payload=keep-me");
    TCheck (ok, L"t06-307-strips-cookie", ! echoHasCookie);

    // --- T06: https-only policy refuses an http URL before any request is sent ----
    a.ClearRequests ();
    const Http::Result httpsOnly =
        Http::GetWithPolicy (a.BaseUrl () + L"/cross", L"", 4096, Http::HttpsOnlyRedirectPolicy ());
    TCheck (ok, L"t06-https-only-policy-refuses-http-url",
            ! httpsOnly.ok && httpsOnly.error.find (L"必须使用 HTTPS") != std::wstring::npos &&
                a.Requests ().empty ());

    // --- T06: API GET with a session cookie redirected cross-origin ---------------
    a.ClearRequests ();
    b.ClearRequests ();
    TestHttp::Response apiGetJump;
    apiGetJump.status = 302;
    apiGetJump.location = Text::ToUtf8 (b.BaseUrl ()) + "/api/song/detail/";
    a.Route ("/api/song/detail/", apiGetJump);
    TestHttp::Response apiGetOk;
    apiGetOk.body = "{\"songs\":[]}";
    b.Route ("/api/song/detail/", apiGetOk);
    const Http::Result apiGet = Http::GetWithPolicy (a.BaseUrl () + L"/api/song/detail/?id=1", probeHeaders, 4096,
                                                     Http::ApiRedirectPolicy ());
    const std::vector<TestHttp::Request> apiGetB = b.Requests ();
    TCheck (ok, L"t06-api-get-redirect-ok", apiGet.ok && apiGetB.size () == 1);
    TCheck (ok, L"t06-api-get-redirect-no-cookie", ! apiGetB.empty () && apiGetB[0].Header ("cookie").empty ());

    Print (L"redirecttest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

int CmdFetchTest ()
{
    bool ok = true;

    // --- T07: quality labels/tags (pure) ------------------------------------------------
    TCheck (ok, L"t07-label-128k", Fetch::QualityLabel (L"mp3", 128000) == L"128k MP3");
    TCheck (ok, L"t07-label-320k", Fetch::QualityLabel (L"mp3", 320000) == L"320k MP3");
    TCheck (ok, L"t07-label-320k-threshold", Fetch::QualityLabel (L"mp3", 300000) == L"320k MP3");
    TCheck (ok, L"t07-label-192k", Fetch::QualityLabel (L"mp3", 192000) == L"192k MP3");
    TCheck (ok, L"t07-label-unknown-br", Fetch::QualityLabel (L"mp3", 0) == L"MP3");
    TCheck (ok, L"t07-label-flac", Fetch::QualityLabel (L"flac", 999000) == L"无损 FLAC");
    TCheck (ok, L"t07-tag-128k", Fetch::QualityTag (L"mp3", 128000) == L"128k");
    TCheck (ok, L"t07-tag-320k", Fetch::QualityTag (L"mp3", 320000) == L"320k");
    TCheck (ok, L"t07-tag-lossless", Fetch::QualityTag (L"flac", 999000) == L"lossless");
    TCheck (ok, L"t07-tag-192k", Fetch::QualityTag (L"mp3", 192000) == L"192k");

    EnvGuard testModeGuard (L"NETMUSIC_EDITOR_TEST");
    EnvGuard apiBaseGuard (L"NETMUSIC_API_BASE");
    EnvGuard dataDirGuard (L"NETMUSIC_DATA_DIR");
    wchar_t tmp[1024] = {};
    const DWORD n = GetTempPathW (1024, tmp);
    const std::wstring tempDir = std::wstring (tmp, n) + L"netmusic-t07-data-" +
                                 std::to_wstring (GetCurrentProcessId ()) + L"-" +
                                 std::to_wstring (GetTickCount64 ());
    SetEnvironmentVariableW (L"NETMUSIC_DATA_DIR", tempDir.c_str ());
    SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", L"1");

    TestHttp::Server api;
    TCheck (ok, L"t07-listen", api.Start ());
    if (! ok)
        return 1;
    SetEnvironmentVariableW (L"NETMUSIC_API_BASE", api.BaseUrl ().c_str ());

    const std::string body128 (4096, 'a');
    const std::string body320 (8192, 'b');
    const std::string bodyFlac (6144, 'c');
    const std::string bodyTrial (512, 't');
    const std::string md5_128 = Http::Md5Bytes (body128.data (), body128.size ());
    const std::string md5_320 = Http::Md5Bytes (body320.data (), body320.size ());
    const std::string md5_flac = Http::Md5Bytes (bodyFlac.data (), bodyFlac.size ());
    const std::string md5_trial = Http::Md5Bytes (bodyTrial.data (), bodyTrial.size ());

    auto jsonResp = [] (const std::string& body) {
        TestHttp::Response resp;
        resp.body = body;
        return resp;
    };
    auto audioResp = [&] (const std::string& body) {
        TestHttp::Response resp;
        resp.contentType = "audio/mpeg";
        resp.body = body;
        return resp;
    };
    const std::string baseUrlUtf8 = Text::ToUtf8 (api.BaseUrl ());
    auto urlBody = [&] (int64_t id, const std::string& path, int br, const std::string& type, size_t size,
                        const std::string& md5, const std::string& extra = std::string ()) {
        return "{\"code\":200,\"data\":[{\"id\":" + std::to_string (id) + ",\"url\":\"" + baseUrlUtf8 + path +
               "\",\"br\":" + std::to_string (br) + ",\"type\":\"" + type + "\",\"size\":" +
               std::to_string (size) + ",\"md5\":\"" + md5 + "\",\"code\":200" + extra + "}]}";
    };
    const std::string detailBody =
        "{\"songs\":[{\"id\":7001,\"name\":\"T07 Song\",\"ar\":[{\"name\":\"T07 Artist\"}],"
        "\"al\":{\"name\":\"T07 Album\",\"picUrl\":\"\"},\"dt\":180000,\"fee\":0}],\"code\":200}";
    const std::string riskBody = "{\"code\":-462,\"message\":\"风控测试拦截\"}";

    // Responses in the exact order Fetch::Run consumes them (weapi player/url is tried first).
    std::vector<TestHttp::Response> urlSeq;
    urlSeq.push_back (jsonResp (urlBody (7001, "/t07/audio128.mp3", 128000, "mp3", body128.size (), md5_128)));
    urlSeq.push_back (jsonResp (urlBody (7001, "/t07/audio320.mp3", 320000, "mp3", body320.size (), md5_320)));
    urlSeq.push_back (jsonResp (urlBody (7001, "/t07/audio320.mp3", 320000, "mp3", body320.size (), md5_320)));
    urlSeq.push_back (jsonResp (urlBody (7001, "/t07/audio128.mp3", 128000, "mp3", body128.size (), md5_128)));
    urlSeq.push_back (jsonResp (urlBody (7001, "/t07/audio320.mp3", 320000, "mp3", body320.size (), md5_320)));
    urlSeq.push_back (jsonResp (urlBody (7001, "/t07/audio320.mp3", 320000, "mp3", body320.size (), std::string (32, '0'))));
    urlSeq.push_back (jsonResp (urlBody (7001, "/t07/trial.mp3", 320000, "mp3", bodyTrial.size (), md5_trial,
                                         ",\"freeTrialInfo\":{\"start\":0,\"end\":30}")));
    urlSeq.push_back (jsonResp (riskBody));
    urlSeq.push_back (jsonResp (urlBody (7002, "/t07/audio.flac", 999000, "flac", bodyFlac.size (), md5_flac)));
    urlSeq.push_back (jsonResp (urlBody (7003, "/t07/audio320.mp3", 320000, "mp3", body320.size (), md5_320)));
    urlSeq.push_back (jsonResp (urlBody (7004, "/t07/audio320.mp3", 320000, "mp3", body320.size () + 7, md5_320)));
    urlSeq.push_back (jsonResp (urlBody (7001, "/t07/audio128.mp3", 128000, "mp3", body128.size (), md5_128)));
    // 13-14: the remaining 128k hits/re-downloads; 15: root-level code 0; 16: HTTP 403 with a JSON
    // business body; 17: item-level error code with a server message.
    const std::string codeZeroBody =
        "{\"code\":0,\"message\":\"零码测试\",\"data\":[{\"id\":7001,\"url\":\"" + baseUrlUtf8 +
        "/t07/audio320.mp3\",\"br\":320000,\"type\":\"mp3\",\"size\":" + std::to_string (body320.size ()) +
        ",\"md5\":\"" + md5_320 + "\",\"code\":200}]}";
    const std::string itemErrorBody =
        "{\"code\":200,\"data\":[{\"id\":7001,\"url\":\"\",\"br\":0,\"type\":\"\",\"size\":0,"
        "\"md5\":\"\",\"code\":404,\"message\":\"版权方限制\"}]}";
    urlSeq.push_back (jsonResp (urlBody (7001, "/t07/audio128.mp3", 128000, "mp3", body128.size (), md5_128)));
    urlSeq.push_back (jsonResp (urlBody (7001, "/t07/audio128.mp3", 128000, "mp3", body128.size (), md5_128)));
    urlSeq.push_back (jsonResp (codeZeroBody));
    {
        TestHttp::Response forbidden = jsonResp (riskBody);
        forbidden.status = 403;
        urlSeq.push_back (forbidden);
    }
    urlSeq.push_back (jsonResp (itemErrorBody));
    api.RouteSequence ("/weapi/song/enhance/player/url", urlSeq);
    api.RouteSequence ("/api/song/enhance/player/url",
                       {jsonResp (riskBody), jsonResp (codeZeroBody), jsonResp (riskBody)});
    api.RouteSequence ("/weapi/v3/song/detail", {jsonResp (detailBody)});
    api.RouteSequence ("/api/song/detail", {jsonResp (detailBody)});
    api.RouteSequence ("/t07/audio128.mp3", {audioResp (body128)});
    api.RouteSequence ("/t07/audio320.mp3", {audioResp (body320)});
    api.RouteSequence ("/t07/audio.flac", {audioResp (bodyFlac)});
    api.RouteSequence ("/t07/trial.mp3", {audioResp (bodyTrial)});

    auto requestCount = [] (TestHttp::Server& s, const std::string& prefix) {
        size_t count = 0;
        for (const auto& req : s.Requests ())
            if (req.target.compare (0, prefix.size (), prefix) == 0)
                ++count;
        return count;
    };
    auto diskSize = [] (const std::wstring& path) -> uint64_t {
        std::error_code ec;
        return std::filesystem::is_regular_file (path, ec) ? std::filesystem::file_size (path, ec) : 0;
    };
    auto readText = [] (const std::wstring& path) -> std::string {
        std::ifstream in (path, std::ios::binary);
        std::ostringstream ss;
        if (in)
            ss << in.rdbuf ();
        return ss.str ();
    };
    auto countFiles = [] (const std::filesystem::path& dir) {
        int files = 0;
        std::error_code ec;
        for (std::filesystem::directory_iterator it (dir, ec), end; ! ec && it != end; it.increment (ec))
            if (it->is_regular_file (ec))
                ++files;
        return files;
    };

    Config cfg;
    cfg.cookie = L"MUSIC_U=t07-test-cookie; __csrf=t07-csrf";
    auto run = [&] (int64_t id, const std::wstring& quality) {
        cfg.quality = quality;
        return Fetch::Run (L"https://music.163.com/song?id=" + std::to_wstring (id), cfg, {});
    };
    const std::filesystem::path cacheDir = Runtime::CacheDir ();
    std::wstring path128;
    std::wstring path320;

    // 1) 128k request -> 128k file, never labelled 320k.
    {
        const Fetch::Result r = run (7001, L"standard");
        path128 = r.filePath;
        TCheck (ok, L"t07-128-downloaded", r.ok && ! r.cached);
        TCheck (ok, L"t07-128-note", r.qualityNote.find (L"128k") != std::wstring::npos &&
                                         r.qualityNote.find (L"320k") == std::wstring::npos &&
                                         r.message.find (L"320k") == std::wstring::npos);
        TCheck (ok, L"t07-128-path-tag", r.filePath.find (L"[128k].mp3") != std::wstring::npos);
        TCheck (ok, L"t07-128-size-md5", r.fileSize == body128.size () && diskSize (r.filePath) == body128.size () &&
                                             Http::Md5File (r.filePath) == Text::ToWide (md5_128));
        const std::string meta = readText (r.filePath + L".meta.txt");
        TCheck (ok, L"t07-128-meta",
                meta.find ("version=1") != std::string::npos && meta.find ("ext=mp3") != std::string::npos &&
                    meta.find ("quality=128k") != std::string::npos && meta.find ("br=128000") != std::string::npos &&
                    meta.find ("size=" + std::to_string (body128.size ())) != std::string::npos &&
                    meta.find ("md5=" + md5_128) != std::string::npos);
        TCheck (ok, L"t07-128-audio-requests", requestCount (api, "/t07/audio128.mp3") == 1);
    }

    // 2) Switching to 320k downloads the 320k file; the 128k file stays intact.
    {
        const Fetch::Result r = run (7001, L"exhigh");
        path320 = r.filePath;
        TCheck (ok, L"t07-320-downloaded", r.ok && ! r.cached);
        TCheck (ok, L"t07-320-note", r.qualityNote.find (L"320k") != std::wstring::npos &&
                                         r.qualityNote.find (L"128k") == std::wstring::npos);
        TCheck (ok, L"t07-320-path-tag", r.filePath.find (L"[320k].mp3") != std::wstring::npos &&
                                             r.filePath != path128);
        TCheck (ok, L"t07-320-size-md5", r.fileSize == body320.size () && diskSize (r.filePath) == body320.size () &&
                                             Http::Md5File (r.filePath) == Text::ToWide (md5_320));
        TCheck (ok, L"t07-320-audio-requests",
                requestCount (api, "/t07/audio320.mp3") == 1 && requestCount (api, "/t07/audio128.mp3") == 1);
        TCheck (ok, L"t07-128-file-intact", diskSize (path128) == body128.size () &&
                                                Http::Md5File (path128) == Text::ToWide (md5_128));
    }

    // 3) Repeated 320k request is a cache hit without a download.
    {
        const Fetch::Result r = run (7001, L"exhigh");
        TCheck (ok, L"t07-320-hit", r.ok && r.cached && r.filePath == path320);
        TCheck (ok, L"t07-320-hit-note", r.qualityNote.find (L"320k") != std::wstring::npos &&
                                             r.message.find (L"已命中缓存") != std::wstring::npos);
        TCheck (ok, L"t07-320-hit-no-download", requestCount (api, "/t07/audio320.mp3") == 1);
    }

    // 4) Switching back to 128k hits the 128k file (no cross-tier mix-up).
    {
        const Fetch::Result r = run (7001, L"standard");
        TCheck (ok, L"t07-128-hit", r.ok && r.cached && r.filePath == path128);
        TCheck (ok, L"t07-128-hit-note", r.qualityNote.find (L"128k") != std::wstring::npos &&
                                             r.qualityNote.find (L"320k") == std::wstring::npos);
        TCheck (ok, L"t07-128-hit-no-download", requestCount (api, "/t07/audio128.mp3") == 1);
    }

    // 5) A truncated cache file is never reported as a hit: it is re-downloaded and restored.
    {
        {
            std::ofstream out (path320, std::ios::binary | std::ios::trunc);
            out.write (body320.data (), static_cast<std::streamsize> (body320.size () / 2));
        }
        const Fetch::Result r = run (7001, L"exhigh");
        TCheck (ok, L"t07-truncated-redownload", r.ok && ! r.cached);
        TCheck (ok, L"t07-truncated-restored",
                diskSize (path320) == body320.size () && Http::Md5File (path320) == Text::ToWide (md5_320));
        TCheck (ok, L"t07-truncated-audio-requests", requestCount (api, "/t07/audio320.mp3") == 2);
    }

    // 6) Wrong server MD5 fails the download, leaves no ".part" and keeps the old cache intact.
    {
        const Fetch::Result r = run (7001, L"exhigh");
        TCheck (ok, L"t07-md5-fail", ! r.ok && r.errorKind == L"download");
        TCheck (ok, L"t07-md5-category", r.errorCategory == L"md5" && r.errorDetail.find (L"md5=") != std::wstring::npos);
        TCheck (ok, L"t07-md5-message", r.message.find (L"MD5") != std::wstring::npos);
        TCheck (ok, L"t07-md5-no-part", ! std::filesystem::exists (std::filesystem::path (path320 + L".part")));
        TCheck (ok, L"t07-md5-keeps-old-cache",
                diskSize (path320) == body320.size () && Http::Md5File (path320) == Text::ToWide (md5_320));
        TCheck (ok, L"t07-md5-detail-no-cookie", r.errorDetail.find (L"t07-test-cookie") == std::wstring::npos);
    }

    // 7) Non-empty freeTrialInfo: VIP/preview failure, no download and no cache file.
    {
        const int filesBefore = countFiles (cacheDir / L"7001");
        const Fetch::Result r = run (7001, L"exhigh");
        TCheck (ok, L"t07-trial-fail", ! r.ok && r.errorKind == L"vip");
        TCheck (ok, L"t07-trial-category", r.errorCategory == L"vip-trial" && r.errorDetail == L"freeTrial");
        TCheck (ok, L"t07-trial-message",
                r.message.find (L"试听") != std::wstring::npos && r.message.find (L"黑胶 VIP") != std::wstring::npos);
        TCheck (ok, L"t07-trial-no-download", requestCount (api, "/t07/trial.mp3") == 0);
        TCheck (ok, L"t07-trial-no-cache-file", countFiles (cacheDir / L"7001") == filesBefore);
        TCheck (ok, L"t07-trial-detail-no-cookie", r.errorDetail.find (L"t07-test-cookie") == std::wstring::npos);
    }

    // 8) Root-level business code -462 is surfaced as a readable Chinese reason.
    {
        const size_t legacyBefore = requestCount (api, "/api/song/enhance/player/url");
        const Fetch::Result r = run (7001, L"exhigh");
        TCheck (ok, L"t07-462-fail", ! r.ok && r.errorKind == L"api");
        TCheck (ok, L"t07-462-category", r.errorCategory == L"api-code" && r.errorDetail == L"code=-462");
        TCheck (ok, L"t07-462-message",
                r.message.find (L"风控") != std::wstring::npos && r.message.find (L"风控测试拦截") != std::wstring::npos);
        TCheck (ok, L"t07-462-legacy-tried", requestCount (api, "/api/song/enhance/player/url") == legacyBefore + 1);
        TCheck (ok, L"t07-462-detail-no-cookie", r.errorDetail.find (L"t07-test-cookie") == std::wstring::npos);
    }

    // 9) Legacy untagged FLAC with matching server size/MD5 is adopted once (renamed + metadata).
    {
        std::error_code ec;
        const std::filesystem::path legacy = cacheDir / L"7002" / L"T07 Artist - T07 Song.flac";
        std::filesystem::create_directories (legacy.parent_path (), ec);
        {
            std::ofstream out (legacy, std::ios::binary | std::ios::trunc);
            out.write (bodyFlac.data (), static_cast<std::streamsize> (bodyFlac.size ()));
        }
        const Fetch::Result r = run (7002, L"lossless");
        TCheck (ok, L"t07-legacy-flac-claimed", r.ok && r.cached);
        TCheck (ok, L"t07-legacy-flac-path", r.filePath.find (L"[lossless].flac") != std::wstring::npos);
        TCheck (ok, L"t07-legacy-flac-renamed",
                ! std::filesystem::exists (legacy) && diskSize (r.filePath) == bodyFlac.size () &&
                    Http::Md5File (r.filePath) == Text::ToWide (md5_flac) &&
                    std::filesystem::exists (r.filePath + L".meta.txt"));
        TCheck (ok, L"t07-legacy-flac-no-download", requestCount (api, "/t07/audio.flac") == 0);
        TCheck (ok, L"t07-legacy-flac-note",
                r.qualityNote.find (L"无损 FLAC") != std::wstring::npos && ! r.downgraded);
    }

    // 10) Legacy untagged MP3 is never adopted (128k must not pass as 320k); it stays on disk.
    {
        std::error_code ec;
        const std::filesystem::path legacy = cacheDir / L"7003" / L"T07 Artist - T07 Song.mp3";
        std::filesystem::create_directories (legacy.parent_path (), ec);
        {
            std::ofstream out (legacy, std::ios::binary | std::ios::trunc);
            out.write (body128.data (), static_cast<std::streamsize> (body128.size ()));
        }
        const Fetch::Result r = run (7003, L"exhigh");
        TCheck (ok, L"t07-legacy-mp3-downloaded", r.ok && ! r.cached);
        TCheck (ok, L"t07-legacy-mp3-path", r.filePath.find (L"[320k].mp3") != std::wstring::npos);
        TCheck (ok, L"t07-legacy-mp3-content",
                diskSize (r.filePath) == body320.size () && Http::Md5File (r.filePath) == Text::ToWide (md5_320));
        TCheck (ok, L"t07-legacy-mp3-untouched",
                diskSize (legacy) == body128.size () && Http::Md5File (legacy) == Text::ToWide (md5_128));
    }

    // 11) Server-declared size mismatch fails the download and leaves neither audio nor ".part".
    {
        const Fetch::Result r = run (7004, L"exhigh");
        TCheck (ok, L"t07-size-fail", ! r.ok && r.errorKind == L"download");
        TCheck (ok, L"t07-size-category", r.errorCategory == L"size" && r.errorDetail.find (L"size=") != std::wstring::npos);
        TCheck (ok, L"t07-size-message", r.message.find (L"大小不符") != std::wstring::npos);
        TCheck (ok, L"t07-size-no-cache-file", countFiles (cacheDir / L"7004") == 0);
    }

    // 12) Missing or size-mismatched metadata forces a re-download instead of a false hit.
    {
        std::error_code ec;
        const std::wstring meta128 = path128 + L".meta.txt";
        std::filesystem::remove (meta128, ec);
        const Fetch::Result r = run (7001, L"standard");
        TCheck (ok, L"t07-meta-missing-redownload", r.ok && ! r.cached && r.filePath == path128);
        TCheck (ok, L"t07-meta-missing-requests", requestCount (api, "/t07/audio128.mp3") == 2);
        TCheck (ok, L"t07-meta-missing-rewritten", std::filesystem::exists (meta128));
        {
            std::ofstream out (meta128, std::ios::binary | std::ios::trunc);
            out << "version=1\next=mp3\nquality=128k\nbr=128000\nsize=1\nmd5=" << md5_128 << "\n";
        }
        const Fetch::Result r2 = run (7001, L"standard");
        TCheck (ok, L"t07-meta-size-mismatch-redownload", r2.ok && ! r2.cached && r2.filePath == path128);
        TCheck (ok, L"t07-meta-size-mismatch-requests", requestCount (api, "/t07/audio128.mp3") == 3);
        TCheck (ok, L"t07-meta-size-mismatch-rewritten",
                readText (meta128).find ("size=" + std::to_string (body128.size ())) != std::string::npos);
    }

    // 13) Lossless request downgraded to MP3 keeps the downgrade note and reuses the 128k tier.
    {
        const Fetch::Result r = run (7001, L"lossless");
        TCheck (ok, L"t07-downgrade-ok", r.ok && r.downgraded && r.cached && r.filePath == path128);
        TCheck (ok, L"t07-downgrade-note",
                r.qualityNote.find (L"已获取 128k MP3") != std::wstring::npos &&
                    r.qualityNote.find (L"服务端未下发无损") != std::wstring::npos &&
                    r.qualityNote.find (L"320k") == std::wstring::npos);
    }

    // 15) Root-level code 0 is not a success code: it is surfaced as a business rejection.
    {
        const Fetch::Result r = run (7001, L"exhigh");
        TCheck (ok, L"t07-root-zero-fail", ! r.ok && r.errorKind == L"api");
        TCheck (ok, L"t07-root-zero-category", r.errorCategory == L"api-code" && r.errorDetail == L"code=0");
        TCheck (ok, L"t07-root-zero-message",
                r.message.find (L"code 0") != std::wstring::npos && r.message.find (L"零码测试") != std::wstring::npos);
    }

    // 16) A non-200 HTTP response that still carries a JSON business code is honored.
    {
        const Fetch::Result r = run (7001, L"exhigh");
        TCheck (ok, L"t07-http403-business-fail", ! r.ok && r.errorKind == L"api");
        TCheck (ok, L"t07-http403-business-category",
                r.errorCategory == L"api-code" && r.errorDetail == L"code=-462");
        TCheck (ok, L"t07-http403-business-message",
                r.message.find (L"风控") != std::wstring::npos && r.message.find (L"风控测试拦截") != std::wstring::npos);
    }

    // 17) Item-level error codes keep the server message.
    {
        const Fetch::Result r = run (7001, L"exhigh");
        TCheck (ok, L"t07-item-error-fail", ! r.ok && r.errorKind == L"api");
        TCheck (ok, L"t07-item-error-category", r.errorCategory == L"api-code" && r.errorDetail == L"code=404");
        TCheck (ok, L"t07-item-error-message",
                r.message.find (L"code 404") != std::wstring::npos &&
                    r.message.find (L"版权方限制") != std::wstring::npos);
    }

    api.Stop ();
    std::error_code rmEc;
    std::filesystem::remove_all (tempDir, rmEc);
    Print (L"fetchtest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

int CmdCancelTest ()
{
    bool ok = true;
    TestHttp::Server server;
    TCheck (ok, L"cancel-listen", server.Start ());
    if (! ok)
        return 1;
    TestHttp::Response hang;
    hang.hang = true;
    server.Route ("/hang", hang);
    TestHttp::Response fast;
    fast.body = "{\"ok\":true}";
    fast.delayMs = 5;
    server.Route ("/fast", fast);
    TestHttp::Response audio;
    audio.contentType = "audio/mpeg";
    audio.body = std::string (64, 'B');
    server.Route ("/audio", audio);

    // 1) A pre-cancelled token fails fast without touching the network.
    {
        Http::CancelToken pre;
        pre.Cancel ();
        const Http::Result r = Http::Get (server.BaseUrl () + L"/hang", L"", 4096, true, &pre);
        TCheck (ok, L"cancel-pre-get", r.cancelled && ! r.ok && r.error == L"已取消");
        TCheck (ok, L"cancel-pre-no-request", server.Requests ().empty ());
    }

    auto waitRequests = [&server] (size_t before) {
        const ULONGLONG start = GetTickCount64 ();
        while (server.Requests ().size () <= before && GetTickCount64 () - start < 4000)
            Sleep (10);
        return server.Requests ().size () > before;
    };

    // 2) Cancel aborts a blocked GET / PostForm (10 s receive timeout) / Download promptly.
    {
        const size_t before = server.Requests ().size ();
        Http::CancelToken token;
        bool cancelled = false;
        bool resultOk = true;
        std::wstring err;
        std::thread worker ([&] () {
            const Http::Result r = Http::Get (server.BaseUrl () + L"/hang", L"", 4096, true, &token);
            cancelled = r.cancelled;
            resultOk = r.ok;
            err = r.error;
        });
        const bool reached = waitRequests (before);
        const ULONGLONG t0 = GetTickCount64 ();
        token.Cancel ();
        worker.join ();
        const ULONGLONG ms = GetTickCount64 () - t0;
        TCheck (ok, L"cancel-get-reached", reached);
        TCheck (ok, L"cancel-get-cancelled", cancelled && ! resultOk && err == L"已取消");
        TCheck (ok, L"cancel-get-latency", ms < 2000);
    }
    {
        const size_t before = server.Requests ().size ();
        Http::CancelToken token;
        bool cancelled = false;
        bool resultOk = true;
        std::thread worker ([&] () {
            const Http::Result r =
                Http::PostForm (server.BaseUrl () + L"/hang", L"", "type=1", 4096, &token, 10000);
            cancelled = r.cancelled;
            resultOk = r.ok;
        });
        const bool reached = waitRequests (before);
        const ULONGLONG t0 = GetTickCount64 ();
        token.Cancel ();
        worker.join ();
        const ULONGLONG ms = GetTickCount64 () - t0;
        TCheck (ok, L"cancel-post-reached", reached);
        TCheck (ok, L"cancel-post-cancelled", cancelled && ! resultOk);
        TCheck (ok, L"cancel-post-latency", ms < 2000);
    }
    {
        wchar_t tmp[1024] = {};
        const DWORD n = GetTempPathW (1024, tmp);
        const std::wstring dest = std::wstring (tmp, n) + L"netmusic-cancel-" +
                                  std::to_wstring (GetCurrentProcessId ()) + L".mp3";
        DeleteFileW (dest.c_str ());
        const size_t before = server.Requests ().size ();
        Http::CancelToken token;
        bool cancelled = false;
        bool resultOk = true;
        std::thread worker ([&] () {
            const Http::DownloadResult r = Http::Download (server.BaseUrl () + L"/hang", L"", dest, L"", {}, &token);
            cancelled = r.cancelled;
            resultOk = r.ok;
        });
        const bool reached = waitRequests (before);
        const ULONGLONG t0 = GetTickCount64 ();
        token.Cancel ();
        worker.join ();
        const ULONGLONG ms = GetTickCount64 () - t0;
        TCheck (ok, L"cancel-download-reached", reached);
        TCheck (ok, L"cancel-download-cancelled", cancelled && ! resultOk);
        TCheck (ok, L"cancel-download-latency", ms < 2000);
        TCheck (ok, L"cancel-download-no-part", GetFileAttributesW ((dest + L".part").c_str ()) ==
                                                    INVALID_FILE_ATTRIBUTES);
    }

    // 3) WaitCancelled wakes promptly when Cancel() runs on another thread.
    {
        Http::CancelToken token;
        std::thread canceller ([&token] () {
            Sleep (60);
            token.Cancel ();
        });
        const ULONGLONG t0 = GetTickCount64 ();
        const bool woken = token.WaitCancelled (5000);
        const ULONGLONG ms = GetTickCount64 () - t0;
        canceller.join ();
        TCheck (ok, L"cancel-wait-wakes", woken && ms < 1000);
    }

    // 4) Race: Cancel() concurrent with request completion must never double-close a handle.
    bool raceOk = true;
    for (int i = 0; i < 16; ++i)
    {
        Http::CancelToken token;
        bool resultOk = false;
        bool cancelled = false;
        std::thread worker ([&] () {
            const Http::Result r = Http::Get (server.BaseUrl () + L"/fast", L"", 4096, true, &token);
            resultOk = r.ok;
            cancelled = r.cancelled;
        });
        if (i % 4 == 1)
            Sleep (1);
        else if (i % 4 == 2)
            Sleep (4);
        else if (i % 4 == 3)
            Sleep (9);
        token.Cancel ();
        worker.join ();
        if (! resultOk && ! cancelled)
            raceOk = false;
    }
    TCheck (ok, L"cancel-race-completion", raceOk);

    // 5) Stress: repeated hung requests cancelled at varying points stay bounded and crash-free.
    bool stressOk = true;
    for (int i = 0; i < 20; ++i)
    {
        const size_t before = server.Requests ().size ();
        Http::CancelToken token;
        bool cancelled = false;
        bool resultOk = false;
        std::thread worker ([&] () {
            const Http::Result r = Http::Get (server.BaseUrl () + L"/hang", L"", 4096, true, &token);
            cancelled = r.cancelled;
            resultOk = r.ok;
        });
        const ULONGLONG waitStart = GetTickCount64 ();
        while (server.Requests ().size () <= before && GetTickCount64 () - waitStart < 4000)
            Sleep (2);
        if (i % 3 == 1)
            Sleep (3);
        else if (i % 3 == 2)
            Sleep (12);
        const ULONGLONG t0 = GetTickCount64 ();
        token.Cancel ();
        worker.join ();
        if (! cancelled || resultOk || GetTickCount64 () - t0 >= 2000)
            stressOk = false;
    }
    TCheck (ok, L"cancel-stress-loop", stressOk);

    server.Stop ();
    Print (L"canceltest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

std::string CfgTestRead (const Path& p)
{
    std::ifstream in (p, std::ios::binary);
    std::ostringstream ss;
    if (in)
        ss << in.rdbuf ();
    return ss.str ();
}

void CfgTestWrite (const Path& p, const std::string& data)
{
    std::error_code ec;
    if (p.has_parent_path ())
        std::filesystem::create_directories (p.parent_path (), ec);
    std::ofstream out (p, std::ios::binary | std::ios::trunc);
    out.write (data.data (), static_cast<std::streamsize> (data.size ()));
}

// T04: multi-instance field-level merge, concurrent writer stress, corrupt-file protection and
// cache clear results. Runs inside an isolated NETMUSIC_DATA_DIR temp directory.
int CmdConfigTest ()
{
    bool ok = true;
    EnvGuard dataDirGuard (L"NETMUSIC_DATA_DIR");
    wchar_t tmp[1024] = {};
    const DWORD n = GetTempPathW (1024, tmp);
    const Path dir = Path (std::wstring (tmp, n)) /
                     (L"netmusic-cfgtest-" + std::to_wstring (GetCurrentProcessId ()) + L"-" +
                      std::to_wstring (GetTickCount64 ()));
    std::error_code ec;
    std::filesystem::create_directories (dir, ec);
    SetEnvironmentVariableW (L"NETMUSIC_DATA_DIR", dir.wstring ().c_str ());
    const Path cfgPath = dir / L"config.json";

    // 1) Field-level merge: A loads an empty cookie, B saves a new cookie, A then saves zoom only.
    {
        const Config a = Config::Load ();
        Config b;
        b.cookie = L"MUSIC_U=cfgtest-b; __csrf=csrf-b";
        std::wstring err;
        TCheck (ok, L"cfg-merge-b-cookie-save", b.SaveFields (kCfgCookie, &err));
        Config a2 = a;
        a2.zoom = 110;
        Config merged;
        TCheck (ok, L"cfg-merge-a-zoom-save", a2.SaveFields (kCfgZoom, &err, &merged));
        const Config disk = Config::Load ();
        TCheck (ok, L"cfg-merge-keeps-b-cookie", disk.cookie == b.cookie);
        TCheck (ok, L"cfg-merge-applies-a-zoom", disk.zoom == 110 && disk.quality == L"lossless");
        TCheck (ok, L"cfg-merge-reports-merged", merged.cookie == b.cookie && merged.zoom == 110);
    }

    // 2) Concurrent writers: legal JSON, no leftover temp files, fields still valid.
    {
        Config seeder;
        seeder.cookie = L"MUSIC_U=cfgtest-seed; __csrf=csrf-seed";
        seeder.quality = L"exhigh";
        seeder.font = L"Microsoft YaHei";
        seeder.zoom = 100;
        std::wstring err;
        TCheck (ok, L"cfg-seed", seeder.SaveFields (kCfgAll, &err));
        std::vector<std::thread> workers;
        std::atomic<int> failedSaves {0};
        for (int t = 0; t < 4; ++t)
        {
            workers.emplace_back ([t, &failedSaves] () {
                for (int i = 0; i < 40; ++i)
                {
                    Config c;
                    bool saved = false;
                    if (t % 2 == 0)
                    {
                        c.zoom = kZoomMin + ((i * 10) % 60);
                        saved = c.SaveFields (kCfgZoom);
                    }
                    else
                    {
                        c.font = (i % 2 == 0) ? L"Microsoft YaHei" : L"Segoe UI";
                        saved = c.SaveFields (kCfgFont);
                    }
                    if (! saved)
                        ++failedSaves;
                }
            });
        }
        for (auto& w : workers)
            w.join ();
        TCheck (ok, L"cfg-concurrent-all-saves-ok", failedSaves.load () == 0);
        Json::Value root;
        TCheck (ok, L"cfg-concurrent-valid-json", Json::Parse (CfgTestRead (cfgPath), root) && root.isObject ());
        const Config disk = Config::Load ();
        TCheck (ok, L"cfg-concurrent-keeps-cookie", disk.cookie == L"MUSIC_U=cfgtest-seed; __csrf=csrf-seed");
        TCheck (ok, L"cfg-concurrent-zoom-range", disk.zoom >= kZoomMin && disk.zoom <= kZoomMax);
        TCheck (ok, L"cfg-concurrent-keeps-quality", disk.quality == L"exhigh");
        int leftovers = 0;
        for (std::filesystem::directory_iterator it (dir, ec), end; ! ec && it != end; it.increment (ec))
        {
            const std::wstring name = it->path ().filename ().wstring ();
            if (name.find (L".tmp") != std::wstring::npos)
                ++leftovers;
        }
        TCheck (ok, L"cfg-concurrent-no-temp-leftovers", leftovers == 0);
    }

    // 3) Corrupt config: backup first, salvage readable fields, never write an empty login state.
    {
        const std::wstring cookieValue =
            std::wstring (L"MUSIC_U") + L"=" + L"cfgtest-corrupt; __csrf=csrf-x";
        const std::string corrupt =
            std::string ("{\n  \"cookie\": \"") + Text::ToUtf8 (cookieValue) +
            "\",\n  \"quality\": \"exhigh\",\n"
            "  \"font\": \"Segoe UI\",\n  \"zoom\": 120,\n  \"extra\": [1, 2";
        CfgTestWrite (cfgPath, corrupt);
        const Config broken = Config::Load ();
        TCheck (ok, L"cfg-corrupt-flagged",
                broken.corrupt && ! broken.corruptBackup.empty () && ! broken.loadNote.empty ());
        TCheck (ok, L"cfg-corrupt-defaults", broken.cookie.empty () && broken.zoom == 100);
        TCheck (ok, L"cfg-corrupt-backup-exact", CfgTestRead (dir / broken.corruptBackup) == corrupt);

        Config z;
        z.zoom = 90;
        std::wstring err;
        Config merged;
        TCheck (ok, L"cfg-corrupt-zoom-save", z.SaveFields (kCfgZoom, &err, &merged));
        const Config disk = Config::Load ();
        TCheck (ok, L"cfg-corrupt-keeps-login", disk.cookie == cookieValue);
        TCheck (ok, L"cfg-corrupt-keeps-quality", disk.quality == L"exhigh");
        TCheck (ok, L"cfg-corrupt-applies-zoom", disk.zoom == 90 && ! disk.corrupt);
        int backups = 0;
        for (std::filesystem::directory_iterator it (dir, ec), end; ! ec && it != end; it.increment (ec))
        {
            const std::wstring name = it->path ().filename ().wstring ();
            if (name.rfind (L"config.json.corrupt-", 0) == 0)
                ++backups;
        }
        TCheck (ok, L"cfg-corrupt-single-backup", backups == 1);

        // Login cookie whose literal is unreadable: saving zoom must refuse rather than wipe it.
        const std::string broken2 =
            std::string ("{\n  \"zoom\": 110,\n  \"cookie\": \"") + Text::ToUtf8 (cookieValue);
        CfgTestWrite (cfgPath, broken2);
        const Config stillBroken = Config::Load ();
        TCheck (ok, L"cfg-corrupt2-flagged", stillBroken.corrupt && ! stillBroken.corruptBackup.empty ());
        Config z2;
        z2.zoom = 80;
        std::wstring err2;
        TCheck (ok, L"cfg-corrupt2-refuses-empty-login", ! z2.SaveFields (kCfgZoom, &err2) && ! err2.empty ());
        TCheck (ok, L"cfg-corrupt2-file-preserved", CfgTestRead (cfgPath) == broken2);

        // Quote boundary: a value whose closing quote is followed by the next key (not , or })
        // must not be accepted as a valid literal, so the login state still counts as lost.
        const std::string broken3 =
            std::string ("{\"cookie\":\"") + Text::ToUtf8 (cookieValue) +
            "\"quality\":\"exhigh\", \"zoom\": 110}";
        CfgTestWrite (cfgPath, broken3);
        const Config stillBroken3 = Config::Load ();
        TCheck (ok, L"cfg-corrupt3-flagged", stillBroken3.corrupt);
        Config z3;
        z3.zoom = 80;
        std::wstring err3;
        TCheck (ok, L"cfg-corrupt3-refuses-empty-login", ! z3.SaveFields (kCfgZoom, &err3) && ! err3.empty ());
        TCheck (ok, L"cfg-corrupt3-file-preserved", CfgTestRead (cfgPath) == broken3);
    }

    // 4) ClearCache on a clean isolated dir: real counts, idempotent, failures reported (not 0).
    {
        const Path cache = dir / L"cache";
        std::filesystem::create_directories (cache / L"sub", ec);
        CfgTestWrite (cache / L"a.txt", "aaa");
        CfgTestWrite (cache / L"sub" / L"b.txt", "bb");
        const Runtime::CacheClearResult first = Runtime::ClearCache ();
        TCheck (ok, L"cfg-cache-clear-ok", first.ok && first.removedFiles == 2 && ! std::filesystem::exists (cache));
        const Runtime::CacheClearResult second = Runtime::ClearCache ();
        TCheck (ok, L"cfg-cache-clear-empty", second.ok && second.removedFiles == 0);
        TCheck (ok, L"cfg-cache-keeps-config", std::filesystem::exists (cfgPath));

        std::filesystem::create_directories (cache, ec);
        const Path locked = cache / L"locked.bin";
        CfgTestWrite (locked, "locked");
        HANDLE hold = CreateFileW (locked.c_str (), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
        TCheck (ok, L"cfg-cache-lock-hold", hold != INVALID_HANDLE_VALUE);
        const Runtime::CacheClearResult failed = Runtime::ClearCache ();
        if (hold != INVALID_HANDLE_VALUE)
            CloseHandle (hold);
        TCheck (ok, L"cfg-cache-failure-reported", ! failed.ok && ! failed.error.empty ());
        std::filesystem::remove_all (cache, ec);
    }

    // 5) Clear-cache CLI policy: the real data dir needs --yes; isolated test dirs do not.
    {
        TCheck (ok, L"cfg-clear-cli-confirm-required", ! ClearCacheCliAllowed (false, false));
        TCheck (ok, L"cfg-clear-cli-yes-allowed", ClearCacheCliAllowed (false, true));
        TCheck (ok, L"cfg-clear-cli-isolated-allowed", ClearCacheCliAllowed (true, false));
        // End-to-end CLI path in the isolated data dir: no --yes still clears (rc 0) and reports.
        {
            const Path cliCache = dir / L"cache";
            std::filesystem::create_directories (cliCache, ec);
            CfgTestWrite (cliCache / L"cli.txt", "cli");
            wchar_t a0[] = L"nettest";
            wchar_t a1[] = L"clear-cache";
            wchar_t* av[2] = {a0, a1};
            const int rc = CmdClearCache (2, av);
            TCheck (ok, L"cfg-clear-cli-isolated-rc0", rc == 0);
            TCheck (ok, L"cfg-clear-cli-isolated-removed", ! std::filesystem::exists (cliCache));
        }
    }

    std::filesystem::remove_all (dir, ec);
    Print (L"cfgtest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

std::atomic<bool> gT08RunEntered {false};
std::atomic<int> gT08RunEnters {0};
std::atomic<int> gT08RunExits {0};
// Deterministic ORT cancellation helper: the observer sets this flag as soon as inference enters.
std::atomic<bool>* gT08CancelOnEnter = nullptr;

void T08RunObserver (bool entered)
{
    if (entered)
    {
        gT08RunEnters.fetch_add (1);
        gT08RunEntered.store (true);
        if (gT08CancelOnEnter)
            gT08CancelOnEnter->store (true, std::memory_order_release);
    }
    else
    {
        gT08RunExits.fetch_add (1);
    }
}

int CmdAnalyzeTest ()
{
    bool ok = true;
    EnvGuard modelsGuard (L"NETMUSIC_MODELS_DIR");

    wchar_t tmp[1024] = {};
    const DWORD n = GetTempPathW (1024, tmp);
    const std::filesystem::path dir = std::filesystem::path (std::wstring (tmp, n)) /
                                      (L"netmusic-t08-" + std::to_wstring (GetCurrentProcessId ()) + L"-" +
                                       std::to_wstring (GetTickCount64 ()));
    std::error_code ec;
    std::filesystem::create_directories (dir, ec);

    wchar_t exeBuf[1024] = {};
    const DWORD exeLen = GetModuleFileNameW (nullptr, exeBuf, 1024);
    const std::filesystem::path exeDir = std::filesystem::path (std::wstring (exeBuf, exeLen)).parent_path ();
    const std::filesystem::path realModels = exeDir / L"models";
    const bool haveModels = std::filesystem::exists (realModels / L"beat_this_small0.onnx", ec) &&
                            std::filesystem::exists (realModels / L"drone-v2.onnx", ec) &&
                            std::filesystem::exists (exeDir / L"onnxruntime.dll", ec);
    TCheck (ok, L"t08-models-available", haveModels);
    const std::filesystem::path emptyModels = dir / L"empty-models";
    std::filesystem::create_directories (emptyModels, ec);
    auto setModels = [&] (const std::filesystem::path& p) { SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", p.c_str ()); };

    // --- model / DSP cache isolation -------------------------------------------------------
    const std::filesystem::path sample = dir / L"sample-120-c-major.wav";
    TCheck (ok, L"t08-sample-generated", TestWav::Write (sample, 120.0, 0, false, 16.0));
    const std::filesystem::path sidecar = std::filesystem::path (sample.wstring () + L".analysis.txt");
    if (! ok)
    {
        std::filesystem::remove_all (dir, ec);
        Print (L"analyzetest", L"FAIL");
        return 1;
    }

    // 1) Empty model override -> DSP fallback, nothing cached.
    setModels (emptyModels);
    const Analysis::Result dsp = Analysis::AnalyzeFile (sample.wstring (), false, nullptr);
    TCheck (ok, L"t08-dsp-ok", dsp.ok && ! dsp.cached && ! dsp.bpmFromModel && ! dsp.keyFromModel);
    TCheck (ok, L"t08-dsp-plausible", std::isfinite (dsp.bpm) && dsp.bpm >= 20.0 && dsp.bpm <= 300.0 &&
                                          dsp.bpmInt > 0 && dsp.keyName == L"C 大调");
    TCheck (ok, L"t08-dsp-no-sidecar", ! std::filesystem::exists (sidecar, ec));

    // 2) Models restored -> the DSP run must not satisfy the cache: full model recompute.
    setModels (realModels);
    const Analysis::Result model = Analysis::AnalyzeFile (sample.wstring (), false, nullptr);
    TCheck (ok, L"t08-model-recompute", model.ok && ! model.cached && model.bpmFromModel && model.keyFromModel &&
                                           std::isfinite (model.bpm) && model.tonic == 0 && ! model.minor);
    TCheck (ok, L"t08-model-sidecar-written", std::filesystem::exists (sidecar, ec));
    {
        std::ifstream in (sidecar, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf ();
        const std::string body = ss.str ();
        TCheck (ok, L"t08-model-sidecar-fingerprint",
                body.find ("version=7\n") != std::string::npos &&
                    body.find ("models=beat-this-small0+drone-v2\n") != std::string::npos);
    }

    // 3) Second model run is served from the sidecar.
    const Analysis::Result hit = Analysis::AnalyzeFile (sample.wstring (), false, nullptr);
    TCheck (ok, L"t08-model-cached", hit.ok && hit.cached && hit.bpmFromModel && hit.keyFromModel &&
                                        hit.bpm == model.bpm && hit.bpmInt == model.bpmInt &&
                                        hit.tonic == model.tonic);

    // --- corrupted sidecars are rejected and recomputed ----------------------------------
    const uint64_t sampleSize = std::filesystem::file_size (sample, ec);
    const std::string sizeText = std::to_string (static_cast<unsigned long long> (sampleSize));
    const std::string modelFingerprint = "beat-this-small0+drone-v2";
    auto sidecarText = [&] (const std::string& bpm, const std::string& bpmInt, const std::string& tonic,
                            const std::string& minor, const std::string& version = "7",
                            const std::string& source = "model",
                            const std::string& models = "beat-this-small0+drone-v2",
                            const std::string& size = std::string ()) {
        std::string body = "version=" + version + "\n";
        if (! source.empty ())
            body += "source=" + source + "\n";
        if (! models.empty ())
            body += "models=" + models + "\n";
        body += "size=" + (size.empty () ? sizeText : size) + "\n";
        body += "bpm=" + bpm + "\n";
        if (! bpmInt.empty ())
            body += "bpmInt=" + bpmInt + "\n";
        if (! tonic.empty ())
            body += "tonic=" + tonic + "\n";
        if (! minor.empty ())
            body += "minor=" + minor + "\n";
        return body;
    };
    struct BadCache
    {
        const wchar_t* name;
        std::string body;
    };
    const BadCache badCases[] = {
        {L"nan", sidecarText ("nan", "120", "0", "0")},
        {L"inf-overflow", sidecarText ("1e999", "120", "0", "0")},
        {L"negative", sidecarText ("-120.00", "-120", "0", "0")},
        {L"too-small", sidecarText ("12.00", "12", "0", "0")},
        {L"bpmInt-zero", sidecarText ("120.00", "0", "0", "0")},
        {L"tonic-range", sidecarText ("120.00", "120", "12", "0")},
        {L"minor-invalid", sidecarText ("120.00", "120", "0", "2")},
        {L"missing-minor", sidecarText ("120.00", "120", "0", "")},
        {L"missing-source", sidecarText ("120.00", "120", "0", "0", "7", "")},
        {L"missing-models", sidecarText ("120.00", "120", "0", "0", "7", "model", "")},
        {L"models-wrong-old-skey", sidecarText ("120.00", "120", "0", "0", "7", "model", "beat-this-small0+skey")},
        {L"models-wrong-keynet-only", sidecarText ("120.00", "120", "0", "0", "7", "model", "beat-this-small0+keynet")},
        {L"version-3", sidecarText ("120.00", "120", "0", "0", "3")},
        {L"version-4-legacy", sidecarText ("120.00", "120", "0", "0", "4")},
        {L"version-6-future", sidecarText ("120.00", "120", "0", "0", "6")},
        {L"size-mismatch", sidecarText ("120.00", "120", "0", "0", "7", "model", modelFingerprint, sizeText + "0")},
        {L"garbage-bpm", sidecarText ("120abc", "120", "0", "0")},
        {L"duplicate-bpm",
         "version=7\nsource=model\nmodels=" + modelFingerprint + "\nsize=" + sizeText +
             "\nbpm=nan\nbpm=120.00\nbpmInt=120\ntonic=0\nminor=0\n"},
        {L"duplicate-source",
         "version=7\nsource=dsp\nsource=model\nmodels=" + modelFingerprint + "\nsize=" + sizeText +
             "\nbpm=120.00\nbpmInt=120\ntonic=0\nminor=0\n"},
        {L"duplicate-version",
         "version=3\nversion=7\nsource=model\nmodels=" + modelFingerprint + "\nsize=" + sizeText +
             "\nbpm=120.00\nbpmInt=120\ntonic=0\nminor=0\n"},
        {L"duplicate-models",
         "version=7\nsource=model\nmodels=beat-this-small0+keynet\nmodels=" + modelFingerprint + "\nsize=" + sizeText +
             "\nbpm=120.00\nbpmInt=120\ntonic=0\nminor=0\n"},
        {L"nul-bpm-suffix", sidecarText (std::string ("120.00\0junk", 11), "120", "0", "0")},
        {L"nul-size-suffix",
         sidecarText ("120.00", "120", "0", "0", "7", "model", modelFingerprint, sizeText + std::string ("\0x", 2))},
        {L"nul-models-suffix",
         sidecarText ("120.00", "120", "0", "0", "7", "model", modelFingerprint + std::string ("\0x", 2))},
        {L"oversized", sidecarText ("120.00", "120", "0", "0") + std::string (5000, 'x')},
    };
    for (const BadCache& bad : badCases)
    {
        {
            std::ofstream out (sidecar, std::ios::binary | std::ios::trunc);
            out.write (bad.body.data (), static_cast<std::streamsize> (bad.body.size ()));
        }
        const Analysis::Result r = Analysis::AnalyzeFile (sample.wstring (), false, nullptr);
        const bool valid = r.ok && ! r.cached && std::isfinite (r.bpm) && r.bpm >= 20.0 && r.bpm <= 300.0 &&
                           r.bpmInt == static_cast<int> (std::lround (r.bpm)) && r.tonic >= 0 && r.tonic <= 11 &&
                           r.bpmFromModel && r.keyFromModel;
        TCheck (ok, std::wstring (L"t08-cache-") + bad.name + L"-recomputed", valid);
    }
    const Analysis::Result afterBad = Analysis::AnalyzeFile (sample.wstring (), false, nullptr);
    TCheck (ok, L"t08-cache-rewritten-cached", afterBad.ok && afterBad.cached && afterBad.bpm == model.bpm);

    // --- 10 s of pure silence fails on both paths and never writes a cache ----------------
    const std::filesystem::path silent = dir / L"silent-10s.wav";
    TCheck (ok, L"t08-silence-generated", TestWav::WriteSilence (silent, 10.0));
    const std::filesystem::path silentSidecar = std::filesystem::path (silent.wstring () + L".analysis.txt");
    setModels (realModels);
    const Analysis::Result silentModel = Analysis::AnalyzeFile (silent.wstring (), false, nullptr);
    TCheck (ok, L"t08-silence-model-fails", ! silentModel.ok && ! silentModel.cached &&
                                                silentModel.error.find (L"安静") != std::wstring::npos);
    TCheck (ok, L"t08-silence-model-no-cache", ! std::filesystem::exists (silentSidecar, ec));
    setModels (emptyModels);
    const Analysis::Result silentDsp = Analysis::AnalyzeFile (silent.wstring (), false, nullptr);
    TCheck (ok, L"t08-silence-dsp-fails", ! silentDsp.ok && ! silentDsp.cached &&
                                              silentDsp.error.find (L"安静") != std::wstring::npos);
    TCheck (ok, L"t08-silence-dsp-no-cache", ! std::filesystem::exists (silentSidecar, ec));

    // --- near-silence dither (non-zero peak) and DC (non-zero RMS) are rejected too -------
    const std::filesystem::path dither = dir / L"dither-10s.wav";
    TCheck (ok, L"t08-dither-generated", TestWav::WriteDither (dither, 10.0));
    const std::filesystem::path ditherSidecar = std::filesystem::path (dither.wstring () + L".analysis.txt");
    setModels (realModels);
    const Analysis::Result ditherModel = Analysis::AnalyzeFile (dither.wstring (), false, nullptr);
    TCheck (ok, L"t08-dither-model-fails",
            ! ditherModel.ok && ! ditherModel.cached && ditherModel.error.find (L"安静") != std::wstring::npos);
    TCheck (ok, L"t08-dither-model-no-cache", ! std::filesystem::exists (ditherSidecar, ec));
    setModels (emptyModels);
    const Analysis::Result ditherDsp = Analysis::AnalyzeFile (dither.wstring (), false, nullptr);
    TCheck (ok, L"t08-dither-dsp-fails",
            ! ditherDsp.ok && ! ditherDsp.cached && ditherDsp.error.find (L"安静") != std::wstring::npos);
    TCheck (ok, L"t08-dither-dsp-no-cache", ! std::filesystem::exists (ditherSidecar, ec));

    const std::filesystem::path dc = dir / L"dc-10s.wav";
    TCheck (ok, L"t08-dc-generated", TestWav::WriteConstant (dc, 10.0, 8000));
    const std::filesystem::path dcSidecar = std::filesystem::path (dc.wstring () + L".analysis.txt");
    setModels (emptyModels);
    const Analysis::Result dcDsp = Analysis::AnalyzeFile (dc.wstring (), false, nullptr);
    TCheck (ok, L"t08-dc-dsp-fails", ! dcDsp.ok && ! dcDsp.cached &&
                                          dcDsp.error.find (L"安静") != std::wstring::npos);
    TCheck (ok, L"t08-dc-dsp-no-cache", ! std::filesystem::exists (dcSidecar, ec));

    // --- 2 s short audio: drone-v2 skips quietly (below the 3 s gate), DSP key fills in ---------
    setModels (realModels);
    const std::filesystem::path shortWav = dir / L"short-2s.wav";
    TCheck (ok, L"t08-short-generated", TestWav::Write (shortWav, 120.0, 0, false, 2.0));
    {
        Audio::Pcm pcm;
        std::wstring decErr;
        const bool decoded = Audio::DecodeMono (shortWav.wstring (), 44100, pcm, decErr, nullptr);
        TCheck (ok, L"t08-short-decoded", decoded);
        int tonic = -1;
        bool minor = false;
        std::wstring keyErr;
        const bool keyOk =
            decoded && KeyModel::EstimateKey (pcm.mono, pcm.sampleRate, tonic, minor, keyErr, nullptr);
        TCheck (ok, L"t08-short-keymodel-skipped", ! keyOk && keyErr == L"音频过短");
    }
    const std::filesystem::path shortSidecar = std::filesystem::path (shortWav.wstring () + L".analysis.txt");
    const Analysis::Result shortRes = Analysis::AnalyzeFile (shortWav.wstring (), false, nullptr);
    TCheck (ok, L"t08-short-dsp-key-fallback", shortRes.ok && ! shortRes.keyFromModel &&
                                                   std::isfinite (shortRes.bpm) && shortRes.bpm > 0.0 &&
                                                   shortRes.tonic >= 0 && shortRes.tonic <= 11 &&
                                                   shortRes.keyName == L"C 大调");
    TCheck (ok, L"t08-short-no-sidecar", ! std::filesystem::exists (shortSidecar, ec));

    // The 3 s gate still runs the real drone-v2 model (C major on the synthetic triad).
    const std::filesystem::path boundWav = dir / L"bound-3s.wav";
    TCheck (ok, L"t08-bound-generated", TestWav::Write (boundWav, 120.0, 0, false, 3.0));
    {
        Audio::Pcm pcm;
        std::wstring decErr;
        const bool decoded = Audio::DecodeMono (boundWav.wstring (), 44100, pcm, decErr, nullptr);
        int tonic = -1;
        bool minor = false;
        std::wstring keyErr;
        const bool keyOk =
            decoded && KeyModel::EstimateKey (pcm.mono, pcm.sampleRate, tonic, minor, keyErr, nullptr);
        TCheck (ok, L"t08-bound-keymodel-runs", keyOk && tonic == 0 && ! minor);
    }

    // --- cancellation: ORT Run is terminated deterministically via OrtRunOptions ------------
    Onnx::SetRunObserverForTest (T08RunObserver);
    const std::filesystem::path longWav = dir / L"long-100s.wav";
    TCheck (ok, L"t08-long-generated", TestWav::Write (longWav, 90.0, 2, false, 100.0));
    const std::filesystem::path longSidecar = std::filesystem::path (longWav.wstring () + L".analysis.txt");
    {
        setModels (realModels);
        gT08RunEntered.store (false);
        gT08RunEnters.store (0);
        gT08RunExits.store (0);
        std::atomic<bool> cancel {false};
        Analysis::Result result;
        ULONGLONG returnedAt = 0;
        std::thread worker ([&] () {
            result = Analysis::AnalyzeFile (longWav.wstring (), false, &cancel);
            returnedAt = GetTickCount64 ();
        });
        const ULONGLONG waitStart = GetTickCount64 ();
        while (! gT08RunEntered.load () && GetTickCount64 () - waitStart < 15000)
            Sleep (1);
        const bool entered = gT08RunEntered.load ();
        const ULONGLONG cancelAt = GetTickCount64 ();
        cancel.store (true);
        worker.join ();
        TCheck (ok, L"t08-cancel-ort-run-entered", entered && gT08RunEnters.load () >= 1);
        TCheck (ok, L"t08-cancel-ort-cancelled",
                ! result.ok && ! result.cached && result.error == L"已取消");
        TCheck (ok, L"t08-cancel-ort-run-exited", gT08RunExits.load () == gT08RunEnters.load ());
        TCheck (ok, L"t08-cancel-ort-fast", entered && returnedAt - cancelAt < 2000);
        TCheck (ok, L"t08-cancel-ort-no-sidecar", ! std::filesystem::exists (longSidecar, ec));
    }
    {
        Audio::Pcm pcm;
        std::wstring decErr;
        const bool decoded = Audio::DecodeMono (longWav.wstring (), 44100, pcm, decErr, nullptr);
        TCheck (ok, L"t08-cancel-key-decoded", decoded);
        gT08RunEntered.store (false);
        gT08RunEnters.store (0);
        gT08RunExits.store (0);
        std::atomic<bool> cancel {false};
        int tonic = -1;
        bool minor = false;
        std::wstring keyErr;
        bool keyOk = true;
        ULONGLONG returnedAt = 0;
        // Deterministic ORT-Run cancellation: the observer flips cancel right as inference enters,
        // so the RunOptions watcher terminates the call before the fast key model can finish.
        gT08CancelOnEnter = &cancel;
        const ULONGLONG cancelAt = GetTickCount64 ();
        std::thread worker ([&] () {
            keyOk = KeyModel::EstimateKey (pcm.mono, pcm.sampleRate, tonic, minor, keyErr, &cancel);
            returnedAt = GetTickCount64 ();
        });
        worker.join ();
        gT08CancelOnEnter = nullptr;
        TCheck (ok, L"t08-cancel-key-entered", gT08RunEnters.load () >= 1);
        TCheck (ok, L"t08-cancel-key-cancelled", ! keyOk && keyErr == L"已取消");
        TCheck (ok, L"t08-cancel-key-exited", gT08RunExits.load () == gT08RunEnters.load ());
        TCheck (ok, L"t08-cancel-key-fast", returnedAt - cancelAt < 2000);
        Print (L"t08-cancel-key-ms", std::to_wstring (returnedAt - cancelAt));
    }
    // Cancellation inside the CQT front end (before any inference is entered): a background kick
    // flips cancel while the transform runs on 100 s of audio and the call returns promptly.
    {
        Audio::Pcm pcm;
        std::wstring decErr;
        const bool decoded = Audio::DecodeMono (longWav.wstring (), 44100, pcm, decErr, nullptr);
        TCheck (ok, L"t08-cancel-key-cqt-decoded", decoded);
        gT08RunEntered.store (false);
        gT08RunEnters.store (0);
        gT08RunExits.store (0);
        std::atomic<bool> cancel {false};
        std::atomic<ULONGLONG> cancelAt {0};
        int tonic = -1;
        bool minor = false;
        std::wstring keyErr;
        bool keyOk = true;
        ULONGLONG returnedAt = 0;
        std::thread worker ([&] () {
            keyOk = KeyModel::EstimateKey (pcm.mono, pcm.sampleRate, tonic, minor, keyErr, &cancel);
            returnedAt = GetTickCount64 ();
        });
        Sleep (5);
        cancelAt.store (GetTickCount64 ());
        cancel.store (true);
        worker.join ();
        const ULONGLONG stopMs = cancelAt.load () > 0 ? returnedAt - cancelAt.load () : 999999;
        TCheck (ok, L"t08-cancel-key-cqt-cancelled", ! keyOk && keyErr == L"已取消");
        TCheck (ok, L"t08-cancel-key-cqt-no-inference", gT08RunEnters.load () == 0);
        TCheck (ok, L"t08-cancel-key-cqt-fast", stopMs < 2000);
        Print (L"t08-cancel-key-cqt-ms", std::to_wstring (stopMs));
    }
    Onnx::SetRunObserverForTest (nullptr);

    // --- DSP fallback cancellation loops ---------------------------------------------------
    {
        setModels (emptyModels);
        std::atomic<bool> cancel {false};
        std::atomic<ULONGLONG> cancelAt {0};
        std::thread kick ([&] () {
            Sleep (60);
            cancelAt.store (GetTickCount64 ());
            cancel.store (true);
        });
        const Analysis::Result cr = Analysis::AnalyzeFile (longWav.wstring (), false, &cancel);
        const ULONGLONG returnedAt = GetTickCount64 ();
        kick.join ();
        const ULONGLONG stopMs = cancelAt.load () > 0 ? returnedAt - cancelAt.load () : 999999;
        TCheck (ok, L"t08-cancel-dsp", ! cr.ok && ! cr.cached && cr.error == L"已取消");
        TCheck (ok, L"t08-cancel-dsp-fast", stopMs < 2000);
        std::filesystem::remove (longSidecar, ec);
    }

    std::filesystem::remove_all (dir, ec);
    Print (L"analyzetest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

// --- T09: minimal ONNX model synthesis for abnormal output tensor tests ----------------------
struct OnnxProto
{
    static void Varint (std::string& out, uint64_t v)
    {
        while (v >= 0x80)
        {
            out.push_back (static_cast<char> ((v & 0x7F) | 0x80));
            v >>= 7;
        }
        out.push_back (static_cast<char> (v));
    }
    static std::string VarintField (int field, uint64_t v)
    {
        std::string out;
        Varint (out, (static_cast<uint64_t> (field) << 3) | 0);
        Varint (out, v);
        return out;
    }
    static std::string BytesField (int field, const std::string& payload)
    {
        std::string out;
        Varint (out, (static_cast<uint64_t> (field) << 3) | 2);
        Varint (out, payload.size ());
        out += payload;
        return out;
    }
};

std::string OnnxTensorType (int elementType, int rank)
{
    std::string shape;
    for (int i = 0; i < rank; ++i)
    {
        const std::string param = std::string ("d") + std::to_string (i);
        // TensorShapeProto.dim -> Dimension.dim_param (2)
        shape += OnnxProto::BytesField (1, OnnxProto::BytesField (2, param));
    }
    std::string tensor = OnnxProto::VarintField (1, static_cast<uint64_t> (elementType));
    if (rank > 0)
        tensor += OnnxProto::BytesField (2, shape);
    return tensor;
}

std::string OnnxValueInfo (const std::string& name, int elementType, int rank)
{
    // ValueInfoProto{name=1, type=2 TypeProto{tensor_type=1 Tensor}}; rank 0 leaves the shape
    // unknown so ONNX Runtime does not reject the inferred output shape.
    return OnnxProto::BytesField (1, name) +
           OnnxProto::BytesField (2, OnnxProto::BytesField (1, OnnxTensorType (elementType, rank)));
}

std::string OnnxAttrInt (const std::string& name, int64_t value)
{
    // AttributeProto: name=1, i=3, type=20 (INT=2)
    return OnnxProto::BytesField (1, name) + OnnxProto::VarintField (3, static_cast<uint64_t> (value)) +
           OnnxProto::VarintField (20, 2);
}

std::string OnnxAttrInts (const std::string& name, const std::vector<int64_t>& values)
{
    // AttributeProto: name=1, ints=8 (unpacked), type=20 (INTS=7)
    std::string attr = OnnxProto::BytesField (1, name);
    for (int64_t v : values)
        attr += OnnxProto::VarintField (8, static_cast<uint64_t> (v));
    attr += OnnxProto::VarintField (20, 7);
    return attr;
}

enum class OnnxTestModel { Identity, CastInt64, ReduceMeanAll };

// Builds a tiny single-node opset-13 ONNX model taking a dynamic-shape FLOAT input named
// inputName and emitting one output "y":
//   Identity      -> FLOAT with the same shape (valid control model)
//   CastInt64     -> INT64 tensor (wrong element type)
//   ReduceMeanAll -> FLOAT scalar (wrong shape / element count)
std::string MakeOnnxModel (const std::string& inputName, int inputRank, OnnxTestModel kind)
{
    std::string node = OnnxProto::BytesField (1, inputName); // NodeProto.input
    node += OnnxProto::BytesField (2, "y");                  // NodeProto.output
    std::string attrs;
    int outputType = 1; // FLOAT
    if (kind == OnnxTestModel::Identity)
    {
        node += OnnxProto::BytesField (4, "Identity");
    }
    else if (kind == OnnxTestModel::CastInt64)
    {
        node += OnnxProto::BytesField (4, "Cast");
        attrs = OnnxProto::BytesField (5, OnnxAttrInt ("to", 7)); // INT64
        outputType = 7;
    }
    else
    {
        node += OnnxProto::BytesField (4, "ReduceMean");
        std::vector<int64_t> axes;
        for (int i = 0; i < inputRank; ++i)
            axes.push_back (i);
        attrs = OnnxProto::BytesField (5, OnnxAttrInts ("axes", axes));
        attrs += OnnxProto::BytesField (5, OnnxAttrInt ("keepdims", 0));
    }
    node += attrs;

    std::string graph;
    graph += OnnxProto::BytesField (1, node);                                     // GraphProto.node
    graph += OnnxProto::BytesField (2, "g");                                      // GraphProto.name
    graph += OnnxProto::BytesField (11, OnnxValueInfo (inputName, 1, inputRank)); // GraphProto.input
    graph += OnnxProto::BytesField (12, OnnxValueInfo ("y", outputType, 0));      // GraphProto.output

    std::string model;
    model += OnnxProto::VarintField (1, 7); // ModelProto.ir_version
    model += OnnxProto::BytesField (7, graph);
    model += OnnxProto::BytesField (8, OnnxProto::VarintField (2, 13)); // opset_import.version
    return model;
}

// Beat This!-shaped two-output model: input "mel" [1, frames, 128]; output 0 is a valid FLOAT
// tensor of shape [1, frames] (ReduceMean over the mel axis, keepdims=0), while output 1 is
// either Cast-to-INT64 of the full input (wrong type) or ReduceMean over all axes (scalar FLOAT,
// wrong shape). This exercises metadata validation on output 2 and partial-result cleanup.
std::string MakeBeatTwoOutputModel (bool secondWrongType)
{
    std::string node0 = OnnxProto::BytesField (1, "mel") + OnnxProto::BytesField (2, "beat") +
                        OnnxProto::BytesField (4, "ReduceMean");
    node0 += OnnxProto::BytesField (5, OnnxAttrInts ("axes", {2}));
    node0 += OnnxProto::BytesField (5, OnnxAttrInt ("keepdims", 0));

    std::string node1 = OnnxProto::BytesField (1, "mel") + OnnxProto::BytesField (2, "downbeat");
    int secondType = 1;
    if (secondWrongType)
    {
        node1 += OnnxProto::BytesField (4, "Cast");
        node1 += OnnxProto::BytesField (5, OnnxAttrInt ("to", 7));
        secondType = 7;
    }
    else
    {
        node1 += OnnxProto::BytesField (4, "ReduceMean");
        node1 += OnnxProto::BytesField (5, OnnxAttrInts ("axes", {0, 1, 2}));
        node1 += OnnxProto::BytesField (5, OnnxAttrInt ("keepdims", 0));
    }

    std::string graph;
    graph += OnnxProto::BytesField (1, node0);
    graph += OnnxProto::BytesField (1, node1);
    graph += OnnxProto::BytesField (2, "g");
    graph += OnnxProto::BytesField (11, OnnxValueInfo ("mel", 1, 3));
    graph += OnnxProto::BytesField (12, OnnxValueInfo ("beat", 1, 0));
    graph += OnnxProto::BytesField (12, OnnxValueInfo ("downbeat", secondType, 0));

    std::string model;
    model += OnnxProto::VarintField (1, 7);
    model += OnnxProto::BytesField (7, graph);
    model += OnnxProto::BytesField (8, OnnxProto::VarintField (2, 13));
    return model;
}

// Key-model-shaped constant model: input "features" [1,192,T], output "logits" [1,24] filled with
// the given value. Used to prove NaN/Inf logits are rejected and fall back to the DSP key estimator
// without poisoning the cache.
std::string MakeConstant24Model (float value)
{
    std::string raw (24 * sizeof (float), '\0');
    for (size_t i = 0; i < 24; ++i)
        std::memcpy (&raw[i * sizeof (float)], &value, sizeof (float));
    // TensorProto{dims=1:[1,24], data_type=2:[1 (FLOAT)], raw_data=9}
    std::string tensor =
        OnnxProto::VarintField (1, 1) + OnnxProto::VarintField (1, 24) + OnnxProto::VarintField (2, 1) +
        OnnxProto::BytesField (9, raw);
    // AttributeProto{name=1:"value", t=5:TensorProto, type=20:TENSOR(4)}
    std::string attr = OnnxProto::BytesField (1, "value") + OnnxProto::BytesField (5, tensor) +
                       OnnxProto::VarintField (20, 4);
    std::string node = OnnxProto::BytesField (2, "logits") + OnnxProto::BytesField (4, "Constant") +
                       OnnxProto::BytesField (5, attr);
    std::string graph;
    graph += OnnxProto::BytesField (1, node);
    graph += OnnxProto::BytesField (2, "g");
    graph += OnnxProto::BytesField (11, OnnxValueInfo ("features", 1, 3));
    graph += OnnxProto::BytesField (12, OnnxValueInfo ("logits", 1, 0));
    std::string model;
    model += OnnxProto::VarintField (1, 7);
    model += OnnxProto::BytesField (7, graph);
    model += OnnxProto::BytesField (8, OnnxProto::VarintField (2, 13));
    return model;
}

bool WriteBinaryFile (const std::filesystem::path& path, const std::string& data)
{
    std::error_code ec;
    if (path.has_parent_path ())
        std::filesystem::create_directories (path.parent_path (), ec);
    std::ofstream out (path, std::ios::binary | std::ios::trunc);
    if (! out)
        return false;
    out.write (data.data (), static_cast<std::streamsize> (data.size ()));
    return static_cast<bool> (out);
}

int CmdOnnxTest ()
{
    bool ok = true;
    EnvGuard modelsGuard (L"NETMUSIC_MODELS_DIR");
    EnvGuard ortGuard (L"NETMUSIC_ONNXRUNTIME_DLL");
    // Start from a clean loader state even if an earlier command in this process used the runtime.
    Onnx::Shutdown ();
    Onnx::Init ();

    wchar_t tmp[1024] = {};
    const DWORD n = GetTempPathW (1024, tmp);
    const std::filesystem::path dir = std::filesystem::path (std::wstring (tmp, n)) /
                                      (L"netmusic-t09-" + std::to_wstring (GetCurrentProcessId ()) + L"-" +
                                       std::to_wstring (GetTickCount64 ()));
    std::error_code ec;
    std::filesystem::create_directories (dir, ec);

    wchar_t exeBuf[1024] = {};
    const DWORD exeLen = GetModuleFileNameW (nullptr, exeBuf, 1024);
    const std::filesystem::path exeDir = std::filesystem::path (std::wstring (exeBuf, exeLen)).parent_path ();
    const std::filesystem::path realModels = exeDir / L"models";
    const std::filesystem::path realDll = exeDir / L"onnxruntime.dll";
    const bool haveAssets = std::filesystem::exists (realModels / L"beat_this_small0.onnx", ec) &&
                            std::filesystem::exists (realModels / L"drone-v2.onnx", ec) &&
                            std::filesystem::exists (realDll, ec);
    TCheck (ok, L"t09-assets-available", haveAssets);
    if (! haveAssets)
    {
        std::filesystem::remove_all (dir, ec);
        Print (L"onnxtest", L"FAIL");
        return 1;
    }

    // Runtime DLL copy whose path contains non-ASCII characters and a space: the loader must
    // resolve the full path, and FreeLibrary must unlock the copy after Shutdown.
    const std::filesystem::path copyDir = dir / L"运行库 副本";
    const std::filesystem::path copyDll = copyDir / L"onnxruntime.dll";
    std::filesystem::create_directories (copyDir, ec);
    ec.clear ();
    std::filesystem::copy_file (realDll, copyDll, std::filesystem::copy_options::overwrite_existing, ec);
    const bool copyOk = ! ec && std::filesystem::exists (copyDll, ec);
    TCheck (ok, L"t09-runtime-copy-staged", copyOk);
    SetEnvironmentVariableW (L"NETMUSIC_ONNXRUNTIME_DLL", copyDll.c_str ());
    SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", realModels.c_str ());

    // A loaded DLL stays readable, but an exclusive read/write open fails with a sharing
    // violation until FreeLibrary drops the loader's reference.
    auto exclusiveOpen = [] (const std::filesystem::path& p) {
        HANDLE h = CreateFileW (p.c_str (), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return false;
        CloseHandle (h);
        return true;
    };

    const std::filesystem::path baseWav = dir / L"t09-120.wav";
    const bool wavOk = TestWav::Write (baseWav, 120.0, 0, false, 8.0);
    TCheck (ok, L"t09-wav-generated", wavOk);
    constexpr int kThreads = 12;
    const std::filesystem::path waveDir = dir / L"wave";
    std::filesystem::create_directories (waveDir, ec);
    std::vector<std::filesystem::path> waveFiles;
    bool copiesOk = wavOk;
    for (int i = 0; i < kThreads; ++i)
    {
        const std::filesystem::path p = waveDir / (L"track-" + std::to_wstring (i) + L".wav");
        std::error_code cec;
        if (wavOk)
            std::filesystem::copy_file (baseWav, p, std::filesystem::copy_options::overwrite_existing, cec);
        copiesOk = copiesOk && ! cec && std::filesystem::exists (p, cec);
        waveFiles.push_back (p);
    }
    TCheck (ok, L"t09-wave-files-ready", copiesOk);

    auto runWave = [&] (bool force, const wchar_t* tag) {
        std::atomic<int> ready {0};
        std::atomic<bool> go {false};
        std::vector<Analysis::Result> results (kThreads);
        std::vector<int> threw (kThreads, 0);
        std::vector<std::thread> threads;
        threads.reserve (kThreads);
        for (int i = 0; i < kThreads; ++i)
        {
            threads.emplace_back ([&, i] () {
                ready.fetch_add (1, std::memory_order_release);
                while (! go.load (std::memory_order_acquire))
                    std::this_thread::yield ();
                try
                {
                    results[i] = Analysis::AnalyzeFile (waveFiles[i].wstring (), force, nullptr);
                }
                catch (...)
                {
                    threw[i] = 1;
                }
            });
        }
        const ULONGLONG waitStart = GetTickCount64 ();
        while (ready.load (std::memory_order_acquire) < kThreads && GetTickCount64 () - waitStart < 5000)
            Sleep (1);
        const bool allStarted = ready.load (std::memory_order_acquire) == kThreads;
        go.store (true, std::memory_order_release);
        for (auto& t : threads)
            t.join ();
        int good = 0;
        int same = 0;
        for (int i = 0; i < kThreads; ++i)
        {
            const Analysis::Result& r = results[i];
            const bool model = threw[i] == 0 && r.ok && ! r.cached && r.bpmFromModel && r.keyFromModel &&
                               std::isfinite (r.bpm) && r.bpm >= 20.0 && r.bpm <= 300.0 &&
                               r.tonic == 0 && ! r.minor && r.keyName == L"C 大调";
            if (model)
                ++good;
            if (i == 0)
            {
                if (model)
                    ++same;
            }
            else if (model && std::fabs (r.bpm - results[0].bpm) < 0.01 &&
                     r.tonic == results[0].tonic && r.minor == results[0].minor)
            {
                ++same;
            }
            if (! model)
            {
                wchar_t buf[256];
                std::swprintf (buf, 256,
                               L"ok=%d cached=%d bpmFromModel=%d keyFromModel=%d bpm=%.3f tonic=%d minor=%d key=%ls err=%ls",
                               r.ok ? 1 : 0, r.cached ? 1 : 0, r.bpmFromModel ? 1 : 0, r.keyFromModel ? 1 : 0,
                               r.bpm, r.tonic, r.minor ? 1 : 0, r.keyName.c_str (), r.error.c_str ());
                Print (std::wstring (tag) + L"-thread-" + std::to_wstring (i), buf);
            }
        }
        TCheck (ok, std::wstring (tag) + L"-started", allStarted);
        TCheck (ok, std::wstring (tag) + L"-models", good == kThreads);
        TCheck (ok, std::wstring (tag) + L"-consistent", same == kThreads);
    };

    // --- concurrent first use: 12 threads start analyses together from a fresh loader state ----
    const int envBefore = Onnx::EnvCreationCountForTest ();
    runWave (false, L"t09-concurrent-first");
    TCheck (ok, L"t09-single-env-created", Onnx::EnvCreationCountForTest () - envBefore == 1);
    TCheck (ok, L"t09-copy-locked-while-loaded", copyOk && ! exclusiveOpen (copyDll));
    TCheck (ok, L"t09-api-available", Onnx::Api () != nullptr);

    // --- repeated stress on the already loaded runtime: no new env, no crash, same results ----
    runWave (true, L"t09-concurrent-repeat");
    TCheck (ok, L"t09-repeat-single-env", Onnx::EnvCreationCountForTest () - envBefore == 1);
    TCheck (ok, L"t09-repeat-copy-locked", copyOk && ! exclusiveOpen (copyDll));

    // --- ONNX Runtime error text is real UTF-8 -> UTF-16 (Chinese model path round-trips) -----
    {
        const std::filesystem::path chineseDir = dir / L"中文模型目录";
        std::filesystem::create_directories (chineseDir, ec);
        const std::filesystem::path badModel = chineseDir / L"坏模型.onnx";
        WriteBinaryFile (badModel, "not an onnx model");
        Onnx::Session session;
        std::wstring err;
        const bool loaded = session.Load (badModel.wstring (), err);
        TCheck (ok, L"t09-bad-model-rejected", ! loaded && ! err.empty ());
        TCheck (ok, L"t09-error-utf8-path", err.find (L"中文模型目录") != std::wstring::npos);
        if (err.find (L"中文模型目录") == std::wstring::npos)
            Print (L"t09-error-debug", err);
    }

    // --- output tensor metadata validation: type, rank, dims and element count ----------------
    const std::filesystem::path identityModel = dir / L"identity.onnx";
    const std::filesystem::path castModel = dir / L"cast-int64.onnx";
    TCheck (ok, L"t09-identity-model-written",
            WriteBinaryFile (identityModel, MakeOnnxModel ("x", 2, OnnxTestModel::Identity)));
    TCheck (ok, L"t09-cast-model-written",
            WriteBinaryFile (castModel, MakeOnnxModel ("x", 2, OnnxTestModel::CastInt64)));
    {
        std::vector<float> input (4, 0.5f);
        const int64_t shape[2] = {1, 4};
        std::vector<std::vector<float>> outputs;
        std::vector<std::vector<int64_t>> shapes;
        std::wstring err;
        Onnx::Session session;
        const bool loaded = session.Load (identityModel.wstring (), err);
        TCheck (ok, L"t09-identity-model-loaded", loaded);
        if (loaded)
        {
            const bool exact = session.Run ("x", input.data (), shape, 2, {{1, 4}}, outputs, shapes, err);
            TCheck (ok, L"t09-exact-shape-accepted",
                    exact && outputs.size () == 1 && outputs[0].size () == 4 && shapes.size () == 1 &&
                        shapes[0] == std::vector<int64_t> {1, 4});
            outputs.clear ();
            shapes.clear ();
            // Same element count (4) but a different rank: a product-only check would accept it.
            const bool rankRun = session.Run ("x", input.data (), shape, 2, {{4}}, outputs, shapes, err);
            TCheck (ok, L"t09-rank-mismatch-rejected",
                    ! rankRun && err.find (L"尺寸") != std::wstring::npos && outputs.empty () && shapes.empty ());
            outputs.clear ();
            shapes.clear ();
            // Same element count (4) but different dimensions: also rejected.
            const bool dimsRun = session.Run ("x", input.data (), shape, 2, {{4, 1}}, outputs, shapes, err);
            TCheck (ok, L"t09-dims-mismatch-rejected",
                    ! dimsRun && err.find (L"尺寸") != std::wstring::npos && outputs.empty () && shapes.empty ());
            outputs.clear ();
            shapes.clear ();
            const bool countRun = session.Run ("x", input.data (), shape, 2, {{1, 5}}, outputs, shapes, err);
            TCheck (ok, L"t09-count-mismatch-rejected",
                    ! countRun && err.find (L"尺寸") != std::wstring::npos && outputs.empty () && shapes.empty ());
            if (! exact || rankRun || dimsRun || countRun)
                Print (L"t09-shape-debug", err);
        }
    }
    {
        std::vector<float> input (4, 0.5f);
        const int64_t shape[2] = {1, 4};
        std::vector<std::vector<float>> outputs;
        std::vector<std::vector<int64_t>> shapes;
        std::wstring err;
        Onnx::Session session;
        const bool loaded = session.Load (castModel.wstring (), err);
        TCheck (ok, L"t09-cast-model-loaded", loaded);
        if (loaded)
        {
            const bool ran = session.Run ("x", input.data (), shape, 2, {{1, 4}}, outputs, shapes, err);
            TCheck (ok, L"t09-badtype-rejected", ! ran && err.find (L"类型") != std::wstring::npos);
            TCheck (ok, L"t09-badtype-no-output", outputs.empty () && shapes.empty ());
            if (ran || err.find (L"类型") == std::wstring::npos)
                Print (L"t09-badtype-debug", err);
        }
    }

    // --- two-output beat-shaped model: output 0 valid, output 1 invalid; partial results clear -
    const std::filesystem::path beatTypeModel = dir / L"beat-badtype.onnx";
    const std::filesystem::path beatShapeModel = dir / L"beat-badshape.onnx";
    TCheck (ok, L"t09-beat-badtype-model-written", WriteBinaryFile (beatTypeModel, MakeBeatTwoOutputModel (true)));
    TCheck (ok, L"t09-beat-badshape-model-written",
            WriteBinaryFile (beatShapeModel, MakeBeatTwoOutputModel (false)));
    for (int variant = 0; variant < 2; ++variant)
    {
        const std::filesystem::path model = variant == 0 ? beatTypeModel : beatShapeModel;
        const std::wstring tag = variant == 0 ? L"t09-beat-badtype" : L"t09-beat-badshape";
        const std::wstring wantErr = variant == 0 ? L"类型" : L"尺寸";
        std::vector<float> input (4 * 128, 0.25f);
        const int64_t shape[3] = {1, 4, 128};
        std::vector<std::vector<float>> outputs;
        std::vector<std::vector<int64_t>> shapes;
        std::wstring err;
        Onnx::Session session;
        const bool loaded = session.Load (model.wstring (), err);
        TCheck (ok, tag + L"-loaded", loaded);
        if (loaded)
        {
            const bool ran = session.Run ("mel", input.data (), shape, 3, {{1, 4}, {1, 4}}, outputs, shapes, err);
            TCheck (ok, tag + L"-rejected", ! ran && err.find (wantErr) != std::wstring::npos);
            TCheck (ok, tag + L"-partial-cleared", outputs.empty () && shapes.empty ());
            if (ran || err.find (wantErr) == std::wstring::npos)
                Print (tag + L"-debug", err);
        }
    }

    // --- end-to-end fallback to the DSP estimator when models emit abnormal tensors ----------
    {
        const std::filesystem::path badTypeModels = dir / L"badtype-models";
        std::filesystem::create_directories (badTypeModels, ec);
        WriteBinaryFile (badTypeModels / L"beat_this_small0.onnx", MakeBeatTwoOutputModel (true));
        WriteBinaryFile (badTypeModels / L"drone-v2.onnx", MakeOnnxModel ("features", 3, OnnxTestModel::CastInt64));
        const std::filesystem::path fbWav = dir / L"t09-fallback-type.wav";
        TestWav::Write (fbWav, 120.0, 0, false, 8.0);
        const std::filesystem::path fbSidecar (fbWav.wstring () + L".analysis.txt");
        SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", badTypeModels.c_str ());
        const Analysis::Result r = Analysis::AnalyzeFile (fbWav.wstring (), false, nullptr);
        TCheck (ok, L"t09-badtype-fallback-ok", r.ok && ! r.cached && ! r.bpmFromModel && ! r.keyFromModel);
        TCheck (ok, L"t09-badtype-fallback-values",
                std::isfinite (r.bpm) && r.bpm > 0.0 && r.tonic >= 0 && r.tonic <= 11);
        TCheck (ok, L"t09-badtype-fallback-no-cache", ! std::filesystem::exists (fbSidecar, ec));
    }
    {
        const std::filesystem::path badShapeModels = dir / L"badshape-models";
        std::filesystem::create_directories (badShapeModels, ec);
        WriteBinaryFile (badShapeModels / L"beat_this_small0.onnx", MakeBeatTwoOutputModel (false));
        WriteBinaryFile (badShapeModels / L"drone-v2.onnx", MakeOnnxModel ("features", 3, OnnxTestModel::ReduceMeanAll));
        const std::filesystem::path fbWav = dir / L"t09-fallback-shape.wav";
        TestWav::Write (fbWav, 120.0, 0, false, 8.0);
        const std::filesystem::path fbSidecar (fbWav.wstring () + L".analysis.txt");
        SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", badShapeModels.c_str ());
        const Analysis::Result r = Analysis::AnalyzeFile (fbWav.wstring (), false, nullptr);
        TCheck (ok, L"t09-badshape-fallback-ok", r.ok && ! r.cached && ! r.bpmFromModel && ! r.keyFromModel);
        TCheck (ok, L"t09-badshape-fallback-values",
                std::isfinite (r.bpm) && r.bpm > 0.0 && r.tonic >= 0 && r.tonic <= 11);
        TCheck (ok, L"t09-badshape-fallback-no-cache", ! std::filesystem::exists (fbSidecar, ec));
    }
    // --- per-dimension fallback: a failing key model must not drag BPM (and vice versa) ---------
    auto copyModel = [&] (const std::filesystem::path& dirPath, const wchar_t* name) {
        std::filesystem::create_directories (dirPath, ec);
        std::error_code cec;
        std::filesystem::copy_file (realModels / name, dirPath / name,
                                    std::filesystem::copy_options::overwrite_existing, cec);
        return ! cec && std::filesystem::exists (dirPath / name, cec);
    };
    {
        // NaN key logits: BPM still from Beat This!, key falls back to DSP, nothing cached.
        const std::filesystem::path nanModels = dir / L"key-nan-models";
        const bool staged = copyModel (nanModels, L"beat_this_small0.onnx") &&
                            WriteBinaryFile (nanModels / L"drone-v2.onnx",
                                             MakeConstant24Model (std::numeric_limits<float>::quiet_NaN ()));
        TCheck (ok, L"t09-key-nan-models-written", staged);
        const std::filesystem::path fbWav = dir / L"t09-key-nan.wav";
        TestWav::Write (fbWav, 120.0, 0, false, 8.0);
        const std::filesystem::path fbSidecar (fbWav.wstring () + L".analysis.txt");
        SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", nanModels.c_str ());
        const Analysis::Result r = Analysis::AnalyzeFile (fbWav.wstring (), false, nullptr);
        TCheck (ok, L"t09-key-nan-fallback-ok", r.ok && ! r.cached && r.bpmFromModel && ! r.keyFromModel);
        TCheck (ok, L"t09-key-nan-fallback-values",
                std::isfinite (r.bpm) && r.bpm > 0.0 && r.tonic >= 0 && r.tonic <= 11);
        TCheck (ok, L"t09-key-nan-fallback-no-cache", ! std::filesystem::exists (fbSidecar, ec));
    }
    {
        // Inf key logits: same isolated fallback.
        const std::filesystem::path infModels = dir / L"key-inf-models";
        const bool staged = copyModel (infModels, L"beat_this_small0.onnx") &&
                            WriteBinaryFile (infModels / L"drone-v2.onnx",
                                             MakeConstant24Model (std::numeric_limits<float>::infinity ()));
        TCheck (ok, L"t09-key-inf-models-written", staged);
        const std::filesystem::path fbWav = dir / L"t09-key-inf.wav";
        TestWav::Write (fbWav, 120.0, 0, false, 8.0);
        const std::filesystem::path fbSidecar (fbWav.wstring () + L".analysis.txt");
        SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", infModels.c_str ());
        const Analysis::Result r = Analysis::AnalyzeFile (fbWav.wstring (), false, nullptr);
        TCheck (ok, L"t09-key-inf-fallback-ok", r.ok && ! r.cached && r.bpmFromModel && ! r.keyFromModel);
        TCheck (ok, L"t09-key-inf-fallback-no-cache", ! std::filesystem::exists (fbSidecar, ec));
    }
    {
        // Truncated / non-ONNX drone-v2 file and a completely missing drone-v2 file.
        const std::filesystem::path truncModels = dir / L"key-truncated-models";
        TCheck (ok, L"t09-key-truncated-models-written",
                copyModel (truncModels, L"beat_this_small0.onnx") &&
                    WriteBinaryFile (truncModels / L"drone-v2.onnx", "not an onnx model"));
        const std::filesystem::path fbWav = dir / L"t09-key-truncated.wav";
        TestWav::Write (fbWav, 120.0, 0, false, 8.0);
        const std::filesystem::path fbSidecar (fbWav.wstring () + L".analysis.txt");
        SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", truncModels.c_str ());
        const Analysis::Result r = Analysis::AnalyzeFile (fbWav.wstring (), false, nullptr);
        TCheck (ok, L"t09-key-truncated-fallback-ok", r.ok && ! r.cached && r.bpmFromModel && ! r.keyFromModel);
        TCheck (ok, L"t09-key-truncated-fallback-no-cache", ! std::filesystem::exists (fbSidecar, ec));

        const std::filesystem::path missingModels = dir / L"missing-key-models";
        TCheck (ok, L"t09-missing-key-models-written", copyModel (missingModels, L"beat_this_small0.onnx"));
        const std::filesystem::path missingWav = dir / L"t09-key-missing.wav";
        TestWav::Write (missingWav, 120.0, 0, false, 8.0);
        const std::filesystem::path missingSidecar (missingWav.wstring () + L".analysis.txt");
        SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", missingModels.c_str ());
        const Analysis::Result mr = Analysis::AnalyzeFile (missingWav.wstring (), false, nullptr);
        TCheck (ok, L"t09-key-missing-fallback-ok", mr.ok && ! mr.cached && mr.bpmFromModel && ! mr.keyFromModel);
        TCheck (ok, L"t09-key-missing-fallback-no-cache", ! std::filesystem::exists (missingSidecar, ec));
    }
    {
        // BPM model fails while the real drone-v2.onnx is present: key still comes from drone-v2.
        const std::filesystem::path beatBadModels = dir / L"beat-bad-models";
        TCheck (ok, L"t09-beat-bad-models-written",
                copyModel (beatBadModels, L"drone-v2.onnx") &&
                    WriteBinaryFile (beatBadModels / L"beat_this_small0.onnx", MakeBeatTwoOutputModel (true)));
        const std::filesystem::path fbWav = dir / L"t09-beat-bad.wav";
        TestWav::Write (fbWav, 120.0, 0, false, 8.0);
        const std::filesystem::path fbSidecar (fbWav.wstring () + L".analysis.txt");
        SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", beatBadModels.c_str ());
        const Analysis::Result r = Analysis::AnalyzeFile (fbWav.wstring (), false, nullptr);
        TCheck (ok, L"t09-beat-bad-key-kept", r.ok && ! r.cached && ! r.bpmFromModel && r.keyFromModel &&
                                                r.tonic == 0 && ! r.minor && r.keyName == L"C 大调");
        TCheck (ok, L"t09-beat-bad-no-cache", ! std::filesystem::exists (fbSidecar, ec));
    }
    SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", realModels.c_str ());

    // --- sticky Shutdown: after module deinit Api()/Load() never reload the DLL; the runtime is
    //     released and a late analysis falls back to DSP without re-locking the copy -----------
    TCheck (ok, L"t09-loaded-before-shutdown", copyOk && ! exclusiveOpen (copyDll));
    Onnx::Shutdown ();
    TCheck (ok, L"t09-shutdown-unlocks-copy", copyOk && exclusiveOpen (copyDll));
    TCheck (ok, L"t09-shutdown-sticky-api-null", Onnx::Api () == nullptr);
    TCheck (ok, L"t09-shutdown-sticky-no-lock", copyOk && exclusiveOpen (copyDll));
    const int envAfterShutdown = Onnx::EnvCreationCountForTest ();
    {
        const std::filesystem::path postWav = dir / L"t09-post-shutdown.wav";
        TestWav::Write (postWav, 120.0, 0, false, 8.0);
        const std::filesystem::path postSidecar (postWav.wstring () + L".analysis.txt");
        const Analysis::Result r = Analysis::AnalyzeFile (postWav.wstring (), false, nullptr);
        TCheck (ok, L"t09-post-shutdown-dsp-fallback", r.ok && ! r.bpmFromModel && ! r.keyFromModel);
        TCheck (ok, L"t09-post-shutdown-no-reload",
                copyOk && exclusiveOpen (copyDll) && Onnx::EnvCreationCountForTest () == envAfterShutdown &&
                    ! std::filesystem::exists (postSidecar, ec));
    }

    // --- Init re-arms for the next InitDll cycle: the next analysis reloads the DLL/env --------
    Onnx::Init ();
    {
        const std::filesystem::path reloadWav = dir / L"t09-reload.wav";
        TestWav::Write (reloadWav, 120.0, 0, false, 8.0);
        const Analysis::Result r = Analysis::AnalyzeFile (reloadWav.wstring (), false, nullptr);
        TCheck (ok, L"t09-reload-uses-model", r.ok && r.bpmFromModel && r.keyFromModel && r.tonic == 0 && ! r.minor);
        TCheck (ok, L"t09-reload-env-recreated", Onnx::EnvCreationCountForTest () == envAfterShutdown + 1);
        TCheck (ok, L"t09-reload-locks-copy", copyOk && ! exclusiveOpen (copyDll));
    }

    // --- deferred shutdown: a live Session keeps the runtime mapped until it is destroyed ------
    {
        std::wstring err;
        Onnx::Session session;
        const bool loaded = session.Load ((realModels / L"drone-v2.onnx").wstring (), err);
        TCheck (ok, L"t09-deferred-session-loaded", loaded);
        Onnx::Shutdown ();
        TCheck (ok, L"t09-deferred-api-null", Onnx::Api () == nullptr);
        TCheck (ok, L"t09-deferred-still-mapped", copyOk && ! exclusiveOpen (copyDll));
        Onnx::Session blocked;
        std::wstring blockErr;
        const bool blockedLoaded = blocked.Load ((realModels / L"drone-v2.onnx").wstring (), blockErr);
        TCheck (ok, L"t09-deferred-load-blocked", ! blockedLoaded && blockErr == L"模型运行库已卸载");
        TCheck (ok, L"t09-deferred-load-no-reload", Onnx::EnvCreationCountForTest () == envAfterShutdown + 1);
        TCheck (ok, L"t09-deferred-still-mapped-2", copyOk && ! exclusiveOpen (copyDll));
    }
    TCheck (ok, L"t09-deferred-unlocked-on-last-session", copyOk && exclusiveOpen (copyDll));
    TCheck (ok, L"t09-deferred-sticky-api-null", Onnx::Api () == nullptr);
    if (copyOk)
    {
        const std::filesystem::path moved = copyDir / L"onnxruntime-moved.dll";
        std::error_code moveEc;
        std::filesystem::rename (copyDll, moved, moveEc);
        TCheck (ok, L"t09-unloaded-dll-movable", ! moveEc && std::filesystem::exists (moved, ec));
        std::error_code delEc;
        const bool removed = std::filesystem::remove (moved, delEc);
        TCheck (ok, L"t09-unloaded-dll-deletable", removed && ! delEc);
    }

    // --- unavailable / bogus runtime paths fail cleanly and leave no module mapped -----------
    {
        const std::filesystem::path missing = dir / L"missing-runtime.dll";
        SetEnvironmentVariableW (L"NETMUSIC_ONNXRUNTIME_DLL", missing.c_str ());
        Onnx::Init ();
        // A nonexistent override falls back to <module dir>\onnxruntime.dll (the nettest build
        // dir has the real DLL), so the runtime still becomes available there.
        TCheck (ok, L"t09-missing-override-falls-back", Onnx::Api () != nullptr);
        Onnx::Shutdown ();
    }
    {
        const std::filesystem::path bogus = dir / L"bogus-runtime.dll";
        WriteBinaryFile (bogus, "not a pe image");
        SetEnvironmentVariableW (L"NETMUSIC_ONNXRUNTIME_DLL", bogus.c_str ());
        Onnx::Init ();
        TCheck (ok, L"t09-bogus-runtime-null", Onnx::Api () == nullptr);
        Onnx::Shutdown ();
    }
    {
        wchar_t sysDir[MAX_PATH] = {};
        const UINT sysLen = GetSystemDirectoryW (sysDir, MAX_PATH);
        const std::filesystem::path versionSrc = std::filesystem::path (std::wstring (sysDir, sysLen)) / L"version.dll";
        const std::filesystem::path versionCopy = dir / L"not-onnx-runtime.dll";
        std::error_code vc;
        if (std::filesystem::exists (versionSrc, vc))
            std::filesystem::copy_file (versionSrc, versionCopy, std::filesystem::copy_options::overwrite_existing, vc);
        const bool haveVersion = ! vc && std::filesystem::exists (versionCopy, vc);
        TCheck (ok, L"t09-version-dll-available", haveVersion);
        if (haveVersion)
        {
            SetEnvironmentVariableW (L"NETMUSIC_ONNXRUNTIME_DLL", versionCopy.c_str ());
            Onnx::Init ();
            TCheck (ok, L"t09-missing-export-null", Onnx::Api () == nullptr);
            TCheck (ok, L"t09-missing-export-unlocks", exclusiveOpen (versionCopy));
            Onnx::Shutdown ();
        }
    }

    // Re-arm lazy loading for the next command in this process (a real plugin calls InitModule
    // / InitDll); nothing is loaded until the next Api()/Session::Load().
    Onnx::Init ();
    std::filesystem::remove_all (dir, ec);
    Print (L"onnxtest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

// nettest modelpath [--module-dir <dir>] <fileName>
// Prints found=<bool> and path=<resolved path> and always exits 0 when the arguments parse (the
// caller inspects "found"); 2 on a usage error.
int CmdModelPath (int argc, wchar_t** argv)
{
    const wchar_t* usage = L"usage: nettest modelpath [--module-dir <dir>] <fileName>";
    bool haveModuleDir = false;
    std::filesystem::path moduleDir;
    std::wstring fileName;
    for (int i = 2; i < argc; ++i)
    {
        const std::wstring arg = argv[i];
        if (arg == L"--module-dir")
        {
            if (i + 1 >= argc)
            {
                Print (L"error", usage);
                return 2;
            }
            moduleDir = std::filesystem::path (argv[++i]);
            haveModuleDir = true;
        }
        else if (fileName.empty ())
        {
            fileName = arg;
        }
        else
        {
            Print (L"error", usage);
            return 2;
        }
    }
    if (fileName.empty ())
    {
        Print (L"error", usage);
        return 2;
    }
    const std::wstring found = haveModuleDir ? Onnx::FindModelInDir (moduleDir, fileName.c_str ())
                                             : Onnx::FindModel (fileName.c_str ());
    Print (L"found", found.empty () ? L"false" : L"true");
    Print (L"path", found);
    return 0;
}

// Separator-normalised, case-folded key so two spellings of the same path compare equal.
std::wstring ModelPathKey (const std::filesystem::path& p)
{
    std::wstring s = p.lexically_normal ().generic_wstring ();
    while (s.size () > 1 && s.back () == L'/')
        s.pop_back ();
    for (wchar_t& c : s)
        c = static_cast<wchar_t> (towlower (c == L'\\' ? L'/' : c));
    return s;
}

// Deletes the synthetic WAV and its analysis sidecar on every exit path, and removes the temp
// directory only when it ends up empty (a caller-supplied directory keeps its other files).
struct ModelInstallCleanup
{
    std::filesystem::path wav;
    std::filesystem::path sidecar;
    std::filesystem::path dir;
    ~ModelInstallCleanup ()
    {
        std::error_code ec;
        if (! wav.empty ())
            std::filesystem::remove (wav, ec);
        if (! sidecar.empty ())
            std::filesystem::remove (sidecar, ec);
        if (! dir.empty () && std::filesystem::is_directory (dir, ec) && std::filesystem::is_empty (dir, ec))
            std::filesystem::remove (dir, ec);
    }
};

// nettest modelinstalltest --expect-model-dir <dir> [--analyze-dir <tempDir>] <fileName1> [...]
// Proves the installed layout (models inside the bundle model directory next to the module
// directory, e.g. Netmusic.vst3\Contents\Resources) without any
// NETMUSIC_MODELS_DIR / NETMUSIC_ONNXRUNTIME_DLL override: the runtime is loaded from this
// executable's directory and every model name must resolve to <expect-model-dir>\<fileName>.
// With --analyze-dir a synthetic WAV is analyzed and must produce model (not DSP) results.
int CmdModelInstallTest (int argc, wchar_t** argv)
{
    const wchar_t* usage = L"usage: nettest modelinstalltest --expect-model-dir <dir> [--analyze-dir <tempDir>] "
                           L"<fileName1> [fileName2 ...]";
    bool ok = true;
    std::filesystem::path expectDir;
    std::filesystem::path analyzeDir;
    bool haveAnalyze = false;
    std::vector<std::wstring> names;
    for (int i = 2; i < argc; ++i)
    {
        const std::wstring arg = argv[i];
        if (arg == L"--expect-model-dir")
        {
            if (i + 1 >= argc)
            {
                Print (L"error", usage);
                return 2;
            }
            expectDir = std::filesystem::path (argv[++i]);
        }
        else if (arg == L"--analyze-dir")
        {
            if (i + 1 >= argc)
            {
                Print (L"error", usage);
                return 2;
            }
            analyzeDir = std::filesystem::path (argv[++i]);
            haveAnalyze = true;
        }
        else if (! arg.empty () && arg[0] == L'-')
        {
            Print (L"error", L"unknown option: " + arg);
            return 2;
        }
        else
        {
            names.push_back (arg);
        }
    }
    if (expectDir.empty () || names.empty ())
    {
        Print (L"error", usage);
        return 2;
    }
    expectDir = expectDir.lexically_normal ();

    EnvGuard modelsGuard (L"NETMUSIC_MODELS_DIR");
    EnvGuard ortGuard (L"NETMUSIC_ONNXRUNTIME_DLL");
    // Clear both overrides so the runtime loads from this executable's directory and FindModel()
    // resolves through the module-directory search order, then reset the loader state.
    SetEnvironmentVariableW (L"NETMUSIC_MODELS_DIR", nullptr);
    SetEnvironmentVariableW (L"NETMUSIC_ONNXRUNTIME_DLL", nullptr);
    Onnx::Shutdown ();
    Onnx::Init ();

    for (const std::wstring& name : names)
    {
        const std::wstring found = Onnx::FindModel (name.c_str ());
        const std::filesystem::path expected = (expectDir / name).lexically_normal ();
        std::error_code ec;
        const bool exists = ! found.empty () && std::filesystem::is_regular_file (found, ec);
        const bool matches = ! found.empty () && ModelPathKey (found) == ModelPathKey (expected);
        TCheck (ok, L"model-path:" + name, ! found.empty () && matches && exists);
        if (found.empty ())
            Print (L"model-FAIL", name + L" not found, expected " + expected.wstring ());
        else if (! matches)
            Print (L"model-FAIL", name + L" resolved to " + found + L", expected " + expected.wstring ());
        else if (! exists)
            Print (L"model-FAIL", name + L" resolved to a missing file " + found);
    }

    if (haveAnalyze)
    {
        const bool apiOk = Onnx::Api () != nullptr;
        TCheck (ok, L"model-runtime-from-module-dir", apiOk);
        if (! apiOk)
            Print (L"model-FAIL", L"onnxruntime.dll could not be loaded from the module directory");

        std::error_code ec;
        std::filesystem::create_directories (analyzeDir, ec);
        ModelInstallCleanup cleanup;
        cleanup.dir = analyzeDir;
        cleanup.wav = analyzeDir / L"nm-model-install-test.wav";
        cleanup.sidecar = std::filesystem::path (cleanup.wav.wstring () + L".analysis.txt");
        const bool wavOk = TestWav::Write (cleanup.wav, 120.0, 0, false, 10.0);
        TCheck (ok, L"model-analyze-wav-generated", wavOk);
        if (wavOk)
        {
            const Analysis::Result r = Analysis::AnalyzeFile (cleanup.wav.wstring (), true, nullptr);
            TCheck (ok, L"model-analyze-ok", r.ok);
            TCheck (ok, L"model-analyze-bpm-from-model", r.ok && r.bpmFromModel);
            TCheck (ok, L"model-analyze-key-from-model", r.ok && r.keyFromModel);
            if (! (r.ok && r.bpmFromModel && r.keyFromModel))
                Print (L"model-FAIL", L"analysis did not use both models: ok=" + std::wstring (r.ok ? L"1" : L"0") +
                                          L" bpmFromModel=" + (r.bpmFromModel ? L"1" : L"0") +
                                          L" keyFromModel=" + (r.keyFromModel ? L"1" : L"0") +
                                          (r.error.empty () ? std::wstring () : L" error=" + r.error));
        }
    }

    // Leave the loader armed for whichever command runs next in this process.
    Onnx::Init ();
    Print (L"modelinstalltest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

// Automated reference alignment for the drone-v2 front end: the deterministic synthetic signal
// below was run through the drone reference front end (single-rate CQT: n_fft 32768, hop 4096,
// fmin 16.351597933828117 * 2^(8/12), 24 bins/octave, 1 % L1 sparsity, rows 8..199) emulated in
// Python and through librosa 1.1.0 cqt(sr=22050, hop_length=4096, fmin=..., n_bins=208,
// bins_per_octave=24) + onnxruntime drone-v2.onnx in the scratch venv; the CQT probes, global
// mean/L2 and model logits are asserted against that reference (algorithm vs librosa logits differ
// by at most 0.171 on this signal, same argmax).
int CmdKeyParityTest ()
{
    bool ok = true;
    wchar_t exeBuf[1024] = {};
    const DWORD exeLen = GetModuleFileNameW (nullptr, exeBuf, 1024);
    const std::filesystem::path exeDir = std::filesystem::path (std::wstring (exeBuf, exeLen)).parent_path ();
    const std::filesystem::path modelPath = exeDir / L"models" / L"drone-v2.onnx";
    std::error_code ec;
    const bool haveAssets = std::filesystem::exists (modelPath, ec) && std::filesystem::exists (exeDir / L"onnxruntime.dll", ec);
    TCheck (ok, L"t21-drone-assets", haveAssets);
    if (! haveAssets)
    {
        Print (L"keyparity", L"FAIL");
        return 1;
    }

    constexpr int kSamples = 44100; // 2 s at 22.05 kHz -> 11 CQT frames
    constexpr double kTwoPi = 6.28318530717958647692;
    std::vector<float> mono (kSamples);
    for (int i = 0; i < kSamples; ++i)
    {
        const double t = static_cast<double> (i) / 22050.0;
        const double s = std::sin (kTwoPi * 0.37 * t);
        const double env = 0.55 + 0.45 * s * s;
        const double sig = env * (0.42 * std::sin (kTwoPi * 130.8128 * t) +
                                  0.31 * std::sin (kTwoPi * 155.5635 * t + 0.2) +
                                  0.23 * std::sin (kTwoPi * 195.9977 * t + 0.7) +
                                  0.12 * std::sin (kTwoPi * (261.6256 + 0.8 * t) * t));
        mono[static_cast<size_t> (i)] = static_cast<float> (sig);
    }
    int frames = 0;
    const std::vector<float> cqt = KeyModel::ComputeLogCqt (mono.data (), mono.size (), 22050, frames, nullptr);
    TCheck (ok, L"t21-key-cqt-shape", frames == 11 && cqt.size () == static_cast<size_t> (192 * 11));
    if (frames == 11 && cqt.size () == static_cast<size_t> (192 * 11))
    {
        struct Probe
        {
            int bin;
            int frame;
            double expected;
        };
        const Probe probes[] = {
            {2, 0, 0.1951216},    {2, 5, 0.00000132},   {17, 2, 0.00111456},   {33, 7, 0.00007547},
            {47, 10, 2.13924932}, {60, 0, 0.41229144},  {81, 4, 0.00031303},   {90, 8, 0.00008528},
            {104, 10, 0.00022918}, {181, 10, 0.00006995}, {40, 5, 0.00151151}, {70, 3, 0.07130133},
        };
        double maxProbeErr = 0.0;
        for (const Probe& p : probes)
        {
            const double got = cqt[static_cast<size_t> (p.bin) * static_cast<size_t> (frames) +
                                   static_cast<size_t> (p.frame)];
            maxProbeErr = std::max (maxProbeErr, std::fabs (got - p.expected));
        }
        // The native front end differs from librosa's by at most ~0.029 on this signal (different
        // FFT/downsample implementation); the probes keep that envelope.
        TCheck (ok, L"t21-key-cqt-probes", maxProbeErr <= 0.035);
        double sum = 0.0;
        double sumSq = 0.0;
        for (float v : cqt)
        {
            sum += v;
            sumSq += static_cast<double> (v) * static_cast<double> (v);
        }
        const double mean = sum / static_cast<double> (cqt.size ());
        const double l2 = std::sqrt (sumSq);
        // Global moments of the reference algorithm emulation (mean_cpp/l2_cpp in drone_parity.json).
        TCheck (ok, L"t21-key-cqt-mean-l2",
                std::fabs (mean - 0.11746817) <= 1e-3 && std::fabs (l2 - 19.40650568) <= 0.02);

        // Logits of the reference algorithm emulation (drone_parity.json: logits_cpp_sim, argmax 1);
        // librosa-fed logits differ from these by at most 0.171 with the same argmax.
        const float reference[24] = {-1.5401074f, 2.5675454f,  -4.3802791f, -0.6857159f, -5.7287483f, -0.4586692f,
                                     -4.9602613f, -2.6623671f, -5.8096561f, -1.8513565f, -3.5295713f, -0.0457063f,
                                     -4.5253916f, -1.3899300f, -3.6675406f, -1.3118829f, -3.7075632f, -3.3303435f,
                                     -5.5402622f, -2.7960844f, -3.9838252f, -1.2876636f, -6.2792759f, -2.5207253f};
        Onnx::Session session;
        std::wstring err;
        const bool loaded = session.Load (modelPath.wstring (), err);
        TCheck (ok, L"t21-drone-model-loaded", loaded);
        if (loaded)
        {
            const int64_t shape[3] = {1, 192, static_cast<int64_t> (frames)};
            std::vector<std::vector<float>> outputs;
            std::vector<std::vector<int64_t>> shapes;
            const bool ran = session.Run ("features", cqt.data (), shape, 3, {{1, 24}}, outputs, shapes, err, nullptr);
            TCheck (ok, L"t21-drone-run", ran && outputs.size () == 1 && outputs[0].size () == 24);
            if (ran && outputs.size () == 1 && outputs[0].size () == 24)
            {
                double maxLogitDiff = 0.0;
                int best = 0;
                for (int i = 0; i < 24; ++i)
                {
                    maxLogitDiff =
                        std::max (maxLogitDiff, std::fabs (static_cast<double> (outputs[0][static_cast<size_t> (i)] - reference[i])));
                    if (outputs[0][static_cast<size_t> (i)] > outputs[0][static_cast<size_t> (best)])
                        best = i;
                }
                TCheck (ok, L"t21-drone-logits-tolerance", maxLogitDiff <= 0.1);
                TCheck (ok, L"t21-drone-argmax", best == 1);
                wchar_t buf[192];
                std::swprintf (buf, 192, L"maxCqtProbeErr=%.6f maxLogitDiff=%.6f argmax=%d", maxProbeErr, maxLogitDiff, best);
                Print (L"keyparity-stats", buf);
                if (maxLogitDiff > 0.1 || best != 1)
                    Print (L"keyparity-debug", err);
            }
        }
    }
    Print (L"keyparity", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

int CmdDataDirTest ()
{
    bool ok = true;
    EnvGuard dataDirGuard (L"NETMUSIC_DATA_DIR");
    SetEnvironmentVariableW (L"NETMUSIC_DATA_DIR", nullptr);
    const auto sameDir = [] (const Path& a, const Path& b) {
        return _wcsicmp (NormDirKey (a).c_str (), NormDirKey (b).c_str ()) == 0;
    };
    auto writeMarker = [] (const Path& file) {
        FILE* f = nullptr;
        if (_wfopen_s (&f, file.c_str (), L"wb") == 0 && f)
            std::fclose (f);
    };
    wchar_t tmp[1024] = {};
    const DWORD n = GetTempPathW (1024, tmp);
    const Path base = Path (std::wstring (tmp, n)) /
                      (L"netmusic-datadir-" + std::to_wstring (GetCurrentProcessId ()) + L"-" +
                       std::to_wstring (GetTickCount64 ()));
    std::error_code ec;

    // 1) repo-standard dist build keeps <root>/.runtime
    const Path fakeRepo = base / L"repo";
    const Path repoModule = fakeRepo / L"dist" / L"Netmusic.vst3" / L"Contents" / L"x86_64-win";
    std::filesystem::create_directories (repoModule, ec);
    writeMarker (fakeRepo / L"AGENTS.md");
    TCheck (ok, L"datadir-repo-root-recognized", sameDir (Runtime::RepoRootForModuleDir (repoModule), fakeRepo));
    TCheck (ok, L"datadir-repo-dist-keeps-runtime",
            sameDir (Runtime::DefaultDataDirForModuleDir (repoModule), fakeRepo / L".runtime"));

    // 2) installed/extracted copy under a parent that happens to contain AGENTS.md -> LocalAppData
    const Path strayParent = base / L"stray-parent";
    const Path strayModule = strayParent / L"extracted" / L"Netmusic.vst3" / L"Contents" / L"x86_64-win";
    std::filesystem::create_directories (strayModule, ec);
    writeMarker (strayParent / L"AGENTS.md");
    TCheck (ok, L"datadir-stray-agents-not-repo",
            Runtime::RepoRootForModuleDir (strayModule).empty () &&
                sameDir (Runtime::DefaultDataDirForModuleDir (strayModule), Runtime::LocalAppDataDir ()));

    // 3) no marker at all -> LocalAppData
    const Path plainModule = base / L"plain" / L"Netmusic.vst3" / L"Contents" / L"x86_64-win";
    std::filesystem::create_directories (plainModule, ec);
    TCheck (ok, L"datadir-no-marker-installed",
            Runtime::RepoRootForModuleDir (plainModule).empty () &&
                sameDir (Runtime::DefaultDataDirForModuleDir (plainModule), Runtime::LocalAppDataDir ()));

    // 4) this test host runs from build/ (outside dist/Netmusic.vst3) -> installed rules
    wchar_t exeBuf[1024] = {};
    const DWORD exeLen = GetModuleFileNameW (nullptr, exeBuf, 1024);
    Path repo = Path (std::wstring (exeBuf, exeLen)).parent_path ();
    for (int depth = 0; depth < 12 && ! repo.empty () && ! std::filesystem::exists (repo / L"AGENTS.md", ec); ++depth)
    {
        const Path parent = repo.parent_path ();
        if (parent == repo)
        {
            repo.clear ();
            break;
        }
        repo = parent;
    }
    TCheck (ok, L"datadir-repo-root-found", ! repo.empty () && std::filesystem::exists (repo / L"AGENTS.md", ec));
    if (! repo.empty ())
    {
        const Path realRepoModule = repo / L"dist" / L"Netmusic.vst3" / L"Contents" / L"x86_64-win";
        TCheck (ok, L"datadir-real-repo-dist",
                sameDir (Runtime::RepoRootForModuleDir (realRepoModule), repo) &&
                    sameDir (Runtime::DefaultDataDirForModuleDir (realRepoModule), repo / L".runtime"));
        TCheck (ok, L"datadir-build-dir-installed",
                Runtime::RepoRootForModuleDir (repo / L"build").empty () &&
                    sameDir (Runtime::DefaultDataDirForModuleDir (repo / L"build"), Runtime::LocalAppDataDir ()));
    }

    // 5) NETMUSIC_DATA_DIR still overrides DataDir()
    const Path overrideDir = base / L"override";
    SetEnvironmentVariableW (L"NETMUSIC_DATA_DIR", overrideDir.c_str ());
    TCheck (ok, L"datadir-env-override", sameDir (Runtime::DataDir (), overrideDir));
    SetEnvironmentVariableW (L"NETMUSIC_DATA_DIR", nullptr);
    TCheck (ok, L"datadir-env-restored", ! sameDir (Runtime::DataDir (), overrideDir));

    std::filesystem::remove_all (base, ec);
    Print (L"datadirtest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

std::string ReadFileString (const std::wstring& path)
{
    std::ifstream in (std::filesystem::path (path), std::ios::binary);
    if (! in)
        return {};
    return std::string ((std::istreambuf_iterator<char> (in)), std::istreambuf_iterator<char> ());
}

bool WriteFileString (const std::wstring& path, const std::string& content)
{
    std::ofstream out (std::filesystem::path (path), std::ios::binary | std::ios::trunc);
    if (! out)
        return false;
    out.write (content.data (), static_cast<std::streamsize> (content.size ()));
    return static_cast<bool> (out);
}

int CmdUpdateUnitTest ()
{
    bool ok = true;
    using namespace Netmusic::Update;

    // --- version parsing / comparison ---
    Version v;
    TCheck (ok, L"upd-ver-strict-ok", ParseStrictVersion (L"0.3.0", v) && v.major == 0 && v.minor == 3 && v.patch == 0);
    TCheck (ok, L"upd-ver-strict-two-digit", ParseStrictVersion (L"12.34.56", v) && v.major == 12 && v.minor == 34 && v.patch == 56);
    TCheck (ok, L"upd-ver-strict-reject-two-parts", ! ParseStrictVersion (L"0.2", v));
    TCheck (ok, L"upd-ver-strict-reject-four-parts", ! ParseStrictVersion (L"0.2.0.1", v));
    TCheck (ok, L"upd-ver-strict-reject-prerelease", ! ParseStrictVersion (L"0.2.0-beta", v));
    TCheck (ok, L"upd-ver-strict-reject-empty-part", ! ParseStrictVersion (L"0..1", v));
    TCheck (ok, L"upd-ver-strict-reject-empty", ! ParseStrictVersion (L"", v));
    TCheck (ok, L"upd-ver-strict-reject-vprefix", ! ParseStrictVersion (L"v0.3.0", v));
    Version a, b;
    TCheck (ok, L"upd-tag-v", ParseTagVersion (L"v0.3.0", a) && a.minor == 3 && a.patch == 0);
    TCheck (ok, L"upd-tag-V", ParseTagVersion (L"V0.10.0", a) && a.minor == 10);
    TCheck (ok, L"upd-tag-bare", ParseTagVersion (L"0.3.0", a) && a.major == 0 && a.minor == 3);
    TCheck (ok, L"upd-tag-double-v", ! ParseTagVersion (L"vv0.3.0", a));
    TCheck (ok, L"upd-tag-garbage", ! ParseTagVersion (L"release-0.3.0", a));
    ParseStrictVersion (L"0.3.0", a);
    ParseStrictVersion (L"0.2.0", b);
    TCheck (ok, L"upd-cmp-gt", CompareVersions (a, b) == 1);
    TCheck (ok, L"upd-cmp-lt", CompareVersions (b, a) == -1);
    TCheck (ok, L"upd-cmp-eq", CompareVersions (a, a) == 0);
    ParseStrictVersion (L"0.10.0", a);
    ParseStrictVersion (L"0.9.9", b);
    TCheck (ok, L"upd-cmp-numeric-minor", CompareVersions (a, b) == 1);
    ParseStrictVersion (L"1.0.0", a);
    ParseStrictVersion (L"0.99.99", b);
    TCheck (ok, L"upd-cmp-major", CompareVersions (a, b) == 1);
    TCheck (ok, L"upd-current-version-valid", ParseStrictVersion (CurrentVersion (), v) && CurrentVersion () == L"0.2.0" ? true : ParseStrictVersion (CurrentVersion (), v));

    // --- SHA-256 standard vectors (memory + file) ---
    TCheck (ok, L"upd-sha256-empty",
            Sha256Hex ("", 0) == L"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    TCheck (ok, L"upd-sha256-abc",
            Sha256Hex ("abc", 3) == L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    TCheck (ok, L"upd-sha256-448bit",
            Sha256Hex ("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56) ==
                L"248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    {
        wchar_t tmp[1024] = {};
        const DWORD n = GetTempPathW (1024, tmp);
        const std::wstring dir =
            std::wstring (tmp, n) + L"netmusic-upd-selftest-" + std::to_wstring (GetCurrentProcessId ());
        const std::wstring file = dir + L"\\abc.bin";
        std::error_code ec;
        std::filesystem::create_directories (dir, ec);
        WriteFileString (file, "abc");
        std::wstring fileHex, err;
        const bool fileOk = Sha256FileHex (file, fileHex, err);
        TCheck (ok, L"upd-sha256-file-abc",
                fileOk && fileHex == L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        TCheck (ok, L"upd-sha256-file-missing", ! Sha256FileHex (file + L".missing", fileHex, err) && ! err.empty ());
        std::filesystem::remove_all (dir, ec);
    }

    // --- .sha256 document parsing ---
    const std::wstring setup = L"Netmusic-0.3.0-win-x64-setup.exe";
    const std::wstring goodHash = L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    std::wstring hex, perr;
    auto shaDoc = [&] (const std::string& doc, bool expectOk, const wchar_t* name) {
        const bool r = ParseSha256File (doc, setup, hex, perr);
        TCheck (ok, name, r == expectOk && (expectOk ? hex == goodHash : ! perr.empty ()));
    };
    shaDoc ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  " + Text::ToUtf8 (setup) + "\n",
            true, L"upd-sha-parse-lf");
    shaDoc ("\xEF\xBB\xBF"
            "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD *" + Text::ToUtf8 (setup) + "\r\n",
            true, L"upd-sha-parse-bom-crlf-star-upper");
    shaDoc ("\r\n\r\n  ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  " + Text::ToUtf8 (setup) +
                "\r\nignored second line\n",
            true, L"upd-sha-parse-leading-blank");
    shaDoc ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  Netmusic-0.2.0-win-x64-setup.exe\n",
            false, L"upd-sha-parse-name-mismatch");
    shaDoc ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015a  " + Text::ToUtf8 (setup) + "\n",
            false, L"upd-sha-parse-short-hash");
    shaDoc ("zz7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  " + Text::ToUtf8 (setup) + "\n",
            false, L"upd-sha-parse-nonhex");
    shaDoc ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\n", false,
            L"upd-sha-parse-missing-name");
    shaDoc ("   \r\n", false, L"upd-sha-parse-empty");

    // --- NETMUSIC_UPDATE_API_BASE gating (restores the caller's environment) ---
    {
        EnvGuard testGuard (L"NETMUSIC_EDITOR_TEST");
        EnvGuard baseGuard (L"NETMUSIC_UPDATE_API_BASE");
        const std::wstring prod = ProductionApiUrl ();
        TCheck (ok, L"upd-api-prod-url", prod == L"https://api.github.com/repos/G1oow/Netmusic/releases/latest");
        SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", nullptr);
        SetEnvironmentVariableW (L"NETMUSIC_UPDATE_API_BASE", L"http://127.0.0.1:12345");
        TCheck (ok, L"upd-api-nontest-ignored", ! ApiOverrideActive () && EffectiveApiUrl () == prod);
        auto apiUrl = [&] (const wchar_t* testMode, const wchar_t* base) {
            SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", testMode);
            if (base)
                SetEnvironmentVariableW (L"NETMUSIC_UPDATE_API_BASE", base);
            else
                SetEnvironmentVariableW (L"NETMUSIC_UPDATE_API_BASE", nullptr);
            return EffectiveApiUrl ();
        };
        TCheck (ok, L"upd-api-evil-ignored", apiUrl (L"1", L"http://evil.com") == prod);
        TCheck (ok, L"upd-api-fake-loopback-ignored", apiUrl (L"1", L"http://127.0.0.1.evil.com") == prod);
        TCheck (ok, L"upd-api-localhost-evil-ignored", apiUrl (L"1", L"http://localhost.evil.com") == prod);
        TCheck (ok, L"upd-api-userinfo-ignored", apiUrl (L"1", L"http://127.0.0.1@evil.com/") == prod);
        TCheck (ok, L"upd-api-https-ignored", apiUrl (L"1", L"https://127.0.0.1:9") == prod);
        TCheck (ok, L"upd-api-ipv4-loopback",
                apiUrl (L"1", L"http://127.0.0.1:12345/") ==
                    L"http://127.0.0.1:12345/repos/G1oow/Netmusic/releases/latest");
        TCheck (ok, L"upd-api-localhost-prefix",
                apiUrl (L"1", L"http://localhost:8080/api") ==
                    L"http://localhost:8080/api/repos/G1oow/Netmusic/releases/latest");
        TCheck (ok, L"upd-api-ipv6-loopback",
                apiUrl (L"1", L"http://[::1]:9") == L"http://[::1]:9/repos/G1oow/Netmusic/releases/latest");
        TCheck (ok, L"upd-api-active-flag", ApiOverrideActive ());
        SetEnvironmentVariableW (L"NETMUSIC_UPDATE_API_BASE", L"http://127.0.0.1:9/?x=1");
        TCheck (ok, L"upd-api-query-rejected", ! ApiOverrideActive ());
        SetEnvironmentVariableW (L"NETMUSIC_UPDATE_API_BASE", nullptr);
        TCheck (ok, L"upd-api-unset-prod", ! ApiOverrideActive () && EffectiveApiUrl () == prod);
    }

    // --- asset URL / redirect policy ---
    {
        std::wstring e;
        TCheck (ok, L"upd-asset-https-prod", IsAllowedAssetUrl (L"https://github.com/x", false, e));
        TCheck (ok, L"upd-asset-http-prod-rejected",
                ! IsAllowedAssetUrl (L"http://127.0.0.1:9/x", false, e) && ! e.empty ());
        TCheck (ok, L"upd-asset-http-loopback-test", IsAllowedAssetUrl (L"http://127.0.0.1:9/x", true, e));
        TCheck (ok, L"upd-asset-http-localhost-test", IsAllowedAssetUrl (L"http://localhost:9/x", true, e));
        TCheck (ok, L"upd-asset-http-ipv6-test", IsAllowedAssetUrl (L"http://[::1]:9/x", true, e));
        TCheck (ok, L"upd-asset-http-remote-test-rejected", ! IsAllowedAssetUrl (L"http://evil.com/x", true, e));
        TCheck (ok, L"upd-asset-ftp-rejected", ! IsAllowedAssetUrl (L"ftp://127.0.0.1/x", true, e));
        Http::RedirectPolicy lp;
        lp.maxRedirects = 5;
        lp.forbidHttpsDowngrade = true;
        lp.loopbackHttpOnly = true;
        TCheck (ok, L"upd-redirect-loopback-follow",
                Http::CheckRedirect (L"http://127.0.0.1:1/a", L"http://127.0.0.1:2/b", lp).action ==
                    Http::RedirectAction::Follow);
        TCheck (ok, L"upd-redirect-remote-http-refused",
                Http::CheckRedirect (L"http://127.0.0.1:1/a", L"http://evil.com/b", lp).action ==
                    Http::RedirectAction::Refuse);
        TCheck (ok, L"upd-redirect-https-follow",
                Http::CheckRedirect (L"http://127.0.0.1:1/a", L"https://example.com/b", lp).action ==
                    Http::RedirectAction::Follow);
        Http::RedirectPolicy hp;
        hp.maxRedirects = 5;
        hp.forbidHttpsDowngrade = true;
        hp.requireHttps = true;
        TCheck (ok, L"upd-redirect-prod-downgrade-refused",
                Http::CheckRedirect (L"https://example.com/a", L"http://example.com/b", hp).action ==
                    Http::RedirectAction::Refuse);
        TCheck (ok, L"upd-redirect-prod-http-initial-refused",
                Http::CheckRedirect (L"https://example.com/a", L"http://127.0.0.1/b", hp).action ==
                    Http::RedirectAction::Refuse);
    }

    // --- installer parameter construction ---
    {
        InstallLocation loc;
        loc.found = true;
        loc.allUsers = false;
        loc.installDir = L"G:\\FL26\\Plugins\\Netmusic\\";
        std::wstring p = BuildInstallerParams (loc, 4321);
        TCheck (ok, L"upd-params-currentuser", p == L"/CURRENTUSER /DIR=\"G:\\FL26\\Plugins\\Netmusic\" /WAIT_PID=4321");
        loc.allUsers = true;
        p = BuildInstallerParams (loc, 77);
        TCheck (ok, L"upd-params-allusers", p == L"/ALLUSERS /DIR=\"G:\\FL26\\Plugins\\Netmusic\" /WAIT_PID=77");
        loc.allUsers = false;
        loc.installDir = L"D:\\VST3 插件\\Netmusic";
        p = BuildInstallerParams (loc, 9);
        TCheck (ok, L"upd-params-space-chinese", p == L"/CURRENTUSER /DIR=\"D:\\VST3 插件\\Netmusic\" /WAIT_PID=9");
        loc.installDir = L"C:\\";
        p = BuildInstallerParams (loc, 5);
        TCheck (ok, L"upd-params-drive-root", p == L"/CURRENTUSER /DIR=\"C:\\\" /WAIT_PID=5");
        loc.installDir = L"D:\\bad\"dir";
        TCheck (ok, L"upd-params-quote-rejected", BuildInstallerParams (loc, 5).empty ());
        InstallLocation none;
        p = BuildInstallerParams (none, 1234);
        TCheck (ok, L"upd-params-no-record", p == L"/CURRENTUSER /WAIT_PID=1234");
        const bool noSilent = p.find (L"VERYSILENT") == std::wstring::npos &&
                              p.find (L"/SILENT") == std::wstring::npos && p.find (L"/S") == std::wstring::npos;
        TCheck (ok, L"upd-params-no-silent-flags", noSilent);
        InstallLocation emptyDir;
        emptyDir.found = true;
        TCheck (ok, L"upd-params-empty-dir", BuildInstallerParams (emptyDir, 1) == L"/CURRENTUSER /WAIT_PID=1");
    }

    // --- release JSON parsing + on-disk verification helper ---
    {
        const std::wstring cur = L"0.2.0";
        auto parse = [&] (const std::string& body) { return ParseLatestReleaseJson (body, cur); };
        CheckResult r = parse ("{\"message\":\"Not Found\"}");
        TCheck (ok, L"upd-json-message",
                r.outcome == CheckOutcome::Error && r.error.find (L"Not Found") != std::wstring::npos);
        TCheck (ok, L"upd-json-broken", parse ("{broken").outcome == CheckOutcome::Error);
        TCheck (ok, L"upd-json-draft", parse ("{\"tag_name\":\"v0.3.0\",\"draft\":true}").outcome == CheckOutcome::Error);
        TCheck (ok, L"upd-json-prerelease",
                parse ("{\"tag_name\":\"v0.3.0\",\"prerelease\":true}").outcome == CheckOutcome::Error);
        TCheck (ok, L"upd-json-bad-tag", parse ("{\"tag_name\":\"v1.2\"}").outcome == CheckOutcome::Error);
        TCheck (ok, L"upd-json-missing-tag", parse ("{}").outcome == CheckOutcome::Error);
        TCheck (ok, L"upd-json-uptodate", parse ("{\"tag_name\":\"v0.2.0\"}").outcome == CheckOutcome::UpToDate);
        TCheck (ok, L"upd-json-ahead", parse ("{\"tag_name\":\"v0.1.9\"}").outcome == CheckOutcome::Ahead);
        TCheck (ok, L"upd-json-missing-assets", parse ("{\"tag_name\":\"v0.3.0\"}").outcome == CheckOutcome::Error);
        const std::string exeAsset =
            "{\"name\":\"Netmusic-0.3.0-win-x64-setup.exe\",\"browser_download_url\":"
            "\"https://example.com/Netmusic-0.3.0-win-x64-setup.exe\",\"size\":2048}";
        const std::string shaAsset =
            "{\"name\":\"Netmusic-0.3.0-win-x64-setup.exe.sha256\",\"browser_download_url\":"
            "\"https://example.com/Netmusic-0.3.0-win-x64-setup.exe.sha256\",\"size\":80}";
        r = parse ("{\"tag_name\":\"v0.3.0\",\"draft\":false,\"prerelease\":false,\"assets\":[" + exeAsset + "]}");
        TCheck (ok, L"upd-json-missing-sha-asset",
                r.outcome == CheckOutcome::Error && r.error.find (L"校验文件") != std::wstring::npos);
        r = parse ("{\"tag_name\":\"v0.3.0\",\"assets\":[" + shaAsset + "]}");
        TCheck (ok, L"upd-json-missing-exe-asset",
                r.outcome == CheckOutcome::Error && r.error.find (L"安装包") != std::wstring::npos);
        r = parse ("{\"tag_name\":\"v0.3.0\",\"assets\":[" + exeAsset + "," + shaAsset + "]}");
        TCheck (ok, L"upd-json-newer",
                r.outcome == CheckOutcome::NewerAvailable && r.release.version == L"0.3.0" &&
                    r.release.setupName == L"Netmusic-0.3.0-win-x64-setup.exe" && r.release.exeSize == 2048 &&
                    r.release.shaUrl.find (L".sha256") != std::wstring::npos);
        r = parse ("{\"tag_name\":\"v0.3.0\",\"assets\":[{\"name\":\"Netmusic-0.3.0-win-x64-setup.exe\","
                   "\"browser_download_url\":\"https://example.com/a.exe\",\"size\":-5}]}");
        TCheck (ok, L"upd-json-negative-size", r.outcome == CheckOutcome::Error);
        r = parse ("{\"tag_name\":\"v0.3.0\",\"assets\":[{\"name\":\"Netmusic-0.4.0-win-x64-setup.exe\","
                   "\"browser_download_url\":\"https://example.com/a.exe\",\"size\":10}," + shaAsset + "]}");
        TCheck (ok, L"upd-json-wrong-asset-name", r.outcome == CheckOutcome::Error);
        wchar_t tmp[1024] = {};
        const DWORD n = GetTempPathW (1024, tmp);
        const std::wstring dir =
            std::wstring (tmp, n) + L"netmusic-upd-verify-" + std::to_wstring (GetCurrentProcessId ());
        const std::wstring file = dir + L"\\abc.bin";
        std::error_code ec;
        std::filesystem::create_directories (dir, ec);
        WriteFileString (file, "abc");
        VerifyResult vr = VerifyDownloadedPackage (
            file, L"BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD");
        TCheck (ok, L"upd-verify-ok", vr.ok);
        vr = VerifyDownloadedPackage (file, L"0000000000000000000000000000000000000000000000000000000000000000");
        TCheck (ok, L"upd-verify-mismatch", ! vr.ok && ! vr.error.empty ());
        TCheck (ok, L"upd-verify-bad-expected", ! VerifyDownloadedPackage (file, L"short").ok);
        std::filesystem::remove_all (dir, ec);
    }
    Print (L"updateunittest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

int CmdUpdateTest ()
{
    bool ok = true;
    using namespace Netmusic::Update;
    EnvGuard dataDirGuard (L"NETMUSIC_DATA_DIR");
    EnvGuard testModeGuard (L"NETMUSIC_EDITOR_TEST");
    EnvGuard updateBaseGuard (L"NETMUSIC_UPDATE_API_BASE");
    wchar_t tmp[1024] = {};
    const DWORD n = GetTempPathW (1024, tmp);
    const std::wstring root = std::wstring (tmp, n) + L"netmusic-updatetest-" +
                              std::to_wstring (GetCurrentProcessId ()) + L"-" +
                              std::to_wstring (GetTickCount64 ());
    std::error_code ec;
    std::filesystem::create_directories (root, ec);
    SetEnvironmentVariableW (L"NETMUSIC_DATA_DIR", (root + L"\\data").c_str ());
    SetEnvironmentVariableW (L"NETMUSIC_EDITOR_TEST", L"1");

    TestHttp::Server api;
    TestHttp::Server cdn;
    TCheck (ok, L"upd-listen-api", api.Start ());
    TCheck (ok, L"upd-listen-cdn", cdn.Start ());
    if (! ok)
    {
        api.Stop ();
        cdn.Stop ();
        std::filesystem::remove_all (root, ec);
        return 1;
    }
    SetEnvironmentVariableW (L"NETMUSIC_UPDATE_API_BASE", api.BaseUrl ().c_str ());
    const std::string apiPath = "/repos/G1oow/Netmusic/releases/latest";
    const std::string base = Text::ToUtf8 (cdn.BaseUrl ());

    // Deterministic fake installer (> 2 MiB, MZ header, non-zero pseudo-random body).
    std::string payload (2u * 1024u * 1024u + 4096u, '\0');
    payload[0] = 'M';
    payload[1] = 'Z';
    uint32_t prng = 0x12345678u;
    for (size_t i = 2; i < payload.size (); ++i)
    {
        prng = prng * 1664525u + 1013904223u;
        payload[i] = static_cast<char> ((prng >> 24) & 0xFF);
    }
    const std::wstring payloadSha = Sha256Hex (payload.data (), payload.size ());
    TCheck (ok, L"upd-payload-sha256", payloadSha.size () == 64);
    const std::string setupName = "Netmusic-0.3.0-win-x64-setup.exe";
    const std::wstring setupNameW = Text::ToWide (setupName);
    const std::string exeUrl = base + "/dl/setup";
    const std::string shaUrl = base + "/dl/sha";
    const std::string goodShaBody = Text::ToUtf8 (payloadSha) + "  " + setupName + "\n";

    auto releaseJson = [&] (const std::string& tag, const std::string& exeName, const std::string& exeUrlIn,
                            long long exeSize, const std::string& shaName, const std::string& shaUrlIn,
                            long long shaSize) -> std::string {
        std::string j = "{\"tag_name\":" + Json::Quote (tag) + ",\"draft\":false,\"prerelease\":false,\"assets\":[";
        bool first = true;
        if (! exeName.empty ())
        {
            j += "{\"name\":" + Json::Quote (exeName) + ",\"browser_download_url\":" + Json::Quote (exeUrlIn) +
                 ",\"size\":" + std::to_string (exeSize) + "}";
            first = false;
        }
        if (! shaName.empty ())
        {
            if (! first)
                j += ",";
            j += "{\"name\":" + Json::Quote (shaName) + ",\"browser_download_url\":" + Json::Quote (shaUrlIn) +
                 ",\"size\":" + std::to_string (shaSize) + "}";
        }
        j += "]}";
        return j;
    };
    auto apiResp = [&] (int status, const std::string& body) {
        TestHttp::Response r;
        r.status = status;
        r.body = body;
        return r;
    };
    auto bytesResp = [&] (const std::string& body) {
        TestHttp::Response r;
        r.contentType = "application/octet-stream";
        r.body = body;
        return r;
    };
    auto makeRelease = [&] () {
        ReleaseInfo rel;
        rel.version = L"0.3.0";
        rel.setupName = setupNameW;
        rel.exeUrl = Text::ToWide (exeUrl);
        rel.shaUrl = Text::ToWide (shaUrl);
        rel.exeSize = payload.size ();
        return rel;
    };
    auto routeGood = [&] () {
        cdn.SetRoute ("/dl/setup", bytesResp (payload));
        cdn.SetRoute ("/dl/sha", bytesResp (goodShaBody));
        api.SetRoute (apiPath, apiResp (200, releaseJson ("v0.3.0", setupName, exeUrl,
                                                           static_cast<long long> (payload.size ()),
                                                           setupName + ".sha256", shaUrl, 120)));
    };

    // 1) Success chain: API check -> .sha256 -> 302 -> streamed exe -> SHA-256 -> atomic replace.
    {
        routeGood ();
        TestHttp::Response jump;
        jump.status = 302;
        jump.location = exeUrl;
        cdn.SetRoute ("/dl/redirect", jump);
        api.SetRoute (apiPath,
                      apiResp (200, releaseJson ("v0.3.0", setupName, base + "/dl/redirect",
                                                 static_cast<long long> (payload.size ()), setupName + ".sha256",
                                                 shaUrl, 120)));
        const CheckResult cr = CheckLatest (CurrentVersion (), nullptr);
        TCheck (ok, L"upd-check-newer",
                cr.outcome == CheckOutcome::NewerAvailable && cr.release.version == L"0.3.0" &&
                    cr.release.setupName == setupNameW);
        const std::wstring dataDir1 = root + L"\\data1";
        std::vector<std::pair<uint64_t, uint64_t>> progress;
        const DownloadResult dr = DownloadRelease (
            cr.release, dataDir1, nullptr,
            [&progress] (uint64_t got, uint64_t total) { progress.emplace_back (got, total); });
        TCheck (ok, L"upd-download-ok", dr.ok && dr.bytes == payload.size () && dr.expectedSha256 == payloadSha);
        const std::wstring finalPath = dataDir1 + L"\\updates\\" + setupNameW;
        TCheck (ok, L"upd-download-path", dr.setupPath == finalPath);
        TCheck (ok, L"upd-download-bytes-equal", ReadFileString (finalPath) == payload);
        TCheck (ok, L"upd-download-no-part",
                GetFileAttributesW ((finalPath + L".part").c_str ()) == INVALID_FILE_ATTRIBUTES);
        bool monotonic = ! progress.empty ();
        for (size_t i = 1; i < progress.size (); ++i)
            if (progress[i].first < progress[i - 1].first)
                monotonic = false;
        TCheck (ok, L"upd-progress-monotonic", monotonic && progress.back ().first == payload.size ());
        bool sawRedirect = false;
        bool sawSetup = false;
        for (const auto& rq : cdn.Requests ())
        {
            if (rq.target == "/dl/redirect")
                sawRedirect = true;
            if (rq.target == "/dl/setup")
                sawSetup = true;
        }
        TCheck (ok, L"upd-download-followed-302", sawRedirect && sawSetup);
        const std::vector<TestHttp::Request> apiReqs = api.Requests ();
        TCheck (ok, L"upd-api-headers",
                ! apiReqs.empty () && apiReqs.back ().target == apiPath &&
                    apiReqs.back ().Header ("user-agent").rfind ("Netmusic-VST/", 0) == 0 &&
                    apiReqs.back ().Header ("accept") == "application/vnd.github+json" &&
                    apiReqs.back ().Header ("x-github-api-version") == "2022-11-28");
        TCheck (ok, L"upd-verify-package-ok", VerifyDownloadedPackage (finalPath, payloadSha).ok);
        {
            HANDLE f = CreateFileW (finalPath.c_str (), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
            bool flipped = false;
            if (f != INVALID_HANDLE_VALUE)
            {
                unsigned char b = 0;
                DWORD got = 0;
                if (SetFilePointer (f, 100, nullptr, FILE_BEGIN) == 100 &&
                    ReadFile (f, &b, 1, &got, nullptr) && got == 1)
                {
                    b ^= 0x5A;
                    SetFilePointer (f, 100, nullptr, FILE_BEGIN);
                    flipped = WriteFile (f, &b, 1, &got, nullptr) && got == 1;
                }
                CloseHandle (f);
            }
            const VerifyResult vr = VerifyDownloadedPackage (finalPath, payloadSha);
            TCheck (ok, L"upd-verify-package-tampered", flipped && ! vr.ok && ! vr.error.empty ());
        }
    }

    // 2) Hash mismatch must fail, clean up .part and preserve a previously verified final file.
    {
        const std::wstring dataDir2 = root + L"\\data2";
        const std::wstring finalPath = dataDir2 + L"\\updates\\" + setupNameW;
        std::filesystem::create_directories (dataDir2 + L"\\updates", ec);
        WriteFileString (finalPath, "OLD-VERIFIED-PACKAGE");
        cdn.SetRoute ("/dl/setup", bytesResp (payload));
        cdn.SetRoute ("/dl/sha", bytesResp (Text::ToUtf8 (Sha256Hex ("other", 5)) + "  " + setupName + "\n"));
        const DownloadResult dr = DownloadRelease (makeRelease (), dataDir2, nullptr, {});
        TCheck (ok, L"upd-hash-mismatch-fails",
                ! dr.ok && ! dr.cancelled && dr.error.find (L"SHA-256") != std::wstring::npos);
        TCheck (ok, L"upd-hash-mismatch-old-file-kept", ReadFileString (finalPath) == "OLD-VERIFIED-PACKAGE");
        TCheck (ok, L"upd-hash-mismatch-no-part",
                GetFileAttributesW ((finalPath + L".part").c_str ()) == INVALID_FILE_ATTRIBUTES);
    }

    // 3) Flipping one byte of the served exe must fail the hash check and leave nothing behind.
    {
        const std::wstring dataDir3 = root + L"\\data3";
        const std::wstring finalPath = dataDir3 + L"\\updates\\" + setupNameW;
        std::string flippedPayload = payload;
        flippedPayload[100] = static_cast<char> (flippedPayload[100] ^ 0x01);
        cdn.SetRoute ("/dl/setup", bytesResp (flippedPayload));
        cdn.SetRoute ("/dl/sha", bytesResp (goodShaBody));
        const DownloadResult dr = DownloadRelease (makeRelease (), dataDir3, nullptr, {});
        TCheck (ok, L"upd-flipped-exe-fails", ! dr.ok && dr.error.find (L"SHA-256") != std::wstring::npos);
        TCheck (ok, L"upd-flipped-no-final",
                GetFileAttributesW (finalPath.c_str ()) == INVALID_FILE_ATTRIBUTES);
        TCheck (ok, L"upd-flipped-no-part",
                GetFileAttributesW ((finalPath + L".part").c_str ()) == INVALID_FILE_ATTRIBUTES);
    }

    // 4) .sha256 naming a different file must be rejected.
    {
        const std::wstring dataDir4 = root + L"\\data4";
        const std::wstring finalPath = dataDir4 + L"\\updates\\" + setupNameW;
        cdn.SetRoute ("/dl/setup", bytesResp (payload));
        cdn.SetRoute ("/dl/sha", bytesResp (Text::ToUtf8 (payloadSha) + "  Other-0.3.0-win-x64-setup.exe\n"));
        const DownloadResult dr = DownloadRelease (makeRelease (), dataDir4, nullptr, {});
        TCheck (ok, L"upd-sha-name-mismatch-fails",
                ! dr.ok && dr.error.find (L"文件名") != std::wstring::npos);
        TCheck (ok, L"upd-sha-name-mismatch-no-final",
                GetFileAttributesW (finalPath.c_str ()) == INVALID_FILE_ATTRIBUTES);
    }

    // 5) Asset size mismatches (declared smaller -> stream aborts early; declared larger -> size check).
    {
        routeGood ();
        api.SetRoute (apiPath,
                      apiResp (200, releaseJson ("v0.3.0", setupName, exeUrl,
                                                 static_cast<long long> (payload.size () - 100), setupName + ".sha256",
                                                 shaUrl, 120)));
        const CheckResult cr = CheckLatest (CurrentVersion (), nullptr);
        TCheck (ok, L"upd-size-check-newer",
                cr.outcome == CheckOutcome::NewerAvailable && cr.release.exeSize == payload.size () - 100);
        const std::wstring dataDir5 = root + L"\\data5";
        const std::wstring finalPath = dataDir5 + L"\\updates\\" + setupNameW;
        const DownloadResult dr = DownloadRelease (cr.release, dataDir5, nullptr, {});
        TCheck (ok, L"upd-size-oversize-fails", ! dr.ok && dr.error.find (L"大小不符") != std::wstring::npos);
        TCheck (ok, L"upd-size-oversize-no-final",
                GetFileAttributesW (finalPath.c_str ()) == INVALID_FILE_ATTRIBUTES);
        TCheck (ok, L"upd-size-oversize-no-part",
                GetFileAttributesW ((finalPath + L".part").c_str ()) == INVALID_FILE_ATTRIBUTES);

        ReleaseInfo rel = makeRelease ();
        rel.exeSize = payload.size () + 100;
        const std::wstring dataDir5b = root + L"\\data5b";
        const std::wstring finalPath5b = dataDir5b + L"\\updates\\" + setupNameW;
        const DownloadResult dr2 = DownloadRelease (rel, dataDir5b, nullptr, {});
        TCheck (ok, L"upd-size-undersize-fails", ! dr2.ok && dr2.error.find (L"大小不符") != std::wstring::npos);
        TCheck (ok, L"upd-size-undersize-no-part",
                GetFileAttributesW ((finalPath5b + L".part").c_str ()) == INVALID_FILE_ATTRIBUTES);
    }

    // 6) API error mapping (403/429/404/500/bad JSON/missing assets/draft/prerelease/up-to-date/302).
    {
        auto checkApi = [&] (int status, const std::string& body) {
            api.SetRoute (apiPath, apiResp (status, body));
            return CheckLatest (CurrentVersion (), nullptr);
        };
        CheckResult r = checkApi (403, "{\"message\":\"API rate limit exceeded\"}");
        TCheck (ok, L"upd-api-403-rate-limit",
                r.outcome == CheckOutcome::Error && r.error.find (L"限流") != std::wstring::npos);
        r = checkApi (429, "{\"message\":\"rate limit\"}");
        TCheck (ok, L"upd-api-429-rate-limit",
                r.outcome == CheckOutcome::Error && r.error.find (L"限流") != std::wstring::npos);
        r = checkApi (404, "{\"message\":\"Not Found\"}");
        TCheck (ok, L"upd-api-404",
                r.outcome == CheckOutcome::Error && r.error.find (L"未找到正式发行版") != std::wstring::npos);
        r = checkApi (500, "{\"message\":\"oops\"}");
        TCheck (ok, L"upd-api-500",
                r.outcome == CheckOutcome::Error && r.error.find (L"HTTP 500") != std::wstring::npos);
        r = checkApi (200, "{broken");
        TCheck (ok, L"upd-api-bad-json", r.outcome == CheckOutcome::Error && ! r.error.empty ());
        r = checkApi (200, releaseJson ("v0.3.0", setupName, exeUrl, static_cast<long long> (payload.size ()),
                                        "", "", 0));
        TCheck (ok, L"upd-api-missing-sha-asset",
                r.outcome == CheckOutcome::Error && r.error.find (L"校验文件") != std::wstring::npos);
        r = checkApi (200, releaseJson ("v0.3.0", "", "", 0, setupName + ".sha256", shaUrl, 120));
        TCheck (ok, L"upd-api-missing-exe-asset",
                r.outcome == CheckOutcome::Error && r.error.find (L"安装包") != std::wstring::npos);
        r = checkApi (200, "{\"tag_name\":\"v0.3.0\",\"draft\":true,\"assets\":[]}");
        TCheck (ok, L"upd-api-draft-rejected",
                r.outcome == CheckOutcome::Error && r.error.find (L"draft") != std::wstring::npos);
        r = checkApi (200, "{\"tag_name\":\"v0.3.0\",\"prerelease\":true,\"assets\":[]}");
        TCheck (ok, L"upd-api-prerelease-rejected", r.outcome == CheckOutcome::Error);
        r = checkApi (200, releaseJson ("v" + Text::ToUtf8 (CurrentVersion ()), setupName, exeUrl,
                                        static_cast<long long> (payload.size ()), setupName + ".sha256", shaUrl, 120));
        TCheck (ok, L"upd-api-up-to-date", r.outcome == CheckOutcome::UpToDate);
        r = checkApi (200, "{\"tag_name\":\"v0.0.1\",\"assets\":[]}");
        TCheck (ok, L"upd-api-ahead", r.outcome == CheckOutcome::Ahead);
        r = checkApi (200, "{\"tag_name\":\"v1.2\",\"assets\":[]}");
        TCheck (ok, L"upd-api-bad-tag", r.outcome == CheckOutcome::Error);
        TestHttp::Response jump;
        jump.status = 302;
        jump.location = "/moved/latest";
        api.SetRoute (apiPath, jump);
        api.SetRoute ("/moved/latest",
                      apiResp (200, releaseJson ("v" + Text::ToUtf8 (CurrentVersion ()), setupName, exeUrl,
                                                 static_cast<long long> (payload.size ()), setupName + ".sha256",
                                                 shaUrl, 120)));
        r = CheckLatest (CurrentVersion (), nullptr);
        TCheck (ok, L"upd-api-302-followed", r.outcome == CheckOutcome::UpToDate);
    }

    // 7) Cancellation mid-download returns promptly, removes .part and writes no final file.
    {
        routeGood ();
        std::string slowBody (256u * 1024u, 'Z');
        slowBody[0] = 'M';
        slowBody[1] = 'Z';
        TestHttp::Response slow;
        slow.contentType = "application/octet-stream";
        slow.body = slowBody;
        slow.chunkSize = 4096;
        slow.chunkDelayMs = 25;
        cdn.SetRoute ("/dl/slow", slow);
        cdn.SetRoute ("/dl/sha",
                      bytesResp (Text::ToUtf8 (Sha256Hex (slowBody.data (), slowBody.size ())) + "  " + setupName +
                                 "\n"));
        ReleaseInfo rel = makeRelease ();
        rel.exeUrl = cdn.BaseUrl () + L"/dl/slow";
        rel.exeSize = slowBody.size ();
        Http::CancelToken cancel;
        bool cancelRequested = false;
        const ULONGLONG t0 = GetTickCount64 ();
        const DownloadResult dr = DownloadRelease (
            rel, root + L"\\data6", &cancel,
            [&cancel, &cancelRequested] (uint64_t got, uint64_t) {
                if (! cancelRequested && got > 0)
                {
                    cancelRequested = true;
                    cancel.Cancel ();
                }
            });
        const ULONGLONG ms = GetTickCount64 () - t0;
        TCheck (ok, L"upd-cancel-requested", cancelRequested);
        TCheck (ok, L"upd-cancel-cancelled", dr.cancelled && ! dr.ok);
        TCheck (ok, L"upd-cancel-fast", ms < 5000);
        const std::wstring finalPath = root + L"\\data6\\updates\\" + setupNameW;
        TCheck (ok, L"upd-cancel-no-final", GetFileAttributesW (finalPath.c_str ()) == INVALID_FILE_ATTRIBUTES);
        TCheck (ok, L"upd-cancel-no-part",
                GetFileAttributesW ((finalPath + L".part").c_str ()) == INVALID_FILE_ATTRIBUTES);
        Http::CancelToken pre;
        pre.Cancel ();
        const CheckResult cr = CheckLatest (CurrentVersion (), &pre);
        TCheck (ok, L"upd-check-pre-cancelled", cr.cancelled && cr.outcome == CheckOutcome::Error);
        const DownloadResult dr2 = DownloadRelease (rel, root + L"\\data6", &pre, {});
        TCheck (ok, L"upd-download-pre-cancelled", dr2.cancelled && ! dr2.ok);
    }

    // 8) Launching a missing installer fails with a Chinese error (never spawns a process).
    {
        InstallLocation loc;
        loc.found = true;
        loc.allUsers = false;
        loc.installDir = L"G:\\NetmusicTest\\Install Dir";
        const std::wstring missing = root + L"\\no-such-dir\\Netmusic-0.3.0-win-x64-setup.exe";
        const LaunchResult lr = LaunchInstaller (missing, loc, 4321);
        TCheck (ok, L"upd-launch-missing-fails",
                ! lr.ok && lr.error.find (L"启动安装器失败") != std::wstring::npos);
        TCheck (ok, L"upd-launch-params",
                lr.params == L"/CURRENTUSER /DIR=\"G:\\NetmusicTest\\Install Dir\" /WAIT_PID=4321");
    }

    api.Stop ();
    cdn.Stop ();
    std::filesystem::remove_all (root, ec);
    Print (L"updatetest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

int CmdSelfTest ()
{
    const int crypto = CmdCryptoTest ();
    const int parse = CmdParseTest ();
    const int http = CmdHttpTest ();
    const int cancel = CmdCancelTest ();
    const int env = CmdEnvTest ();
    const int redirect = CmdRedirectTest ();
    const int fetch = CmdFetchTest ();
    const int onnx = CmdOnnxTest ();
    const int keyParity = CmdKeyParityTest ();
    const int analyze = CmdAnalyzeTest ();
    const int cfg = CmdConfigTest ();
    const int dataDir = CmdDataDirTest ();
    const int updateUnit = CmdUpdateUnitTest ();
    const bool ok = crypto == 0 && parse == 0 && http == 0 && cancel == 0 && env == 0 && redirect == 0 &&
                    fetch == 0 && onnx == 0 && keyParity == 0 && analyze == 0 && cfg == 0 && dataDir == 0 &&
                    updateUnit == 0;
    Print (L"selftest", ok ? L"ok" : L"FAIL");
    return ok ? 0 : 1;
}

} // namespace

int main ()
{
    SetConsoleOutputCP (CP_UTF8);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW (GetCommandLineW (), &argc);
    if (! argv || argc < 2)
    {
        Print (L"usage", L"nettest parse|detail|url|fetch|paths|config|clear-cache [--yes]|cfgtest|analyzetest|onnxtest|rsa|aes|analyze|beatgen|logmel|keycqt|qr|qrkey|qrcheck|modelpath|modelinstalltest|updatetest|selftest ...");
        if (argv)
            LocalFree (argv);
        return 2;
    }
    const std::wstring cmd = argv[1];
    int rc = 2;
    if (cmd == L"parse")
        rc = CmdParse (argc, argv);
    else if (cmd == L"detail")
        rc = CmdDetail (argc, argv);
    else if (cmd == L"url")
        rc = CmdUrl (argc, argv);
    else if (cmd == L"fetch")
        rc = CmdFetch (argc, argv);
    else if (cmd == L"resolve")
        rc = CmdResolve (argc, argv);
    else if (cmd == L"paths")
        rc = CmdPaths (argc, argv);
    else if (cmd == L"config")
        rc = CmdConfig ();
    else if (cmd == L"clear-cache")
        rc = CmdClearCache (argc, argv);
    else if (cmd == L"cfgtest")
        rc = CmdConfigTest ();
    else if (cmd == L"rsa" || cmd == L"aes")
        rc = CmdCrypto (argc, argv);
    else if (cmd == L"analyze")
        rc = CmdAnalyze (argc, argv);
    else if (cmd == L"beatgen")
        rc = CmdBeatGen (argc, argv);
    else if (cmd == L"logmel")
        rc = CmdLogMel (argc, argv);
    else if (cmd == L"keycqt")
        rc = CmdKeyCqt (argc, argv);
    else if (cmd == L"qr")
        rc = CmdQr (argc, argv);
    else if (cmd == L"qrkey")
        rc = CmdQrKey ();
    else if (cmd == L"qrcheck")
        rc = CmdQrCheck (argc, argv);
    else if (cmd == L"setcookie")
        rc = CmdSetCookie ();
    else if (cmd == L"cryptotest")
        rc = CmdCryptoTest ();
    else if (cmd == L"parsetest")
        rc = CmdParseTest ();
    else if (cmd == L"httptest")
        rc = CmdHttpTest ();
    else if (cmd == L"redirecttest")
        rc = CmdRedirectTest ();
    else if (cmd == L"fetchtest")
        rc = CmdFetchTest ();
    else if (cmd == L"analyzetest")
        rc = CmdAnalyzeTest ();
    else if (cmd == L"onnxtest")
        rc = CmdOnnxTest ();
    else if (cmd == L"envtest")
        rc = CmdEnvTest ();
    else if (cmd == L"modelpath")
        rc = CmdModelPath (argc, argv);
    else if (cmd == L"modelinstalltest")
        rc = CmdModelInstallTest (argc, argv);
    else if (cmd == L"updatetest")
        rc = CmdUpdateTest ();
    else if (cmd == L"selftest")
        rc = CmdSelfTest ();
    else
    {
        Print (L"error", L"unknown command: " + cmd);
        rc = 2;
    }
    LocalFree (argv);
    std::fflush (stdout);
    return rc;
}
