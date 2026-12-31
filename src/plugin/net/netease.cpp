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

int64_t ExtractIdFromUrl (const std::wstring& url)
{
    const std::wstring low = Text::ToLower (url);
    if (low.find (L"song") == std::wstring::npos)
        return 0;
    for (size_t i = 0; i + 3 <= low.size (); ++i)
    {
        if (! (low[i] == L'i' && low[i + 1] == L'd' && low[i + 2] == L'='))
            continue;
        if (i == 0)
            continue;
        const wchar_t prev = low[i - 1];
        if (prev != L'?' && prev != L'&' && prev != L'#' && prev != L'/')
            continue;
        size_t j = i + 3;
        int64_t v = 0;
        int digits = 0;
        while (j < low.size () && IsDigit (low[j]) && digits < 15)
        {
            v = v * 10 + (low[j] - L'0');
            ++j;
            ++digits;
        }
        if (digits > 0 && v > 0)
            return v;
    }
    return 0;
}

bool IsShortLink (const std::wstring& url)
{
    const std::wstring low = Text::ToLower (url);
    return low.find (L"163cn.tv") != std::wstring::npos || low.find (L"url.163.com") != std::wstring::npos;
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
            const size_t p = low.find (host);
            if (p == std::wstring::npos)
                continue;
            size_t end = p;
            while (end < text.size () && ! IsUrlStop (text[end]))
                ++end;
            std::wstring url = L"https://" + text.substr (p, end - p);
            TrimUrlTail (url);
            out.push_back (url);
            break;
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

bool ParseUrlInfo (const Json::Value& root, UrlInfo& out)
{
    const Json::Value* data = root.find ("data");
    const Json::Value* item = data && data->isArray () ? data->at (0) : nullptr;
    if (! item)
        return false;
    out = UrlInfo ();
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
    return true;
}

std::wstring JsonText (const Json::Value& root, const char* key)
{
    if (const auto* v = root.find (key))
        return Text::ToWide (v->str ());
    return {};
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

} // namespace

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
        return res;
    }
    const std::vector<std::wstring> urls = ExtractUrls (trimmed);
    for (const auto& url : urls)
    {
        const int64_t id = ExtractIdFromUrl (url);
        if (id > 0)
        {
            res.ok = true;
            res.songId = id;
            return res;
        }
        if (IsShortLink (url))
        {
            if (cancel && cancel->Cancelled ())
            {
                res.error = L"已取消";
                return res;
            }
            const std::wstring headers = L"User-Agent: " + Http::UserAgent () + L"\r\nAccept: */*\r\n";
            std::wstring err;
            const std::wstring finalUrl = Http::ResolveFinalUrl (url, headers, &err, cancel);
            if (finalUrl.empty ())
            {
                res.error = L"短链解析失败：" + (err.empty () ? url : err);
                return res;
            }
            const int64_t id2 = ExtractIdFromUrl (finalUrl);
            if (id2 > 0)
            {
                res.ok = true;
                res.songId = id2;
                return res;
            }
            res.error = L"短链已跳转，但目标不是单曲链接：" + finalUrl;
            return res;
        }
    }
    if (! trimmed.empty () && trimmed.size () <= 12)
    {
        int64_t id = 0;
        bool allDigits = true;
        for (const wchar_t c : trimmed)
        {
            if (! IsDigit (c))
            {
                allDigits = false;
                break;
            }
            id = id * 10 + (c - L'0');
        }
        if (allDigits && id > 0)
        {
            res.ok = true;
            res.songId = id;
            return res;
        }
    }
    res.error = urls.empty () ? L"未在文本中找到链接"
                              : L"不是网易云音乐单曲链接（仅支持单曲，不含歌单/专辑）";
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
                 const Http::CancelToken* cancel)
{
    const std::wstring idText = std::to_wstring (songId);
    const std::string payload =
        "{\"ids\":[" + std::to_string (songId) + "],\"c\":" + Json::Quote ("[{\"id\":" + std::to_string (songId) + "}]") + "}";

    Http::Result r = Http::PostForm (ApiBase () + L"/weapi/v3/song/detail", ApiHeaders (config),
                                     Weapi::EncryptRequest (payload), 2u << 20, cancel);
    if (r.cancelled)
    {
        error = L"已取消";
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
        return false;
    }
    Http::Result r2 = Http::Get (ApiBase () + L"/api/song/detail/?id=" + idText + L"&ids=%5B" + idText +
                                     L"%5D",
                                 ApiHeaders (config), 2u << 20, true, cancel);
    if (r2.cancelled)
    {
        error = L"已取消";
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
    return false;
}

bool FetchUrl (int64_t songId, const Config& config, int br, UrlInfo& out, std::wstring& error,
               const Http::CancelToken* cancel)
{
    const std::wstring idText = std::to_wstring (songId);
    const std::string payload = "{\"ids\":[" + std::to_string (songId) + "],\"br\":" + std::to_string (br) + "}";

    Http::Result r = Http::PostForm (ApiBase () + L"/weapi/song/enhance/player/url", ApiHeaders (config),
                                     Weapi::EncryptRequest (payload), 1u << 20, cancel);
    if (r.cancelled)
    {
        error = L"已取消";
        return false;
    }
    if (r.ok)
    {
        Json::Value root;
        if (Json::Parse (r.body, root) && ParseUrlInfo (root, out))
            return true;
    }

    if (cancel && cancel->Cancelled ())
    {
        error = L"已取消";
        return false;
    }
    Http::Result r2 = Http::Get (ApiBase () + L"/api/song/enhance/player/url?ids=%5B" + idText + L"%5D&br=" +
                                     std::to_wstring (br),
                                 ApiHeaders (config), 1u << 20, true, cancel);
    if (r2.cancelled)
    {
        error = L"已取消";
        return false;
    }
    if (r2.ok)
    {
        Json::Value root;
        if (Json::Parse (r2.body, root) && ParseUrlInfo (root, out))
            return true;
    }

    error = r.error.empty () ? L"获取音频地址失败（接口返回为空）" : (L"获取音频地址失败：" + r.error);
    if (! r2.ok && ! r2.error.empty ())
        error += L" / " + r2.error;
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
