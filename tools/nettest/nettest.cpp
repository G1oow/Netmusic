// Console test harness for the Netease backend: build\nettest.exe <command> [args...]
#include "analysis.h"
#include "audio.h"
#include "beatmodel.h"

#include "fetch.h"
#include "http.h"
#include "netease.h"
#include "qrcode.h"
#include "runtime.h"
#include "text.h"
#include "weapi.h"
#include "../testwav/testwav.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <cwchar>
#include <string>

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
int CmdPaths ()
{
    Print (L"moduleDir", Runtime::ModuleDir ().wstring ());
    Print (L"repoRoot", Runtime::RepoRoot ().wstring ());
    Print (L"fallback", Runtime::IsFallback () ? L"true" : L"false");
    Print (L"dataDir", Runtime::DataDir ().wstring ());
    Print (L"cacheDir", Runtime::CacheDir ().wstring ());
    Print (L"configPath", Runtime::ConfigPath ().wstring ());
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
    if (! test.Save (&err))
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
    original.Save ();
    return ok ? 0 : 1;
}

int CmdClearCache ()
{
    const int removed = Runtime::ClearCache ();
    Print (L"removedFiles", std::to_wstring (removed));
    std::error_code ec;
    Print (L"cacheDirExists", std::filesystem::exists (Runtime::CacheDir (), ec) ? L"true" : L"false");
    Print (L"configStillExists", std::filesystem::exists (Runtime::ConfigPath (), ec) ? L"true" : L"false");
    return 0;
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

} // namespace

int main ()
{
    SetConsoleOutputCP (CP_UTF8);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW (GetCommandLineW (), &argc);
    if (! argv || argc < 2)
    {
        Print (L"usage", L"nettest parse|detail|url|fetch|paths|config|clear-cache|rsa|aes|analyze|beatgen|qr|qrkey|qrcheck ...");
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
        rc = CmdPaths ();
    else if (cmd == L"config")
        rc = CmdConfig ();
    else if (cmd == L"clear-cache")
        rc = CmdClearCache ();
    else if (cmd == L"rsa" || cmd == L"aes")
        rc = CmdCrypto (argc, argv);
    else if (cmd == L"analyze")
        rc = CmdAnalyze (argc, argv);
    else if (cmd == L"beatgen")
        rc = CmdBeatGen (argc, argv);
    else if (cmd == L"logmel")
        rc = CmdLogMel (argc, argv);
    else if (cmd == L"qr")
        rc = CmdQr (argc, argv);
    else if (cmd == L"qrkey")
        rc = CmdQrKey ();
    else if (cmd == L"qrcheck")
        rc = CmdQrCheck (argc, argv);
    else if (cmd == L"setcookie")
        rc = CmdSetCookie ();
    else
    {
        Print (L"error", L"unknown command: " + cmd);
        rc = 2;
    }
    LocalFree (argv);
    std::fflush (stdout);
    return rc;
}
