#include "http.h"
#include "text.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>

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

// Opens session/connection/request, sends the request and waits for the response headers.
bool Open (Request& r, const wchar_t* verb, const std::wstring& url, const std::wstring& headers, const void* body,
           DWORD bodyLen, bool followRedirects, const CancelToken* cancel, int receiveTimeoutMs, std::wstring& err,
           bool& cancelled)
{
    cancelled = false;
    if (Cancelled (cancel))
    {
        cancelled = true;
        err = L"已取消";
        return false;
    }
    HINTERNET session = WinHttpOpen (L"NetmusicVST/0.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (! session)
        session = WinHttpOpen (L"NetmusicVST/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (! session)
    {
        err = L"网络初始化失败：" + ErrorText (GetLastError ());
        return false;
    }
    r.session = Handle (session);
    const int recvMs = receiveTimeoutMs > 0 ? receiveTimeoutMs : kReceiveTimeoutMs;
    WinHttpSetTimeouts (r.session.h, kResolveTimeoutMs, kConnectTimeoutMs, kSendTimeoutMs, recvMs);

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof (uc);
    wchar_t host[256] = {};
    wchar_t path[4096] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 4095;
    if (! WinHttpCrackUrl (url.c_str (), 0, 0, &uc))
    {
        err = L"地址无法解析：" + url;
        return false;
    }
    r.conn = Handle (WinHttpConnect (r.session.h, host, uc.nPort, 0));
    if (! r.conn.h)
    {
        err = L"连接服务器失败：" + ErrorText (GetLastError ());
        return false;
    }
    const DWORD flags = uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    r.req = WinHttpOpenRequest (r.conn.h, verb, path, nullptr, WINHTTP_NO_REFERER,
                                WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (! r.req)
    {
        err = L"创建请求失败：" + ErrorText (GetLastError ());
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
    const DWORD policy = followRedirects ? WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS : WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption (r.req, WINHTTP_OPTION_REDIRECT_POLICY, const_cast<DWORD*> (&policy), sizeof (policy));
    if (! WinHttpSendRequest (r.req, headers.empty () ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str (),
                              headers.empty () ? 0 : static_cast<DWORD> (-1), const_cast<void*> (body), bodyLen,
                              bodyLen, 0))
    {
        if (Cancelled (cancel))
        {
            cancelled = true;
            err = L"已取消";
        }
        else
        {
            err = L"发送请求失败：" + ErrorText (GetLastError ());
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
            err = L"等待响应失败：" + ErrorText (GetLastError ());
        }
        return false;
    }
    return true;
}

int StatusCode (HINTERNET req)
{
    DWORD status = 0;
    DWORD len = sizeof (status);
    WinHttpQueryHeaders (req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                         &status, &len, WINHTTP_NO_HEADER_INDEX);
    return static_cast<int> (status);
}

std::wstring FinalUrl (HINTERNET req)
{
    DWORD len = 0;
    WinHttpQueryOption (req, WINHTTP_OPTION_URL, nullptr, &len);
    if (len == 0)
        return {};
    std::wstring s (len / sizeof (wchar_t), L'\0');
    if (! WinHttpQueryOption (req, WINHTTP_OPTION_URL, s.data (), &len))
        return {};
    s.resize (len / sizeof (wchar_t));
    while (! s.empty () && s.back () == L'\0')
        s.pop_back ();
    return s;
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
               bool& cancelled)
{
    cancelled = false;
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
                err = L"读取响应失败：" + ErrorText (GetLastError ());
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
                err = L"读取响应失败：" + ErrorText (GetLastError ());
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

Result Get (const std::wstring& url, const std::wstring& headers, size_t maxBytes, bool followRedirects,
            const CancelToken* cancel, int receiveTimeoutMs)
{
    Result res;
    Request r;
    if (! Open (r, L"GET", url, headers, nullptr, 0, followRedirects, cancel, receiveTimeoutMs, res.error,
                res.cancelled))
        return res;
    res.status = StatusCode (r.req);
    res.finalUrl = FinalUrl (r.req);
    res.rawHeaders = RawHeaders (r.req);
    if (res.status != 200)
    {
        bool bodyCancelled = false;
        if (! ReadBody (r.req, 4096, res.body, res.error, cancel, bodyCancelled))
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
    if (! ReadBody (r.req, maxBytes, res.body, res.error, cancel, res.cancelled))
        return res;
    res.ok = true;
    return res;
}

Result PostForm (const std::wstring& url, const std::wstring& headers, const std::string& body, size_t maxBytes,
                 const CancelToken* cancel, int receiveTimeoutMs)
{
    Result res;
    Request r;
    if (! Open (r, L"POST", url, headers, body.data (), static_cast<DWORD> (body.size ()), true, cancel,
                receiveTimeoutMs, res.error, res.cancelled))
        return res;
    res.status = StatusCode (r.req);
    res.finalUrl = FinalUrl (r.req);
    res.rawHeaders = RawHeaders (r.req);
    if (res.status != 200)
    {
        bool bodyCancelled = false;
        if (! ReadBody (r.req, 4096, res.body, res.error, cancel, bodyCancelled))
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
    if (! ReadBody (r.req, maxBytes, res.body, res.error, cancel, res.cancelled))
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
    if (! Open (r, L"GET", url, headers, nullptr, 0, true, cancel, 0, err, cancelled))
    {
        if (error)
            *error = err;
        return {};
    }
    const int status = StatusCode (r.req);
    std::wstring finalUrl = FinalUrl (r.req);
    if (status >= 400)
    {
        if (error)
            *error = L"HTTP " + std::to_wstring (status);
        return {};
    }
    if (finalUrl.empty () && error)
        *error = L"未取得跳转后的地址";
    return finalUrl;
}

DownloadResult Download (const std::wstring& url, const std::wstring& headers, const std::wstring& destPath,
                         const std::wstring& expectedMd5,
                         const std::function<void (uint64_t got, uint64_t total)>& progress,
                         const CancelToken* cancel)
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
        res.error = L"无法写入缓存文件：错误码 " + std::to_wstring (GetLastError ());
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

    Request r;
    if (! Open (r, L"GET", url, headers, nullptr, 0, true, cancel, 0, res.error, res.cancelled))
    {
        cleanup ();
        DeleteFileW (partPath.c_str ());
        return res;
    }
    const int status = StatusCode (r.req);
    if (status != 200)
    {
        if (Cancelled (cancel))
        {
            res.cancelled = true;
            res.error = L"已取消";
        }
        else
        {
            res.error = L"下载失败：HTTP " + std::to_wstring (status);
        }
        cleanup ();
        DeleteFileW (partPath.c_str ());
        return res;
    }

    const uint64_t total = ContentLength (r.req);
    std::vector<char> chunk (65536);
    uint64_t got = 0;
    while (true)
    {
        if (Cancelled (cancel))
        {
            res.cancelled = true;
            res.error = L"已取消";
            cleanup ();
            DeleteFileW (partPath.c_str ());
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
                res.error = L"下载中断：" + ErrorText (GetLastError ());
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
                res.error = L"下载中断：" + ErrorText (GetLastError ());
            }
            break;
        }
        if (read == 0)
            break;
        DWORD written = 0;
        if (! WriteFile (file, chunk.data (), read, &written, nullptr) || written != read)
        {
            res.error = L"写入缓存文件失败：错误码 " + std::to_wstring (GetLastError ());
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

    if (res.error.empty () && total != 0 && got != total)
        res.error = L"下载不完整：" + std::to_wstring (got) + L" / " + std::to_wstring (total) + L" 字节";
    if (res.error.empty () && got == 0)
        res.error = L"下载结果为空";
    if (res.error.empty () && ! expectedMd5.empty ())
    {
        std::wstring expected = Text::ToLower (expectedMd5);
        if (expected != res.md5)
            res.error = L"MD5 校验失败：期望 " + expected + L"，实际 " + res.md5;
    }
    if (! res.error.empty ())
    {
        DeleteFileW (partPath.c_str ());
        return res;
    }
    if (! MoveFileExW (partPath.c_str (), destPath.c_str (), MOVEFILE_REPLACE_EXISTING))
    {
        res.error = L"移动缓存文件失败：错误码 " + std::to_wstring (GetLastError ());
        DeleteFileW (partPath.c_str ());
        return res;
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
