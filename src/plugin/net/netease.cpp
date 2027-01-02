#include "netease.h"
#include "http.h"
#include "json.h"
#include "text.h"
#include "weapi.h"

#include <algorithm>

namespace Netmusic::Netease {

namespace {

constexpr const wchar_t* kPublicBase = L"https://music.163.com";
// QR key fetch / status poll receive timeout (converged: closing the drawer must not wait 30 s).
constexpr int kQrReceiveTimeoutMs = 10000;

bool IsLoopbackBase (const std::wstring& url)
{
    const std::wstring low = Text::ToLower (Text::Trim (url));
    if (low.compare (0, 7, L"http://") != 0)
        return false;
    const std::wstring rest = low.substr (7);
    size_t authEnd = rest.find_first_of (L"/?#");
    if (authEnd == std::wstring::npos)
        authEnd = rest.size ();
    const std::wstring authority = rest.substr (0, authEnd);
    if (authority.empty () || authority.find (L'@') != std::wstring::npos)
        return false; // userinfo is never allowed: http would connect to the real host
    std::wstring host;
    if (authority[0] == L'[')
    {
        const size_t close = authority.find (L']');
        if (close == std::wstring::npos)
            return false;
        host = authority.substr (1, close - 1);
    }
    else
    {
        const size_t colon = authority.find (L':');
        host = colon == std::wstring::npos ? authority : authority.substr (0, colon);
    }
    return host == L"127.0.0.1" || host == L"localhost" || host == L"::1";
}

// Test seam (T01): the API base may point at a local loopback server only when the test-mode
// gate is enabled; non-test production builds ignore NETMUSIC_API_BASE.
std::wstring ApiBase ()
{
    if (Runtime::TestMode ())
    {
        const std::wstring overrideBase = Text::Trim (Runtime::EnvString (L"NETMUSIC_API_BASE"));
        if (! overrideBase.empty () && IsLoopbackBase (overrideBase))
        {
            std::wstring base = overrideBase;
            while (! base.empty () && base.back () == L'/')
                base.pop_back ();
            return base;
        }
    }
    return kPublicBase;
}

bool IsDigit (wchar_t c)
{
    return c >= L'0' && c <= L'9';
}

// Dot-boundary host match: "music.163.com" matches itself and "y.music.163.com", never
// "music.163.com.evil.com" or "notmusic.163.com".
bool HostIsOrSubdomain (const std::wstring& host, const wchar_t* base)
{
    const std::wstring b (base);
    if (host == b)
        return true;
    if (host.size () <= b.size () + 1)
        return false;
    const size_t dot = host.size () - b.size () - 1;
    return host[dot] == L'.' && host.compare (dot + 1, b.size (), b) == 0;
}

bool IsSongHost (const std::wstring& host)
{
    return HostIsOrSubdomain (host, L"music.163.com");
}

bool IsShortLinkHost (const std::wstring& host)
{
    return HostIsOrSubdomain (host, L"163cn.tv") || HostIsOrSubdomain (host, L"url.163.com");
}

// Whole-value positive int64: every character must be a decimal digit, no partial parse
// ("12abc" is rejected), no silent truncation and no overflow.
bool ParsePositiveId (const std::wstring& value, int64_t& out)
{
    if (value.empty () || value.size () > 19)
        return false;
    constexpr uint64_t kMax = 9223372036854775807ull; // INT64_MAX
    uint64_t v = 0;
    for (const wchar_t c : value)
    {
        if (! IsDigit (c))
            return false;
        const uint64_t d = static_cast<uint64_t> (c - L'0');
        if (v > (kMax - d) / 10)
            return false;
        v = v * 10 + d;
    }
    if (v == 0)
        return false;
    out = static_cast<int64_t> (v);
    return true;
}

bool ContainsSongSegment (const std::wstring& path)
{
    size_t i = 0;
    while (i <= path.size ())
    {
        const size_t slash = path.find (L'/', i);
        const size_t end = slash == std::wstring::npos ? path.size () : slash;
        if (end > i && Text::ToLower (path.substr (i, end - i)) == L"song")
            return true;
        if (slash == std::wstring::npos)
            break;
        i = slash + 1;
    }
    return false;
}

bool FindIdParam (const std::wstring& query, std::wstring& value)
{
    size_t i = 0;
    while (i <= query.size ())
    {
        const size_t amp = query.find (L'&', i);
        const size_t end = amp == std::wstring::npos ? query.size () : amp;
        const std::wstring pair = query.substr (i, end - i);
        const size_t eq = pair.find (L'=');
        if (eq != std::wstring::npos && Text::ToLower (pair.substr (0, eq)) == L"id")
        {
            value = pair.substr (eq + 1);
            return true;
        }
        if (amp == std::wstring::npos)
            break;
        i = amp + 1;
    }
    return false;
}

enum class SongIdLookup
{
    Ok,
    NotFound,
    InvalidId,
};

// Single-song links are /song, /m/song and #/song (hash route) on an allowed song host; the
// track id comes from the query string or from the query part of the hash route.
SongIdLookup ExtractSongId (const Http::UrlParts& url, int64_t& out)
{
    std::wstring fragmentPath = url.fragment;
    std::wstring fragmentQuery;
    const size_t fq = fragmentPath.find (L'?');
    if (fq != std::wstring::npos)
    {
        fragmentQuery = fragmentPath.substr (fq + 1);
        fragmentPath.resize (fq);
    }
    const bool songInPath = ContainsSongSegment (url.path);
    const bool songInFragment = ContainsSongSegment (fragmentPath);
    if (! songInPath && ! songInFragment)
        return SongIdLookup::NotFound;
    // Take the id from the query part that belongs to the song route side (never mix the
    // plain query of one route with the hash route of another).
    std::wstring value;
    bool found = false;
    if (songInPath)
        found = FindIdParam (url.query, value);
    if (! found && songInFragment)
        found = FindIdParam (fragmentQuery, value);
    if (! found)
        return SongIdLookup::NotFound;
    if (! ParsePositiveId (value, out))
        return SongIdLookup::InvalidId;
    return SongIdLookup::Ok;
}

bool IsUrlStop (wchar_t c)
{
    if (c <= 0x20 || c >= 0x7F)
        return true;
    return c == L'"' || c == L'\'' || c == L'<' || c == L'>' || c == L'`' || c == L'\\';
}

void TrimUrlTail (std::wstring& url)
{
    while (! url.empty ())
    {
        const wchar_t c = url.back ();
        if (c == L'.' || c == L',' || c == L')' || c == L']' || c == L'}' || c == L';' || c == L':' || c == L'!' ||
            c == L'?')
            url.pop_back ();
        else
            break;
    }
}

// A URL (or a scheme-less host) must start at a token boundary: whitespace, CJK text or an
// opening bracket — never in the middle of a domain, path or query value of another URL.
bool IsTokenBoundary (const std::wstring& text, size_t pos)
{
    if (pos == 0)
        return true;
    const wchar_t c = text[pos - 1];
    if (c <= 0x20 || c >= 0x7F)
        return true;
    switch (c)
    {
    case L'(':
    case L'[':
    case L'{':
    case L'<':
    case L'"':
    case L'\'':
    case L',':
    case L';':
    case L':':
        return true;
    default:
        return false;
    }
}

std::vector<std::wstring> ExtractUrls (const std::wstring& text)
{
    std::vector<std::wstring> out;
    const std::wstring low = Text::ToLower (text);
    size_t pos = 0;
    while (pos < low.size ())
    {
        const size_t h = low.find (L"http://", pos);
        const size_t s = low.find (L"https://", pos);
        size_t start = std::wstring::npos;
        if (h != std::wstring::npos && s != std::wstring::npos)
            start = std::min (h, s);
        else if (h != std::wstring::npos)
            start = h;
        else
            start = s;
        if (start == std::wstring::npos)
            break;
        if (! IsTokenBoundary (low, start))
        {
            pos = start + 1;
            continue;
        }
        size_t end = start;
        while (end < text.size () && ! IsUrlStop (text[end]))
            ++end;
        std::wstring url = text.substr (start, end - start);
        TrimUrlTail (url);
        if (! url.empty ())
            out.push_back (url);
        pos = end;
    }
    if (out.empty ())
    {
        const wchar_t* hosts[] = {L"music.163.com/", L"y.music.163.com/", L"163cn.tv/", L"url.163.com/"};
        for (const wchar_t* host : hosts)
        {
            size_t search = 0;
            while (true)
            {
                const size_t p = low.find (host, search);
                if (p == std::wstring::npos)
                    break;
                search = p + 1;
                if (! IsTokenBoundary (low, p))
                    continue;
                size_t end = p;
                while (end < text.size () && ! IsUrlStop (text[end]))
                    ++end;
                std::wstring url = L"https://" + text.substr (p, end - p);
                TrimUrlTail (url);
                out.push_back (url);
                return out;
            }
        }
    }
    return out;
}

bool ParseTrack (const Json::Value& song, int64_t fallbackId, Track& out)
{
    out = Track ();
    out.id = fallbackId;
    if (const auto* v = song.find ("id"))
        out.id = v->integer (fallbackId);
    if (const auto* v = song.find ("name"))
        out.title = Text::ToWide (v->str ());
    const Json::Value* ar = song.find ("ar");
    if (! ar)
        ar = song.find ("artists");
    if (ar && ar->isArray ())
    {
        for (const auto& a : ar->array)
            if (const auto* n = a.find ("name"))
                out.artists.push_back (Text::ToWide (n->str ()));
    }
    const Json::Value* al = song.find ("al");
    if (! al)
        al = song.find ("album");
    if (al && al->isObject ())
    {
        if (const auto* n = al->find ("name"))
            out.album = Text::ToWide (n->str ());
        if (const auto* p = al->find ("picUrl"))
            out.coverUrl = Text::ToWide (p->str ());
        if (out.coverUrl.empty ())
            if (const auto* p = al->find ("blurPicUrl"))
                out.coverUrl = Text::ToWide (p->str ());
    }
    if (const auto* v = song.find ("dt"))
        out.durationMs = v->integer ();
    else if (const auto* v = song.find ("duration"))
        out.durationMs = v->integer ();
    if (const auto* v = song.find ("fee"))
        out.fee = v->integer ();
    return ! out.title.empty ();
}

std::wstring JsonText (const Json::Value& root, const char* key)
{
    if (const auto* v = root.find (key))
        return Text::ToWide (v->str ());
    return {};
}

// Any non-empty freeTrialInfo marker means the response only authorizes a preview clip.
bool HasTrialMarker (const Json::Value& v)
{
    switch (v.type)
    {
    case Json::Type::Null:
        return false;
    case Json::Type::Bool:
        return v.boolean;
    case Json::Type::Number:
        return v.number != 0.0;
    case Json::Type::String:
        return ! v.string.empty ();
    case Json::Type::Array:
        return ! v.array.empty ();
    case Json::Type::Object:
        return ! v.object.empty ();
    }
    return false;
}

std::wstring ServerMessage (const Json::Value& root)
{
    std::wstring message = JsonText (root, "message");
    if (message.empty ())
        message = JsonText (root, "msg");
    return message;
}

bool ParseUrlInfo (const Json::Value& root, UrlInfo& out)
{
    const Json::Value* data = root.find ("data");
    const Json::Value* item = data && data->isArray () ? data->at (0) : nullptr;
    if (! item)
        return false;
    out = UrlInfo ();
    if (const auto* v = root.find ("code"))
        out.rootCode = static_cast<int> (v->integer (200));
    if (const auto* v = item->find ("url"))
        out.url = Text::ToWide (v->str ());
    out.hasUrl = ! out.url.empty ();
    if (const auto* v = item->find ("br"))
        out.br = static_cast<int> (v->integer ());
    if (const auto* v = item->find ("type"))
        out.type = Text::ToLower (Text::ToWide (v->str ()));
    if (const auto* v = item->find ("size"))
        out.size = v->integer ();
    if (const auto* v = item->find ("md5"))
        out.md5 = Text::ToWide (v->str ());
    if (const auto* v = item->find ("code"))
        out.code = static_cast<int> (v->integer ());
    out.message = JsonText (*item, "message");
    if (out.message.empty ())
        out.message = JsonText (*item, "msg");
    if (out.message.empty ())
        out.message = ServerMessage (root);
    if (const auto* v = item->find ("freeTrialInfo"))
        out.freeTrial = HasTrialMarker (*v);
    if (! out.freeTrial)
        if (const auto* v = root.find ("freeTrialInfo"))
            out.freeTrial = HasTrialMarker (*v);
    return true;
}

// Legacy plaintext QR channel: the reference implementations (and a real-device check) show
// that weapi-with-empty-csrf_token trips risk control (code 8821) at the 802 -> 803 confirm
// step, while the unencrypted /api/login/qrcode/* endpoints accept the old desktop identity
// cookie. Send exactly that identity cookie (never the stored session / NMTID) and a
// Chrome/125 UA to look like the legacy client.
std::wstring QrHeaders ()
{
    std::wstring h = L"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
                     L"Chrome/125.0.0.0 Safari/537.36\r\n";
    h += L"Accept: */*\r\n";
    h += L"Accept-Language: zh-CN,zh;q=0.9\r\n";
    h += L"Content-Type: application/x-www-form-urlencoded\r\n";
    h += L"Origin: https://music.163.com\r\n";
    h += L"Referer: https://music.163.com/\r\n";
    h += L"Cookie: os=pc; appver=2.9.7\r\n";
    return h;
}

std::wstring BuildLoginCookie (const Http::Result& r, const Json::Value& root)
{
    const std::wstring musicU = Http::SetCookieValue (r, L"MUSIC_U");
    if (musicU.empty ())
    {
        // Some responses mirror the cookie inside the JSON body.
        const std::wstring bodyCookie = JsonText (root, "cookie");
        if (bodyCookie.find (L"MUSIC_U=") != std::wstring::npos)
            return Text::NormalizeCookie (bodyCookie);
        return {};
    }
    std::wstring cookie = L"MUSIC_U=" + musicU;
    const std::wstring csrf = Http::SetCookieValue (r, L"__csrf");
    if (! csrf.empty ())
        cookie += L"; __csrf=" + csrf;
    return Text::NormalizeCookie (cookie);
}

std::wstring RiskControlText (int code, const std::wstring& serverMessage)
{
    if (code != -462)
        return serverMessage;
    std::wstring text = L"网易云风控拦截（-462）：";
    text += serverMessage.empty () ? std::wstring (L"检测到网络环境存在风险，请稍后再试") : serverMessage;
    text += L"；可稍后重试或改用粘贴 Cookie";
    return text;
}

constexpr int kWinHttpTimeoutError = 12002; // ERROR_WINHTTP_TIMEOUT

void SetDiag (ApiDiagnostic* diag, const std::wstring& category, const std::wstring& detail)
{
    if (! diag)
        return;
    diag->category = category;
    diag->detail = detail;
}

// Classifies a transport-level failure of the two API attempts (weapi first, legacy second).
// Only codes and stages are recorded, never request headers or cookies.
void ClassifyTransportFailure (const Http::Result& r, const Http::Result& r2, const wchar_t* stage,
                               ApiDiagnostic* diag)
{
    if (! diag)
        return;
    const std::wstring stagePart = std::wstring (L"stage=") + stage;
    if (r.cancelled || r2.cancelled)
    {
        SetDiag (diag, L"cancel", stagePart);
        return;
    }
    // Any non-200 response that failed counts as an HTTP failure (including 3xx without Location).
    const int statusA = (r.status != 0 && r.status != 200) ? r.status : 0;
    const int statusB = (r2.status != 0 && r2.status != 200) ? r2.status : 0;
    const int status = statusA != 0 ? statusA : statusB;
    if (status != 0)
    {
        SetDiag (diag, L"http", stagePart + L",http=" + std::to_wstring (status));
        return;
    }
    const int winError = r.winError != 0 ? r.winError : r2.winError;
    if (winError == kWinHttpTimeoutError)
    {
        SetDiag (diag, L"timeout", stagePart + L",winerror=" + std::to_wstring (winError));
        return;
    }
    if (winError != 0)
    {
        SetDiag (diag, L"network", stagePart + L",winerror=" + std::to_wstring (winError));
        return;
    }
    SetDiag (diag, L"empty", stagePart);
}

// Parses a player/url response body. Returns true when a UrlInfo was produced (a playable URL or
// an item-level rejection such as -110). |businessError| is set when the root-level business code
// rejected the request (e.g. -462 risk control); |out| then carries that code and the server
// message so the caller can surface a readable reason instead of a generic network error.
bool ParsePlayerUrlBody (const std::string& body, UrlInfo& out, bool& businessError)
{
    businessError = false;
    Json::Value root;
    if (! Json::Parse (body, root))
        return false;
    int code = 200;
    if (const auto* v = root.find ("code"))
        code = static_cast<int> (v->integer (200));
    // Only 200 is a success code; 0 is not a valid "missing code" sentinel (an absent code already
    // defaults to 200), so a root-level 0 is a business rejection like any other non-200 code.
    if (code != 200)
    {
        out = UrlInfo ();
        out.rootCode = code;
        out.message = ServerMessage (root);
        businessError = true;
        return false;
    }
    return ParseUrlInfo (root, out);
}

// Extracts a non-200 root business code from an error response body (HTTP 4xx/5xx can still carry
// a JSON business rejection such as {"code":-462,"message":"..."}). Returns false when the body
// is not JSON or carries no non-200 code.
bool ParseBusinessErrorBody (const std::string& body, UrlInfo& out)
{
    if (body.empty ())
        return false;
    Json::Value root;
    if (! Json::Parse (body, root))
        return false;
    const Json::Value* v = root.find ("code");
    if (! v)
        return false;
    const int code = static_cast<int> (v->integer (200));
    if (code == 200)
        return false;
    out = UrlInfo ();
    out.rootCode = code;
    out.message = ServerMessage (root);
    return true;
}

} // namespace

std::wstring ApiErrorText (int code, const std::wstring& serverMessage)
{
    if (code == -462)
        return RiskControlText (code, serverMessage);
    std::wstring text = L"无法获取音频地址（code " + std::to_wstring (code) + L"）";
    if (! serverMessage.empty ())
        text += L"：" + serverMessage;
    return text;
}

bool ParseSongUrl (const std::wstring& url, int64_t& songId)
{
    Http::UrlParts parsed;
    if (! Http::ParseUrl (url, parsed) || ! IsSongHost (parsed.host))
        return false;
    int64_t id = 0;
    if (ExtractSongId (parsed, id) != SongIdLookup::Ok)
        return false;
    songId = id;
    return true;
}

std::wstring ShortLinkRequestUrl (const std::wstring& url)
{
    const std::wstring trimmed = Text::Trim (url);
    Http::UrlParts parsed;
    if (! Http::ParseUrl (trimmed, parsed) || ! IsShortLinkHost (parsed.host))
        return {};
    const size_t schemeEnd = trimmed.find (L"://");
    if (schemeEnd == std::wstring::npos)
        return {};
    return L"https://" + trimmed.substr (schemeEnd + 3);
}
std::wstring Track::ArtistsText () const
{
    std::wstring s;
    for (size_t i = 0; i < artists.size (); ++i)
    {
        if (i > 0)
            s += L" & ";
        s += artists[i];
    }
    return s;
}

ParseResult ParseShareText (const std::wstring& text, const Http::CancelToken* cancel)
{
    ParseResult res;
    const std::wstring trimmed = Text::Trim (text);
    if (trimmed.empty ())
    {
        res.error = L"分享链接为空";
        res.reason = L"empty";
        return res;
    }
    const std::vector<std::wstring> urls = ExtractUrls (trimmed);
    bool sawSongHost = false;
    bool invalidSongId = false;
    for (const auto& url : urls)
    {
        Http::UrlParts parsed;
        if (! Http::ParseUrl (url, parsed))
            continue;
        if (IsSongHost (parsed.host))
        {
            sawSongHost = true;
            int64_t id = 0;
            const SongIdLookup lookup = ExtractSongId (parsed, id);
            if (lookup == SongIdLookup::Ok)
            {
                res.ok = true;
                res.songId = id;
                return res;
            }
            if (lookup == SongIdLookup::InvalidId)
                invalidSongId = true;
            continue;
        }
        if (IsShortLinkHost (parsed.host))
        {
            // Short links are always fetched over https: an http:// input for a whitelisted
            // short-link host is upgraded (never send plaintext), and every redirect hop must
            // stay on https (ResolveFinalUrl uses HttpsOnlyRedirectPolicy).
            const std::wstring shortUrl = ShortLinkRequestUrl (url);
            if (shortUrl.empty ())
                continue;
            if (cancel && cancel->Cancelled ())
            {
                res.error = L"已取消";
                res.reason = L"cancel";
                return res;
            }
            const std::wstring headers = L"User-Agent: " + Http::UserAgent () + L"\r\nAccept: */*\r\n";
            std::wstring err;
            const std::wstring finalUrl = Http::ResolveFinalUrl (shortUrl, headers, &err, cancel);
            if (finalUrl.empty ())
            {
                res.error = L"短链解析失败：" + (err.empty () ? shortUrl : err);
                res.reason = L"short-link";
                return res;
            }
            int64_t id2 = 0;
            if (ParseSongUrl (finalUrl, id2))
            {
                res.ok = true;
                res.songId = id2;
                return res;
            }
            res.error = L"短链已跳转，但目标不是单曲链接：" + finalUrl;
            res.reason = L"short-link-target";
            return res;
        }
    }
    int64_t plainId = 0;
    if (ParsePositiveId (trimmed, plainId))
    {
        res.ok = true;
        res.songId = plainId;
        return res;
    }
    if (invalidSongId)
    {
        res.error = L"曲目编号无效：id 必须为大于 0 的十进制整数";
        res.reason = L"bad-id";
    }
    else if (sawSongHost)
    {
        res.error = L"不是网易云音乐单曲链接（仅支持单曲，不含歌单/专辑）";
        res.reason = L"not-song";
    }
    else
    {
        res.error = urls.empty () ? L"未在文本中找到链接"
                                  : L"不是网易云音乐单曲链接（仅支持单曲，不含歌单/专辑）";
        res.reason = urls.empty () ? L"no-link" : L"foreign";
    }
    return res;
}

std::wstring ApiBaseUrl ()
{
    return ApiBase ();
}

std::wstring ApiHeaders (const Config& config)
{
    std::wstring h = L"User-Agent: " + Http::UserAgent () + L"\r\n";
    h += L"Accept: */*\r\n";
    h += L"Accept-Language: zh-CN,zh;q=0.9\r\n";
    h += L"Content-Type: application/x-www-form-urlencoded\r\n";
    h += L"Origin: https://music.163.com\r\n";
    h += L"Referer: https://music.163.com/\r\n";
    h += L"Cookie: os=pc";
    if (! config.cookie.empty ())
        h += L"; " + config.cookie;
    h += L"\r\n";
    return h;
}

bool FetchTrack (int64_t songId, const Config& config, Track& out, std::wstring& error,
                 const Http::CancelToken* cancel, ApiDiagnostic* diag)
{
    const std::wstring idText = std::to_wstring (songId);
    const std::string payload =
        "{\"ids\":[" + std::to_string (songId) + "],\"c\":" + Json::Quote ("[{\"id\":" + std::to_string (songId) + "}]") + "}";

    Http::Result r = Http::PostForm (ApiBase () + L"/weapi/v3/song/detail", ApiHeaders (config),
                                     Weapi::EncryptRequest (payload), 2u << 20, cancel);
    if (r.cancelled)
    {
        error = L"已取消";
        SetDiag (diag, L"cancel", L"stage=detail");
        return false;
    }
    if (r.ok)
    {
        Json::Value root;
        if (Json::Parse (r.body, root))
        {
            const Json::Value* songs = root.find ("songs");
            if (songs && songs->isArray () && ! songs->array.empty () &&
                ParseTrack (*songs->at (0), songId, out))
                return true;
        }
    }

    // Legacy endpoint fallback.
    if (cancel && cancel->Cancelled ())
    {
        error = L"已取消";
        SetDiag (diag, L"cancel", L"stage=detail");
        return false;
    }
    Http::Result r2 = Http::GetWithPolicy (ApiBase () + L"/api/song/detail/?id=" + idText + L"&ids=%5B" + idText +
                                              L"%5D",
                                          ApiHeaders (config), 2u << 20, Http::ApiRedirectPolicy (), cancel);
    if (r2.cancelled)
    {
        error = L"已取消";
        SetDiag (diag, L"cancel", L"stage=detail");
        return false;
    }
    if (r2.ok)
    {
        Json::Value root;
        if (Json::Parse (r2.body, root))
        {
            const Json::Value* songs = root.find ("songs");
            if (songs && songs->isArray () && ! songs->array.empty () &&
                ParseTrack (*songs->at (0), songId, out))
                return true;
        }
    }

    error = r.error.empty () ? L"获取曲目信息失败（接口未返回歌曲）" : (L"获取曲目信息失败：" + r.error);
    if (! r2.ok && ! r2.error.empty ())
        error += L" / " + r2.error;
    ClassifyTransportFailure (r, r2, L"detail", diag);
    return false;
}

bool FetchUrl (int64_t songId, const Config& config, int br, UrlInfo& out, std::wstring& error,
               const Http::CancelToken* cancel, ApiDiagnostic* diag)
{
    const std::wstring idText = std::to_wstring (songId);
    const std::string payload = "{\"ids\":[" + std::to_string (songId) + "],\"br\":" + std::to_string (br) + "}";

    UrlInfo businessErrorInfo;
    bool haveBusinessError = false;
    auto recordBusiness = [&] (const UrlInfo& info) {
        businessErrorInfo = info;
        haveBusinessError = true;
    };

    Http::Result r = Http::PostForm (ApiBase () + L"/weapi/song/enhance/player/url", ApiHeaders (config),
                                     Weapi::EncryptRequest (payload), 1u << 20, cancel);
    if (r.cancelled)
    {
        error = L"已取消";
        SetDiag (diag, L"cancel", L"stage=url");
        return false;
    }
    if (r.ok)
    {
        bool businessError = false;
        UrlInfo info;
        if (ParsePlayerUrlBody (r.body, info, businessError))
        {
            out = info;
            return true;
        }
        if (businessError)
            recordBusiness (info);
    }
    else
    {
        // A non-200 HTTP response can still carry a JSON business rejection (e.g. -462).
        UrlInfo info;
        if (ParseBusinessErrorBody (r.body, info))
            recordBusiness (info);
    }

    if (cancel && cancel->Cancelled ())
    {
        error = L"已取消";
        SetDiag (diag, L"cancel", L"stage=url");
        return false;
    }
    Http::Result r2 = Http::GetWithPolicy (ApiBase () + L"/api/song/enhance/player/url?ids=%5B" + idText + L"%5D&br=" +
                                              std::to_wstring (br),
                                          ApiHeaders (config), 1u << 20, Http::ApiRedirectPolicy (), cancel);
    if (r2.cancelled)
    {
        error = L"已取消";
        SetDiag (diag, L"cancel", L"stage=url");
        return false;
    }
    if (r2.ok)
    {
        bool businessError = false;
        UrlInfo info;
        if (ParsePlayerUrlBody (r2.body, info, businessError))
        {
            out = info;
            return true;
        }
        if (businessError)
            recordBusiness (info);
    }
    else
    {
        UrlInfo info;
        if (ParseBusinessErrorBody (r2.body, info))
            recordBusiness (info);
    }

    if (haveBusinessError)
    {
        // Root-level business rejection (e.g. -462 risk control or code 0): return the code and the
        // readable Chinese reason; the transport contract is a failed call, not a playable URL.
        out = businessErrorInfo;
        error = ApiErrorText (out.rootCode, out.message);
        SetDiag (diag, L"api-code", L"code=" + std::to_wstring (out.rootCode));
        return false;
    }
    error = r.error.empty () ? L"获取音频地址失败（接口返回为空）" : (L"获取音频地址失败：" + r.error);
    if (! r2.ok && ! r2.error.empty ())
        error += L" / " + r2.error;
    ClassifyTransportFailure (r, r2, L"url", diag);
    return false;
}

std::wstring QrLoginUrl (const std::wstring& unikey)
{
    // The QR payload is always the public login URL, even when API calls go to a test server.
    return std::wstring (kPublicBase) + L"/login?codekey=" + Text::Trim (unikey);
}

QrKey FetchQrKey (const Http::CancelToken* cancel)
{
    QrKey out;
    Http::Result r = Http::PostForm (ApiBase () + L"/api/login/qrcode/unikey", QrHeaders (), "type=1",
                                     64u << 10, cancel, kQrReceiveTimeoutMs);
    if (r.cancelled)
    {
        out.cancelled = true;
        out.error = L"已取消";
        return out;
    }
    if (! r.ok)
    {
        Json::Value errRoot;
        if (Json::Parse (r.body, errRoot))
        {
            if (const auto* v = errRoot.find ("code"))
                out.code = static_cast<int> (v->integer ());
            if (out.code == 8821 || out.code == -462)
            {
                std::wstring serverMessage = JsonText (errRoot, "message");
                if (serverMessage.empty ())
                    serverMessage = JsonText (errRoot, "msg");
                out.error = out.code == 8821
                                ? std::wstring (L"网易云要求完成行为验证（8821）：请点击「刷新二维码」重试；或改用粘贴 Cookie")
                                : RiskControlText (out.code, serverMessage);
                return out;
            }
        }
        out.error = L"请求二维码接口失败：" + (r.error.empty () ? std::wstring (L"网络异常") : r.error);
        return out;
    }
    Json::Value root;
    if (! Json::Parse (r.body, root))
    {
        out.error = L"二维码接口返回为空或不是有效 JSON";
        return out;
    }
    if (const auto* v = root.find ("code"))
        out.code = static_cast<int> (v->integer ());
    if (out.code == 200)
    {
        out.key = JsonText (root, "unikey");
        if (out.key.empty ())
        {
            out.error = L"接口未返回二维码 key";
            return out;
        }
        out.ok = true;
        return out;
    }
    std::wstring serverMessage = JsonText (root, "message");
    if (serverMessage.empty ())
        serverMessage = JsonText (root, "msg");
    out.error = RiskControlText (out.code, serverMessage);
    if (out.error.empty ())
        out.error = L"接口返回 code=" + std::to_wstring (out.code);
    return out;
}

QrCheck CheckQrLogin (const std::wstring& unikey, const Http::CancelToken* cancel)
{
    QrCheck out;
    if (Text::Trim (unikey).empty ())
    {
        out.message = L"二维码 key 为空";
        return out;
    }
    const std::string formBody = "key=" + Weapi::EncodeURIComponent (Text::ToUtf8 (unikey)) + "&type=1";
    Http::Result r = Http::PostForm (ApiBase () + L"/api/login/qrcode/client/login", QrHeaders (),
                                     formBody, 64u << 10, cancel, kQrReceiveTimeoutMs);
    if (r.cancelled)
    {
        out.cancelled = true;
        out.message = L"已取消";
        return out;
    }
    if (! r.ok)
    {
        Json::Value errRoot;
        if (Json::Parse (r.body, errRoot))
        {
            if (const auto* v = errRoot.find ("code"))
                out.code = static_cast<int> (v->integer ());
            if (out.code == 8821 || out.code == -462)
            {
                out.status = QrStatus::Error;
                std::wstring serverMessage = JsonText (errRoot, "message");
                if (serverMessage.empty ())
                    serverMessage = JsonText (errRoot, "msg");
                out.message = out.code == 8821
                                  ? std::wstring (L"网易云要求完成行为验证（8821）：请点击「刷新二维码」重试；或改用粘贴 Cookie")
                                  : RiskControlText (out.code, serverMessage);
                return out;
            }
        }
        out.message = L"请求登录状态失败：" + (r.error.empty () ? std::wstring (L"网络异常") : r.error);
        return out;
    }
    Json::Value root;
    if (! Json::Parse (r.body, root))
    {
        out.message = L"登录状态接口返回为空或不是有效 JSON";
        return out;
    }
    if (const auto* v = root.find ("code"))
        out.code = static_cast<int> (v->integer ());
    std::wstring serverMessage = JsonText (root, "message");
    if (serverMessage.empty ())
        serverMessage = JsonText (root, "msg");
    out.nickname = JsonText (root, "nickname");
    switch (out.code)
    {
    case 800:
        out.status = QrStatus::Expired;
        out.message = serverMessage.empty () ? std::wstring (L"二维码不存在或已过期") : serverMessage;
        break;
    case 801:
        out.status = QrStatus::Waiting;
        out.message = serverMessage.empty () ? std::wstring (L"等待扫码") : serverMessage;
        break;
    case 802:
        out.status = QrStatus::Scanned;
        out.message = serverMessage.empty () ? std::wstring (L"已扫码，请在手机上确认") : serverMessage;
        break;
    case 803:
        out.status = QrStatus::Confirmed;
        out.message = serverMessage.empty () ? std::wstring (L"登录成功") : serverMessage;
        out.cookie = BuildLoginCookie (r, root);
        break;
    case 8821:
        out.status = QrStatus::Error;
        out.message = L"网易云要求完成行为验证（8821）：请点击「刷新二维码」重试；或改用粘贴 Cookie";
        break;
    default:
        out.status = QrStatus::Error;
        out.message = RiskControlText (out.code, serverMessage);
        if (out.message.empty ())
            out.message = L"接口返回 code=" + std::to_wstring (out.code);
        break;
    }
    return out;
}

} // namespace Netmusic::Netease
