#include "http.h"
#include "text.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>

#include <cwchar>
#include <cstring>
#include <filesystem>
#include <vector>

namespace Netmusic::Http {

void CancelToken::Cancel ()
{
    cancelled_.store (true, std::memory_order_release);
    void* handle = nullptr;
    {
        std::lock_guard<std::mutex> lk (mutex_);
        handle = activeRequest_;
        activeRequest_ = nullptr;
    }
    // Closing the request handle aborts a blocked connect/send/receive in the owning thread.
    if (handle)
        WinHttpCloseHandle (static_cast<HINTERNET> (handle));
}

bool CancelToken::AttachRequestHandle (void* handle) const
{
    std::lock_guard<std::mutex> lk (mutex_);
    if (cancelled_.load (std::memory_order_acquire))
        return false;
    activeRequest_ = handle;
    return true;
}

bool CancelToken::ReleaseRequestHandle (void* handle) const
{
    std::lock_guard<std::mutex> lk (mutex_);
    if (activeRequest_ == handle)
    {
        activeRequest_ = nullptr;
        return true; // the caller still owns the handle and closes it
    }
    return false; // Cancel() already took and closed it
}

bool CancelToken::WaitCancelled (int waitMs) const
{
    int left = waitMs;
    while (left > 0 && ! cancelled_.load (std::memory_order_acquire))
    {
        const int step = left > 20 ? 20 : left;
        Sleep (static_cast<DWORD> (step));
        left -= step;
    }
    return cancelled_.load (std::memory_order_acquire);
}

namespace {

bool IsLoopbackHost (const std::wstring& host)
{
    return host == L"127.0.0.1" || host == L"localhost" || host == L"::1";
}

bool ParsePort (const std::wstring& text, int& port)
{
    if (text.empty () || text.size () > 5)
        return false;
    int v = 0;
    for (const wchar_t c : text)
    {
        if (c < L'0' || c > L'9')
            return false;
        v = v * 10 + static_cast<int> (c - L'0');
    }
    if (v <= 0 || v > 65535)
        return false;
    port = v;
    return true;
}

} // namespace

bool ParseUrl (const std::wstring& url, UrlParts& out)
{
    out = UrlParts ();
    const std::wstring s = Text::Trim (url);
    if (s.empty ())
        return false;
    for (const wchar_t c : s)
        if (c <= 0x20)
            return false; // whitespace / control characters never belong to a URL
    const size_t schemeEnd = s.find (L"://");
    if (schemeEnd == std::wstring::npos || schemeEnd == 0)
        return false;
    for (size_t i = 0; i < schemeEnd; ++i)
    {
        const wchar_t c = s[i];
        if (! ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'+' ||
               c == L'-' || c == L'.'))
            return false;
    }
    const std::wstring scheme = Text::ToLower (s.substr (0, schemeEnd));
    if (scheme != L"http" && scheme != L"https")
        return false;
    const size_t authStart = schemeEnd + 3;
    size_t authEnd = s.find_first_of (L"/?#", authStart);
    if (authEnd == std::wstring::npos)
        authEnd = s.size ();
    const std::wstring authority = s.substr (authStart, authEnd - authStart);
    if (authority.empty () || authority.find (L'@') != std::wstring::npos)
        return false; // userinfo is never accepted
    std::wstring host;
    int port = scheme == L"https" ? 443 : 80;
    if (authority[0] == L'[')
    {
        const size_t close = authority.find (L']');
        if (close == std::wstring::npos || close == 1)
            return false;
        host = Text::ToLower (authority.substr (1, close - 1));
        for (const wchar_t c : host)
            if (! ((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || c == L':' || c == L'.'))
                return false;
        const std::wstring rest = authority.substr (close + 1);
        if (! rest.empty () && (rest[0] != L':' || ! ParsePort (rest.substr (1), port)))
            return false;
    }
    else
    {
        const size_t colon = authority.find (L':');
        if (colon != std::wstring::npos)
        {
            if (! ParsePort (authority.substr (colon + 1), port))
                return false;
            host = Text::ToLower (authority.substr (0, colon));
        }
        else
        {
            host = Text::ToLower (authority);
        }
        if (host.empty () || host.front () == L'.' || host.back () == L'.' ||
            host.find (L"..") != std::wstring::npos)
            return false;
        for (size_t i = 0; i < host.size (); ++i)
        {
            const wchar_t c = host[i];
            const bool alphaNum = (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9');
            if (alphaNum || c == L'.')
                continue;
            if (c == L'-' && i > 0 && i + 1 < host.size () && host[i - 1] != L'.' && host[i + 1] != L'.')
                continue;
            return false;
        }
    }
    std::wstring rest = s.substr (authEnd);
    std::wstring fragment;
    const size_t hash = rest.find (L'#');
    if (hash != std::wstring::npos)
    {
        fragment = rest.substr (hash + 1);
        rest.resize (hash);
    }
    std::wstring query;
    const size_t question = rest.find (L'?');
    if (question != std::wstring::npos)
    {
        query = rest.substr (question + 1);
        rest.resize (question);
    }
    out.scheme = scheme;
    out.host = host;
    out.port = port;
    out.path = rest;
    out.query = query;
    out.fragment = fragment;
    return true;
}

namespace {

// Converged WinHTTP timeouts so a hung server cannot freeze a call for the old 30 s window.
constexpr int kResolveTimeoutMs = 5000;
constexpr int kConnectTimeoutMs = 8000;
constexpr int kSendTimeoutMs = 10000;
constexpr int kReceiveTimeoutMs = 15000;

bool Cancelled (const CancelToken* cancel)
{
    return cancel && cancel->Cancelled ();
}

struct Handle
{
    HINTERNET h = nullptr;
    Handle () = default;
    explicit Handle (HINTERNET x) : h (x) {}
    ~Handle ()
    {
        if (h)
            WinHttpCloseHandle (h);
    }
    Handle (const Handle&) = delete;
    Handle& operator= (const Handle&) = delete;
    Handle (Handle&& o) noexcept : h (o.h) { o.h = nullptr; }
    Handle& operator= (Handle&& o) noexcept
    {
        if (this != &o)
        {
            if (h)
                WinHttpCloseHandle (h);
            h = o.h;
            o.h = nullptr;
        }
        return *this;
    }
};

std::wstring ErrorText (DWORD err)
{
    static HMODULE hmod = GetModuleHandleW (L"winhttp.dll");
    wchar_t* buf = nullptr;
    const DWORD n = FormatMessageW (FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_FROM_SYSTEM |
                                        FORMAT_MESSAGE_ALLOCATE_BUFFER,
                                    hmod, err, 0, reinterpret_cast<LPWSTR> (&buf), 0, nullptr);
    std::wstring s;
    if (n && buf)
    {
        s.assign (buf, n);
        LocalFree (buf);
    }
    while (! s.empty () && (s.back () == L'\r' || s.back () == L'\n' || s.back () == L' '))
        s.pop_back ();
    if (s.empty ())
        s = L"错误码 " + std::to_wstring (err);
    return s;
}

struct Request
{
    Handle session;
    Handle conn;
    HINTERNET req = nullptr;
    const CancelToken* token = nullptr;
    std::wstring finalUrl; // URL of the response currently held in req (last redirect hop)
    int winError = 0;      // last WinHTTP/system error code seen by Open() (0 when none)

    Request () = default;
    Request (const Request&) = delete;
    Request& operator= (const Request&) = delete;
    ~Request () { CloseReq (); }

    // Closes the request handle exactly once: Cancel() may already have closed it.
    void CloseReq ()
    {
        HINTERNET h = req;
        if (! h)
            return;
        req = nullptr;
        if (token && ! token->ReleaseRequestHandle (h))
            return;
        WinHttpCloseHandle (h);
    }
};

bool IsRedirectStatus (int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

int StatusCode (HINTERNET req)
{
    DWORD status = 0;
    DWORD len = sizeof (status);
    WinHttpQueryHeaders (req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                         &status, &len, WINHTTP_NO_HEADER_INDEX);
    return static_cast<int> (status);
}

std::wstring RawHeaders (HINTERNET req)
{
    DWORD len = 0;
    WinHttpQueryHeaders (req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &len,
                         WINHTTP_NO_HEADER_INDEX);
    if (GetLastError () != ERROR_INSUFFICIENT_BUFFER || len == 0)
        return {};
    std::wstring buf (len / sizeof (wchar_t), L'\0');
    if (! WinHttpQueryHeaders (req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, buf.data (), &len,
                               WINHTTP_NO_HEADER_INDEX))
        return {};
    buf.resize (len / sizeof (wchar_t));
    while (! buf.empty () && buf.back () == L'\0')
        buf.pop_back ();
    return buf;
}

std::wstring HeaderValue (HINTERNET req, const wchar_t* name)
{
    const std::wstring raw = RawHeaders (req);
    const std::wstring wanted = Text::ToLower (name);
    size_t pos = 0;
    while (pos < raw.size ())
    {
        const size_t eol = raw.find (L"\r\n", pos);
        const size_t end = eol == std::wstring::npos ? raw.size () : eol;
        const std::wstring line = raw.substr (pos, end - pos);
        pos = eol == std::wstring::npos ? raw.size () : eol + 2;
        const size_t colon = line.find (L':');
        if (colon == std::wstring::npos)
            continue;
        if (Text::ToLower (Text::Trim (line.substr (0, colon))) == wanted)
            return Text::Trim (line.substr (colon + 1));
    }
    return {};
}

// Removes the headers that must never travel to another origin (cookie and auth tokens).
std::wstring StripSensitiveHeaders (const std::wstring& headers)
{
    std::wstring out;
    size_t pos = 0;
    while (pos < headers.size ())
    {
        const size_t eol = headers.find (L"\r\n", pos);
        const size_t end = eol == std::wstring::npos ? headers.size () : eol;
        const std::wstring line = headers.substr (pos, end - pos);
        pos = eol == std::wstring::npos ? headers.size () : eol + 2;
        if (line.empty ())
            continue;
        const size_t colon = line.find (L':');
        if (colon != std::wstring::npos)
        {
            const std::wstring headerName = Text::ToLower (Text::Trim (line.substr (0, colon)));
            if (headerName == L"cookie" || headerName == L"authorization" || headerName == L"proxy-authorization")
                continue;
        }
        out += line;
        out += L"\r\n";
    }
    return out;
}

// RFC 3986 dot-segment removal for an absolute path (never escapes above the root).
std::wstring RemoveDotSegments (const std::wstring& path)
{
    const bool leadingSlash = ! path.empty () && path[0] == L'/';
    std::vector<std::wstring> segments;
    bool trailingSlash = false;
    size_t i = 0;
    while (i < path.size ())
    {
        const size_t slash = path.find (L'/', i);
        const size_t end = slash == std::wstring::npos ? path.size () : slash;
        const std::wstring seg = path.substr (i, end - i);
        trailingSlash = slash != std::wstring::npos;
        if (seg == L"..")
        {
            if (! segments.empty ())
                segments.pop_back ();
        }
        else if (! seg.empty () && seg != L".")
        {
            segments.push_back (seg);
        }
        if (slash == std::wstring::npos)
            break;
        i = slash + 1;
    }
    std::wstring out = leadingSlash ? std::wstring (L"/") : std::wstring ();
    for (size_t k = 0; k < segments.size (); ++k)
    {
        if (k > 0)
            out += L'/';
        out += segments[k];
    }
    if (trailingSlash && ! segments.empty ())
        out += L'/';
    return out;
}

// Resolves a Location header value (absolute, scheme-relative, absolute-path or relative)
// against the current URL. Returns an empty string when the value cannot be resolved.
std::wstring ResolveLocation (const std::wstring& baseUrl, const std::wstring& location)
{
    const std::wstring loc = Text::Trim (location);
    if (loc.empty ())
        return {};
    const size_t schemeEnd = baseUrl.find (L"://");
    if (schemeEnd == std::wstring::npos)
        return {};
    const std::wstring scheme = baseUrl.substr (0, schemeEnd);
    const size_t authStart = schemeEnd + 3;
    size_t authEnd = baseUrl.find_first_of (L"/?#", authStart);
    if (authEnd == std::wstring::npos)
        authEnd = baseUrl.size ();
    const std::wstring authority = baseUrl.substr (authStart, authEnd - authStart);
    if (loc.compare (0, 2, L"//") == 0)
        return scheme + L":" + loc;
    const size_t colon = loc.find (L':');
    if (colon != std::wstring::npos && colon > 0)
    {
        const size_t firstDelim = loc.find_first_of (L"/?#");
        if (firstDelim == std::wstring::npos || colon < firstDelim)
        {
            bool validScheme = true;
            for (size_t i = 0; i < colon && validScheme; ++i)
            {
                const wchar_t c = loc[i];
                validScheme = (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') ||
                              c == L'+' || c == L'-' || c == L'.';
            }
            if (validScheme)
                return loc; // explicit scheme: ParseUrl decides whether it is acceptable
        }
    }
    const size_t q = loc.find_first_of (L"?#");
    const std::wstring locPath = loc.substr (0, q);
    const std::wstring locSuffix = q == std::wstring::npos ? std::wstring () : loc.substr (q);
    if (loc[0] == L'/')
        return scheme + L"://" + authority + RemoveDotSegments (locPath) + locSuffix;
    if (loc[0] == L'#')
    {
        // Fragment-only Location: the same document, requested again without the fragment.
        std::wstring same = baseUrl;
        const size_t hash = same.find (L'#');
        if (hash != std::wstring::npos)
            same.resize (hash);
        return same;
    }
    size_t pathEnd = baseUrl.find_first_of (L"?#", authEnd);
    if (pathEnd == std::wstring::npos)
        pathEnd = baseUrl.size ();
    const std::wstring basePath = baseUrl.substr (authEnd, pathEnd - authEnd);
    if (loc[0] == L'?')
        return scheme + L"://" + authority + basePath + loc;
    const size_t slash = basePath.rfind (L'/');
    const std::wstring dir = slash == std::wstring::npos ? std::wstring (L"/") : basePath.substr (0, slash + 1);
    return scheme + L"://" + authority + RemoveDotSegments (dir + locPath) + locSuffix;
}

// Opens session/connection/request, sends the request and waits for the response headers.
// Redirects are followed manually: WinHTTP's automatic REDIRECT_POLICY_ALWAYS is never used,
// so every hop is validated (https-only / no-downgrade policies) and the Cookie header is
// stripped as soon as the chain crosses origins.
bool Open (Request& r, const wchar_t* verb, const std::wstring& url, const std::wstring& headers, const void* body,
           DWORD bodyLen, const RedirectPolicy& policy, const CancelToken* cancel, int receiveTimeoutMs,
           std::wstring& err, bool& cancelled, int connectTimeoutMs = 0)
{
    cancelled = false;
    err.clear ();
    r.winError = 0;
    if (Cancelled (cancel))
    {
        cancelled = true;
        err = L"已取消";
        return false;
    }
    UrlParts initial;
    if (! ParseUrl (url, initial))
    {
        err = L"地址无法解析：" + url;
        return false;
    }
    if (policy.requireHttps && initial.scheme != L"https")
    {
        err = L"该地址必须使用 HTTPS：" + url;
        return false;
    }
    if (policy.loopbackHttpOnly && initial.scheme == L"http" && ! IsLoopbackHost (initial.host))
    {
        err = L"测试模式只允许回环 HTTP 地址：" + url;
        return false;
    }
    HINTERNET session = WinHttpOpen (L"NetmusicVST/0.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (! session)
        session = WinHttpOpen (L"NetmusicVST/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (! session)
    {
        r.winError = static_cast<int> (GetLastError ());
        err = L"网络初始化失败：" + ErrorText (static_cast<DWORD> (r.winError));
        return false;
    }
    r.session = Handle (session);
    const int recvMs = receiveTimeoutMs > 0 ? receiveTimeoutMs : kReceiveTimeoutMs;
    const int connMs = connectTimeoutMs > 0 ? connectTimeoutMs : kConnectTimeoutMs;
    WinHttpSetTimeouts (r.session.h, kResolveTimeoutMs, connMs, kSendTimeoutMs, recvMs);

    std::wstring currentUrl = Text::Trim (url);
    std::wstring currentHeaders = headers;
    const wchar_t* currentVerb = verb;
    const void* currentBody = body;
    DWORD currentBodyLen = bodyLen;
    bool sensitiveStripped = false;
    int hops = 0;

    while (true)
    {
        r.CloseReq ();
        r.conn = Handle ();
        URL_COMPONENTS uc{};
        uc.dwStructSize = sizeof (uc);
        wchar_t host[256] = {};
        wchar_t path[4096] = {};
        uc.lpszHostName = host;
        uc.dwHostNameLength = 255;
        uc.lpszUrlPath = path;
        uc.dwUrlPathLength = 4095;
        if (! WinHttpCrackUrl (currentUrl.c_str (), 0, 0, &uc))
        {
            err = L"地址无法解析：" + currentUrl;
            return false;
        }
        r.conn = Handle (WinHttpConnect (r.session.h, host, uc.nPort, 0));
        if (! r.conn.h)
        {
            r.winError = static_cast<int> (GetLastError ());
            err = L"连接服务器失败：" + ErrorText (static_cast<DWORD> (r.winError));
            return false;
        }
        const DWORD flags = uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
        r.req = WinHttpOpenRequest (r.conn.h, currentVerb, path, nullptr, WINHTTP_NO_REFERER,
                                    WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (! r.req)
        {
            r.winError = static_cast<int> (GetLastError ());
            err = L"创建请求失败：" + ErrorText (static_cast<DWORD> (r.winError));
            return false;
        }
        r.token = cancel;
        if (cancel && ! cancel->AttachRequestHandle (r.req))
        {
            // Cancelled between the first check and handle creation: CloseReq() closes it itself.
            r.token = nullptr;
            cancelled = true;
            err = L"已取消";
            return false;
        }
        const DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption (r.req, WINHTTP_OPTION_REDIRECT_POLICY, const_cast<DWORD*> (&redirectPolicy),
                          sizeof (redirectPolicy));
        if (! WinHttpSendRequest (r.req,
                                  currentHeaders.empty () ? WINHTTP_NO_ADDITIONAL_HEADERS : currentHeaders.c_str (),
                                  currentHeaders.empty () ? 0 : static_cast<DWORD> (-1),
                                  const_cast<void*> (currentBody), currentBodyLen, currentBodyLen, 0))
        {
            if (Cancelled (cancel))
            {
                cancelled = true;
                err = L"已取消";
            }
            else
            {
                r.winError = static_cast<int> (GetLastError ());
                err = L"发送请求失败：" + ErrorText (static_cast<DWORD> (r.winError));
            }
            return false;
        }
        if (! WinHttpReceiveResponse (r.req, nullptr))
        {
            if (Cancelled (cancel))
            {
                cancelled = true;
                err = L"已取消";
            }
            else
            {
                r.winError = static_cast<int> (GetLastError ());
                err = L"等待响应失败：" + ErrorText (static_cast<DWORD> (r.winError));
            }
            return false;
        }
        r.finalUrl = currentUrl;
        const int status = StatusCode (r.req);
        if (! IsRedirectStatus (status))
            return true;
        const std::wstring location = HeaderValue (r.req, L"location");
        if (location.empty ())
            return true; // no Location header: expose the 3xx response to the caller
        if (hops >= policy.maxRedirects)
        {
            if (policy.maxRedirects <= 0)
                return true; // caller asked not to follow redirects
            err = L"重定向次数超过上限（" + std::to_wstring (policy.maxRedirects) + L" 次）";
            return false;
        }
        const RedirectCheck check = CheckRedirect (currentUrl, location, policy);
        if (check.action == RedirectAction::Refuse)
        {
            err = check.reason.empty () ? std::wstring (L"重定向被拒绝") : check.reason;
            return false;
        }
        if (check.crossOrigin && ! sensitiveStripped)
        {
            currentHeaders = StripSensitiveHeaders (currentHeaders);
            sensitiveStripped = true;
        }
        if (status == 301 || status == 302 || status == 303)
        {
            // Browsers (and WinHTTP's own redirect handling) turn 301/302/303 POSTs into a GET.
            if (_wcsicmp (currentVerb, L"GET") != 0 && _wcsicmp (currentVerb, L"HEAD") != 0)
            {
                currentVerb = L"GET";
                currentBody = nullptr;
                currentBodyLen = 0;
            }
        }
        currentUrl = check.target;
        ++hops;
    }
}

uint64_t ContentLength (HINTERNET req)
{
    wchar_t buf[64] = {};
    DWORD len = sizeof (buf);
    if (! WinHttpQueryHeaders (req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, buf, &len,
                               WINHTTP_NO_HEADER_INDEX))
        return 0;
    return _wcstoui64 (buf, nullptr, 10);
}

bool ReadBody (HINTERNET req, size_t maxBytes, std::string& out, std::wstring& err, const CancelToken* cancel,
               bool& cancelled, int& winError)
{
    cancelled = false;
    winError = 0;
    out.clear ();
    std::vector<char> chunk (32768);
    while (true)
    {
        if (Cancelled (cancel))
        {
            cancelled = true;
            err = L"已取消";
            return false;
        }
        DWORD avail = 0;
        if (! WinHttpQueryDataAvailable (req, &avail))
        {
            if (Cancelled (cancel))
            {
                cancelled = true;
                err = L"已取消";
            }
            else
            {
                winError = static_cast<int> (GetLastError ());
                err = L"读取响应失败：" + ErrorText (static_cast<DWORD> (winError));
            }
            return false;
        }
        if (avail == 0)
            break;
        const DWORD want = avail > chunk.size () ? static_cast<DWORD> (chunk.size ()) : avail;
        DWORD got = 0;
        if (! WinHttpReadData (req, chunk.data (), want, &got))
        {
            if (Cancelled (cancel))
            {
                cancelled = true;
                err = L"已取消";
            }
            else
            {
                winError = static_cast<int> (GetLastError ());
                err = L"读取响应失败：" + ErrorText (static_cast<DWORD> (winError));
            }
            return false;
        }
        if (got == 0)
            break;
        const size_t remaining = out.size () < maxBytes ? maxBytes - out.size () : 0;
        const size_t take = got < remaining ? got : remaining;
        out.append (chunk.data (), take);
        if (out.size () >= maxBytes)
            break;
    }
    return true;
}

// Strict variant of ReadBody: a body larger than maxBytes fails instead of being truncated.
bool ReadBodyLimited (HINTERNET req, size_t maxBytes, std::string& out, std::wstring& err,
                      const CancelToken* cancel, bool& cancelled, int& winError, bool& tooLarge)
{
    cancelled = false;
    winError = 0;
    tooLarge = false;
    out.clear ();
    std::vector<char> chunk (32768);
    while (true)
    {
        if (Cancelled (cancel))
        {
            cancelled = true;
            err = L"已取消";
            return false;
        }
        DWORD avail = 0;
        if (! WinHttpQueryDataAvailable (req, &avail))
        {
            if (Cancelled (cancel))
            {
                cancelled = true;
                err = L"已取消";
            }
            else
            {
                winError = static_cast<int> (GetLastError ());
                err = L"读取响应失败：" + ErrorText (static_cast<DWORD> (winError));
            }
            return false;
        }
        if (avail == 0)
            break;
        const DWORD want = avail > chunk.size () ? static_cast<DWORD> (chunk.size ()) : avail;
        DWORD got = 0;
        if (! WinHttpReadData (req, chunk.data (), want, &got))
        {
            if (Cancelled (cancel))
            {
                cancelled = true;
                err = L"已取消";
            }
            else
            {
                winError = static_cast<int> (GetLastError ());
                err = L"读取响应失败：" + ErrorText (static_cast<DWORD> (winError));
            }
            return false;
        }
        if (got == 0)
            break;
        if (out.size () + got > maxBytes)
        {
            tooLarge = true;
            err = L"响应内容超过大小上限（" + std::to_wstring (maxBytes) + L" 字节）";
            return false;
        }
        out.append (chunk.data (), got);
    }
    return true;
}

bool IsMd5Hex (const std::wstring& s)
{
    if (s.size () != 32)
        return false;
    for (wchar_t c : s)
        if (! ((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f')))
            return false;
    return true;
}

std::wstring HexLower (const uint8_t* bytes, size_t len)
{
    static const wchar_t* digits = L"0123456789abcdef";
    std::wstring out;
    out.reserve (len * 2);
    for (size_t i = 0; i < len; ++i)
    {
        out.push_back (digits[bytes[i] >> 4]);
        out.push_back (digits[bytes[i] & 0xF]);
    }
    return out;
}

} // namespace

std::wstring UserAgent ()
{
    return L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
           L"Chrome/131.0.0.0 Safari/537.36";
}

RedirectPolicy SafeRedirectPolicy ()
{
    RedirectPolicy p;
    p.maxRedirects = 5;
    return p;
}

RedirectPolicy ApiRedirectPolicy ()
{
    RedirectPolicy p;
    p.maxRedirects = 5;
    p.forbidHttpsDowngrade = true;
    return p;
}

RedirectPolicy HttpsOnlyRedirectPolicy ()
{
    RedirectPolicy p;
    p.maxRedirects = 5;
    p.forbidHttpsDowngrade = true;
    p.requireHttps = true;
    return p;
}

RedirectCheck CheckRedirect (const std::wstring& currentUrl, const std::wstring& location, const RedirectPolicy& policy)
{
    RedirectCheck out;
    UrlParts from;
    if (! ParseUrl (currentUrl, from))
    {
        out.reason = L"当前地址无法解析";
        return out;
    }
    const std::wstring target = ResolveLocation (currentUrl, location);
    UrlParts to;
    if (target.empty () || ! ParseUrl (target, to))
    {
        out.reason = L"重定向地址无法解析";
        return out;
    }
    if (policy.requireHttps && to.scheme != L"https")
    {
        out.reason = L"重定向必须保持 HTTPS：" + target;
        return out;
    }
    if (policy.forbidHttpsDowngrade && from.scheme == L"https" && to.scheme != L"https")
    {
        out.reason = L"禁止从 HTTPS 降级到 HTTP 的重定向";
        return out;
    }
    if (policy.loopbackHttpOnly && to.scheme == L"http" && ! IsLoopbackHost (to.host))
    {
        out.reason = L"测试模式只允许回环 HTTP 重定向：" + target;
        return out;
    }
    out.action = RedirectAction::Follow;
    out.crossOrigin = from.scheme != to.scheme || from.host != to.host || from.port != to.port;
    out.target = target;
    return out;
}

Result GetWithPolicy (const std::wstring& url, const std::wstring& headers, size_t maxBytes,
                      const RedirectPolicy& policy, const CancelToken* cancel, int receiveTimeoutMs)
{
    Result res;
    Request r;
    if (! Open (r, L"GET", url, headers, nullptr, 0, policy, cancel, receiveTimeoutMs, res.error, res.cancelled))
    {
        res.winError = r.winError;
        return res;
    }
    res.status = StatusCode (r.req);
    res.finalUrl = r.finalUrl;
    res.rawHeaders = RawHeaders (r.req);
    if (res.status != 200)
    {
        bool bodyCancelled = false;
        int bodyWinError = 0;
        if (! ReadBody (r.req, 4096, res.body, res.error, cancel, bodyCancelled, bodyWinError))
        {
            res.body.clear ();
            if (bodyCancelled)
            {
                res.cancelled = true;
                return res;
            }
        }
        res.error = L"HTTP " + std::to_wstring (res.status);
        return res;
    }
    if (! ReadBody (r.req, maxBytes, res.body, res.error, cancel, res.cancelled, res.winError))
        return res;
    res.ok = true;
    return res;
}

Result GetWithPolicyLimit (const std::wstring& url, const std::wstring& headers, size_t maxBytes,
                           const RedirectPolicy& policy, const CancelToken* cancel, int receiveTimeoutMs,
                           int connectTimeoutMs)
{
    Result res;
    Request r;
    if (! Open (r, L"GET", url, headers, nullptr, 0, policy, cancel, receiveTimeoutMs, res.error, res.cancelled,
                connectTimeoutMs))
    {
        res.winError = r.winError;
        return res;
    }
    res.status = StatusCode (r.req);
    res.finalUrl = r.finalUrl;
    res.rawHeaders = RawHeaders (r.req);
    if (res.status != 200)
    {
        bool bodyCancelled = false;
        int bodyWinError = 0;
        if (! ReadBody (r.req, 4096, res.body, res.error, cancel, bodyCancelled, bodyWinError))
        {
            res.body.clear ();
            if (bodyCancelled)
            {
                res.cancelled = true;
                return res;
            }
        }
        res.error = L"HTTP " + std::to_wstring (res.status);
        return res;
    }
    bool tooLarge = false;
    if (! ReadBodyLimited (r.req, maxBytes, res.body, res.error, cancel, res.cancelled, res.winError, tooLarge))
    {
        res.body.clear ();
        return res;
    }
    res.ok = true;
    return res;
}

StreamResult GetStream (const std::wstring& url, const std::wstring& headers, size_t maxBytes,
                        const RedirectPolicy& policy,
                        const std::function<bool (const char* data, size_t len, uint64_t got, uint64_t total)>& onChunk,
                        const CancelToken* cancel, int receiveTimeoutMs, int connectTimeoutMs)
{
    StreamResult res;
    Request r;
    std::wstring err;
    bool cancelled = false;
    if (! Open (r, L"GET", url, headers, nullptr, 0, policy, cancel, receiveTimeoutMs, err, cancelled,
                connectTimeoutMs))
    {
        res.cancelled = cancelled;
        res.winError = r.winError;
        res.error = err;
        return res;
    }
    res.status = StatusCode (r.req);
    res.finalUrl = r.finalUrl;
    res.contentLength = ContentLength (r.req);
    if (res.status != 200)
    {
        res.error = L"HTTP " + std::to_wstring (res.status);
        return res;
    }
    std::vector<char> chunk (65536);
    uint64_t got = 0;
    while (true)
    {
        if (Cancelled (cancel))
        {
            res.cancelled = true;
            res.error = L"已取消";
            return res;
        }
        DWORD avail = 0;
        if (! WinHttpQueryDataAvailable (r.req, &avail))
        {
            if (Cancelled (cancel))
            {
                res.cancelled = true;
                res.error = L"已取消";
            }
            else
            {
                res.winError = static_cast<int> (GetLastError ());
                res.error = L"读取响应失败：" + ErrorText (static_cast<DWORD> (res.winError));
            }
            return res;
        }
        if (avail == 0)
            break;
        const DWORD want = avail > chunk.size () ? static_cast<DWORD> (chunk.size ()) : avail;
        DWORD read = 0;
        if (! WinHttpReadData (r.req, chunk.data (), want, &read))
        {
            if (Cancelled (cancel))
            {
                res.cancelled = true;
                res.error = L"已取消";
            }
            else
            {
                res.winError = static_cast<int> (GetLastError ());
                res.error = L"读取响应失败：" + ErrorText (static_cast<DWORD> (res.winError));
            }
            return res;
        }
        if (read == 0)
            break;
        if (maxBytes != 0 && got + read > maxBytes)
        {
            res.error = L"响应内容超过大小上限（" + std::to_wstring (maxBytes) + L" 字节）";
            return res;
        }
        got += read;
        if (onChunk && ! onChunk (chunk.data (), read, got, res.contentLength))
        {
            if (Cancelled (cancel))
            {
                res.cancelled = true;
                res.error = L"已取消";
            }
            else
            {
                res.error = L"写入已中止";
            }
            return res;
        }
        if (Cancelled (cancel))
        {
            res.cancelled = true;
            res.error = L"已取消";
            return res;
        }
    }
    if (res.contentLength != 0 && got != res.contentLength)
    {
        res.error = L"下载不完整：" + std::to_wstring (got) + L" / " + std::to_wstring (res.contentLength) +
                    L" 字节";
        return res;
    }
    res.bytes = got;
    res.ok = true;
    return res;
}

Result Get (const std::wstring& url, const std::wstring& headers, size_t maxBytes, bool followRedirects,
            const CancelToken* cancel, int receiveTimeoutMs)
{
    const RedirectPolicy policy = followRedirects ? SafeRedirectPolicy () : RedirectPolicy ();
    return GetWithPolicy (url, headers, maxBytes, policy, cancel, receiveTimeoutMs);
}

Result PostForm (const std::wstring& url, const std::wstring& headers, const std::string& body, size_t maxBytes,
                 const CancelToken* cancel, int receiveTimeoutMs)
{
    Result res;
    Request r;
    if (! Open (r, L"POST", url, headers, body.data (), static_cast<DWORD> (body.size ()), ApiRedirectPolicy (),
                cancel, receiveTimeoutMs, res.error, res.cancelled))
    {
        res.winError = r.winError;
        return res;
    }
    res.status = StatusCode (r.req);
    res.finalUrl = r.finalUrl;
    res.rawHeaders = RawHeaders (r.req);
    if (res.status != 200)
    {
        bool bodyCancelled = false;
        int bodyWinError = 0;
        if (! ReadBody (r.req, 4096, res.body, res.error, cancel, bodyCancelled, bodyWinError))
        {
            res.body.clear ();
            if (bodyCancelled)
            {
                res.cancelled = true;
                return res;
            }
        }
        res.error = L"HTTP " + std::to_wstring (res.status);
        return res;
    }
    if (! ReadBody (r.req, maxBytes, res.body, res.error, cancel, res.cancelled, res.winError))
        return res;
    res.ok = true;
    return res;
}

std::wstring ResolveFinalUrl (const std::wstring& url, const std::wstring& headers, std::wstring* error,
                              const CancelToken* cancel)
{
    Request r;
    std::wstring err;
    bool cancelled = false;
    if (! Open (r, L"GET", url, headers, nullptr, 0, HttpsOnlyRedirectPolicy (), cancel, 0, err, cancelled))
    {
        if (error)
            *error = err;
        return {};
    }
    const int status = StatusCode (r.req);
    if (status >= 400)
    {
        if (error)
            *error = L"HTTP " + std::to_wstring (status);
        return {};
    }
    if (IsRedirectStatus (status))
    {
        if (error)
            *error = L"未取得跳转后的地址";
        return {};
    }
    if (r.finalUrl.empty () && error)
        *error = L"未取得跳转后的地址";
    return r.finalUrl;
}

DownloadResult Download (const std::wstring& url, const std::wstring& headers, const std::wstring& destPath,
                         const std::wstring& expectedMd5,
                         const std::function<void (uint64_t got, uint64_t total)>& progress,
                         const CancelToken* cancel, uint64_t expectedSize)
{
    DownloadResult res;
    std::error_code ec;
    const std::filesystem::path dest (destPath);
    if (dest.has_parent_path ())
        std::filesystem::create_directories (dest.parent_path (), ec);

    const std::wstring partPath = destPath + L".part";
    HANDLE file = CreateFileW (partPath.c_str (), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                               nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        const DWORD openError = GetLastError ();
        res.errorCategory = L"io";
        res.errorDetail = L"open=" + std::to_wstring (openError);
        res.error = L"无法写入缓存文件：错误码 " + std::to_wstring (openError);
        return res;
    }

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider (&hAlg, BCRYPT_MD5_ALGORITHM, nullptr, 0) >= 0)
        BCryptCreateHash (hAlg, &hHash, nullptr, 0, nullptr, 0, 0);

    auto cleanup = [&] () {
        if (hHash)
            BCryptDestroyHash (hHash);
        if (hAlg)
            BCryptCloseAlgorithmProvider (hAlg, 0);
        CloseHandle (file);
    };
    auto fail = [&res, &partPath] (const wchar_t* category, const std::wstring& detail, const std::wstring& error) {
        res.errorCategory = category;
        res.errorDetail = detail;
        res.error = error;
        // Every failure (including size/MD5 verification) discards the ".part" fragment.
        DeleteFileW (partPath.c_str ());
        return res;
    };

    Request r;
    if (! Open (r, L"GET", url, headers, nullptr, 0, SafeRedirectPolicy (), cancel, 0, res.error, res.cancelled))
    {
        cleanup ();
        DeleteFileW (partPath.c_str ());
        if (res.cancelled)
            return fail (L"cancel", L"stage=download", L"已取消");
        if (r.winError == static_cast<int> (ERROR_WINHTTP_TIMEOUT))
            return fail (L"timeout", L"winerror=" + std::to_wstring (r.winError), res.error);
        if (r.winError != 0)
            return fail (L"network", L"winerror=" + std::to_wstring (r.winError), res.error);
        return fail (L"network", L"stage=download", res.error);
    }
    const int status = StatusCode (r.req);
    res.status = status;
    if (status != 200)
    {
        cleanup ();
        DeleteFileW (partPath.c_str ());
        if (Cancelled (cancel))
        {
            res.cancelled = true;
            return fail (L"cancel", L"stage=download", L"已取消");
        }
        return fail (L"http", L"http=" + std::to_wstring (status), L"下载失败：HTTP " + std::to_wstring (status));
    }

    const uint64_t total = ContentLength (r.req);
    std::vector<char> chunk (65536);
    uint64_t got = 0;
    int readWinError = 0;
    while (true)
    {
        if (Cancelled (cancel))
        {
            res.cancelled = true;
            cleanup ();
            DeleteFileW (partPath.c_str ());
            return fail (L"cancel", L"stage=download", L"已取消");
        }
        DWORD avail = 0;
        if (! WinHttpQueryDataAvailable (r.req, &avail))
        {
            if (Cancelled (cancel))
            {
                res.cancelled = true;
                res.error = L"已取消";
            }
            else
            {
                readWinError = static_cast<int> (GetLastError ());
                res.error = L"下载中断：" + ErrorText (static_cast<DWORD> (readWinError));
            }
            break;
        }
        if (avail == 0)
            break;
        const DWORD want = avail > chunk.size () ? static_cast<DWORD> (chunk.size ()) : avail;
        DWORD read = 0;
        if (! WinHttpReadData (r.req, chunk.data (), want, &read))
        {
            if (Cancelled (cancel))
            {
                res.cancelled = true;
                res.error = L"已取消";
            }
            else
            {
                readWinError = static_cast<int> (GetLastError ());
                res.error = L"下载中断：" + ErrorText (static_cast<DWORD> (readWinError));
            }
            break;
        }
        if (read == 0)
            break;
        DWORD written = 0;
        if (! WriteFile (file, chunk.data (), read, &written, nullptr) || written != read)
        {
            const DWORD writeError = GetLastError ();
            res.errorCategory = L"io";
            res.errorDetail = L"write=" + std::to_wstring (writeError);
            res.error = L"写入缓存文件失败：错误码 " + std::to_wstring (writeError);
            break;
        }
        if (hHash)
            BCryptHashData (hHash, reinterpret_cast<PUCHAR> (chunk.data ()), read, 0);
        got += read;
        if (progress)
            progress (got, total);
    }

    if (hHash)
    {
        uint8_t digest[16] = {};
        if (BCryptFinishHash (hHash, digest, sizeof digest, 0) >= 0)
            res.md5 = HexLower (digest, sizeof digest);
    }
    cleanup ();

    if (! res.error.empty ())
    {
        DeleteFileW (partPath.c_str ());
        if (res.cancelled)
            return fail (L"cancel", L"stage=download", L"已取消");
        if (! res.errorCategory.empty ())
            return res;
        if (readWinError == static_cast<int> (ERROR_WINHTTP_TIMEOUT))
            return fail (L"timeout", L"winerror=" + std::to_wstring (readWinError), res.error);
        if (readWinError != 0)
            return fail (L"network", L"winerror=" + std::to_wstring (readWinError), res.error);
        return fail (L"interrupted", L"stage=download", res.error);
    }
    if (total != 0 && got != total)
        return fail (L"size", L"incomplete=" + std::to_wstring (got) + L"/" + std::to_wstring (total),
                     L"下载不完整：" + std::to_wstring (got) + L" / " + std::to_wstring (total) + L" 字节");
    if (expectedSize != 0 && got != expectedSize)
        return fail (L"size", L"size=" + std::to_wstring (expectedSize) + L"/" + std::to_wstring (got),
                     L"下载大小不符：期望 " + std::to_wstring (expectedSize) + L"，实际 " + std::to_wstring (got) +
                         L" 字节");
    if (got == 0)
        return fail (L"empty", L"size=0", L"下载结果为空");
    if (! expectedMd5.empty ())
    {
        // Same normalisation as the cache-hit check (trim + lower-case). Only a 32-char hex value
        // is echoed into the diagnostic detail so a malformed server md5 cannot break the log line.
        const std::wstring expected = Text::ToLower (Text::Trim (expectedMd5));
        if (expected != res.md5)
        {
            const std::wstring shown = IsMd5Hex (expected) ? expected : std::wstring (L"invalid");
            return fail (L"md5", L"md5=" + shown + L"/" + res.md5,
                         L"MD5 校验失败：期望 " + shown + L"，实际 " + res.md5);
        }
    }
    if (! MoveFileExW (partPath.c_str (), destPath.c_str (), MOVEFILE_REPLACE_EXISTING))
    {
        const DWORD moveError = GetLastError ();
        return fail (L"move", L"move=" + std::to_wstring (moveError),
                     L"移动缓存文件失败：错误码 " + std::to_wstring (moveError));
    }
    res.bytes = got;
    res.ok = true;
    return res;
}

std::wstring Md5File (const std::wstring& path)
{
    HANDLE file = CreateFileW (path.c_str (), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return {};
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    std::wstring out;
    if (BCryptOpenAlgorithmProvider (&hAlg, BCRYPT_MD5_ALGORITHM, nullptr, 0) >= 0 &&
        BCryptCreateHash (hAlg, &hHash, nullptr, 0, nullptr, 0, 0) >= 0)
    {
        std::vector<char> chunk (65536);
        DWORD read = 0;
        bool ok = true;
        while (ReadFile (file, chunk.data (), static_cast<DWORD> (chunk.size ()), &read, nullptr) && read > 0)
            BCryptHashData (hHash, reinterpret_cast<PUCHAR> (chunk.data ()), read, 0);
        if (! ok)
            out.clear ();
        else
        {
            uint8_t digest[16] = {};
            if (BCryptFinishHash (hHash, digest, sizeof digest, 0) >= 0)
                out = HexLower (digest, sizeof digest);
        }
    }
    if (hHash)
        BCryptDestroyHash (hHash);
    if (hAlg)
        BCryptCloseAlgorithmProvider (hAlg, 0);
    CloseHandle (file);
    return out;
}

std::string Md5Bytes (const void* data, size_t len)
{
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    std::string out;
    if (BCryptOpenAlgorithmProvider (&hAlg, BCRYPT_MD5_ALGORITHM, nullptr, 0) >= 0 &&
        BCryptCreateHash (hAlg, &hHash, nullptr, 0, nullptr, 0, 0) >= 0)
    {
        BCryptHashData (hHash, reinterpret_cast<PUCHAR> (const_cast<void*> (data)), static_cast<ULONG> (len), 0);
        uint8_t digest[16] = {};
        if (BCryptFinishHash (hHash, digest, sizeof digest, 0) >= 0)
            out = Text::ToUtf8 (HexLower (digest, sizeof digest));
    }
    if (hHash)
        BCryptDestroyHash (hHash);
    if (hAlg)
        BCryptCloseAlgorithmProvider (hAlg, 0);
    return out;
}

std::wstring SetCookieValue (const Result& result, const wchar_t* name)
{
    const std::wstring wanted = Text::ToLower (name);
    const std::wstring& raw = result.rawHeaders;
    size_t pos = 0;
    while (pos < raw.size ())
    {
        const size_t lineEnd = raw.find (L"\r\n", pos);
        const size_t end = lineEnd == std::wstring::npos ? raw.size () : lineEnd;
        const std::wstring line = raw.substr (pos, end - pos);
        pos = end + 2;
        if (Text::ToLower (line).compare (0, 11, L"set-cookie:") != 0)
            continue;
        std::wstring pair = line.substr (11);
        const size_t semi = pair.find (L';');
        if (semi != std::wstring::npos)
            pair.resize (semi);
        pair = Text::Trim (pair);
        const size_t eq = pair.find (L'=');
        if (eq == std::wstring::npos)
            continue;
        if (Text::ToLower (Text::Trim (pair.substr (0, eq))) == wanted)
            return Text::Trim (pair.substr (eq + 1));
    }
    return {};
}

} // namespace Netmusic::Http
