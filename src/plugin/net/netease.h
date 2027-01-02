// Netease Cloud Music API: share-link parsing, track detail and playable URL lookup.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "http.h"
#include "runtime.h"

namespace Netmusic::Netease {

struct Track
{
    int64_t id = 0;
    std::wstring title;
    std::vector<std::wstring> artists;
    std::wstring album;
    std::wstring coverUrl;
    int64_t durationMs = 0;
    int64_t fee = 0;

    std::wstring ArtistsText () const; // "Artist A & Artist B"
};

struct UrlInfo
{
    bool hasUrl = false;
    std::wstring url;
    int br = 0;
    std::wstring type; // "flac" / "mp3"
    int64_t size = 0;
    std::wstring md5;
    int code = 0;              // item-level code (e.g. -110 when only a VIP account may play it)
    bool freeTrial = false;    // non-empty freeTrialInfo: only a preview clip is authorized
    int rootCode = 200;        // root-level business code (e.g. -462 risk control)
    std::wstring message;      // server message of a business-level rejection (readable, may be empty)
};

// Short, secret-free diagnostics for a failed API call (written to the fetch failure log).
struct ApiDiagnostic
{
    std::wstring category; // cancel | http | timeout | network | api | empty
    std::wstring detail;   // e.g. "stage=detail,http=404", "winerror=12002", "stage=url"
};

struct ParseResult
{
    bool ok = false;
    int64_t songId = 0;
    std::wstring error;
    std::wstring reason; // short secret-free code: empty | no-link | foreign | not-song | bad-id | short-link | short-link-target | cancel
};

// Extracts a single-song id from a share text / URL / short link (follows 163cn.tv redirects).
ParseResult ParseShareText (const std::wstring& text, const Http::CancelToken* cancel = nullptr);

// Parses a single-song URL: whitelisted song host (music.163.com and dot-boundary subdomains),
// /song, /m/song or #/song route and a whole positive int64 id. Used for direct links and for
// re-validating the final target of a short link.
bool ParseSongUrl (const std::wstring& url, int64_t& songId);

// Returns the https request URL for a whitelisted short link (163cn.tv / url.163.com and their
// dot-boundary subdomains); empty when the URL is not a short link. An http:// short link is
// upgraded to https:// so the request never travels in plaintext.
std::wstring ShortLinkRequestUrl (const std::wstring& url);

std::wstring ApiHeaders (const Config& config);

// Effective API base. DEFAULT is https://music.163.com. The NETMUSIC_API_BASE override is
// honored only while the test-mode gate NETMUSIC_EDITOR_TEST=1 is set and it points to a
// local loopback http:// host; production always ignores the variable.
std::wstring ApiBaseUrl ();

bool FetchTrack (int64_t songId, const Config& config, Track& out, std::wstring& error,
                 const Http::CancelToken* cancel = nullptr, ApiDiagnostic* diag = nullptr);
bool FetchUrl (int64_t songId, const Config& config, int br, UrlInfo& out, std::wstring& error,
               const Http::CancelToken* cancel = nullptr, ApiDiagnostic* diag = nullptr);

// Human-readable text for a player/url business-level rejection code: -462 becomes a
// risk-control explanation with a retry hint; other codes include the code and pass the server
// message through unchanged.
std::wstring ApiErrorText (int code, const std::wstring& serverMessage);

// --- QR login (legacy plaintext /api/login/qrcode/*) -------------------------
// The QR endpoints must use the unencrypted legacy channel with the old desktop identity
// cookie "os=pc; appver=2.9.7": the weapi channel (empty csrf_token) triggers risk control
// code 8821 at the 802 -> 803 confirmation step (observed in the wild).
struct QrKey
{
    bool ok = false;
    bool cancelled = false;
    std::wstring key;
    int code = 0;
    std::wstring error;
};

enum class QrStatus
{
    Waiting,   // 801: QR shown, waiting for a phone scan
    Scanned,   // 802: scanned, confirm on the phone
    Confirmed, // 803: confirmed; cookie captured from the Set-Cookie response header
    Expired,   // 800: QR unknown or expired
    Error,
};

struct QrCheck
{
    QrStatus status = QrStatus::Error;
    bool cancelled = false;
    int code = 0;
    std::wstring message;  // server message, or a human-readable error
    std::wstring nickname; // present on 802/803 when the server includes it
    std::wstring cookie;   // normalised "MUSIC_U=...; __csrf=..." on Confirmed, else empty
};

// Requests a fresh QR login key (the QR image encodes QrLoginUrl(key)).
QrKey FetchQrKey (const Http::CancelToken* cancel = nullptr);

// One poll of the QR login state for a key obtained from FetchQrKey().
QrCheck CheckQrLogin (const std::wstring& unikey, const Http::CancelToken* cancel = nullptr);

// Text encoded into the QR image: https://music.163.com/login?codekey=<key>
std::wstring QrLoginUrl (const std::wstring& unikey);

} // namespace Netmusic::Netease
