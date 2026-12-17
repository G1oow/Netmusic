// Thin WinHTTP wrapper: buffered GET/POST (form), redirect following and file download.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace Netmusic::Http {

struct Result
{
    bool ok = false; // transport + HTTP status 200
    int status = 0;
    std::string body;
    std::wstring finalUrl;
    std::wstring rawHeaders; // raw response headers (CRLF separated), includes every Set-Cookie line
    std::wstring error;
};

// Value of the first "<name>=..." pair on a Set-Cookie response header line (empty when absent).
std::wstring SetCookieValue (const Result& result, const wchar_t* name);

std::wstring UserAgent ();

// Buffered GET. When followRedirects is false the redirect itself is returned (status 3xx).
Result Get (const std::wstring& url, const std::wstring& headers, size_t maxBytes, bool followRedirects = true);

// Buffered POST with Content-Type: application/x-www-form-urlencoded.
Result PostForm (const std::wstring& url, const std::wstring& headers, const std::string& body, size_t maxBytes);

// Resolves the final URL after following redirects without keeping the body.
std::wstring ResolveFinalUrl (const std::wstring& url, const std::wstring& headers, std::wstring* error = nullptr);

struct DownloadResult
{
    bool ok = false;
    bool cancelled = false;
    uint64_t bytes = 0;
    std::wstring md5;
    std::wstring error;
};

// Streams url into destPath (via a temp ".part" file), verifies expectedMd5 when non-empty.
DownloadResult Download (const std::wstring& url, const std::wstring& headers, const std::wstring& destPath,
                          const std::wstring& expectedMd5,
                          const std::function<void (uint64_t got, uint64_t total)>& progress,
                          const std::atomic<bool>* cancel);

// Lower-case hex MD5 of a file (empty on error).
std::wstring Md5File (const std::wstring& path);

// Lower-case hex MD5 of a memory buffer.
std::string Md5Bytes (const void* data, size_t len);

} // namespace Netmusic::Http
