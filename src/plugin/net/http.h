// Thin WinHTTP wrapper: buffered GET/POST (form), redirect following and file download.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace Netmusic::Http {

struct Result
{
    bool ok = false; // transport + HTTP status 200
    bool cancelled = false;
    int status = 0;
    std::string body;
    std::wstring finalUrl;
    std::wstring rawHeaders; // raw response headers (CRLF separated), includes every Set-Cookie line
    std::wstring error;
};

// Cooperative cancellation shared between the worker thread running a WinHTTP call and the
// UI thread that aborts it. Cancel() closes the request handle currently registered by the
// transport at most once; the transport only closes a handle when Cancel() has not taken
// ownership of it, so a handle is never closed twice nor touched after a possible reuse.
// Cancel() wakes WaitCancelled() and aborts a blocked connect/send/receive promptly.
class CancelToken
{
public:
    CancelToken () = default;
    CancelToken (const CancelToken&) = delete;
    CancelToken& operator= (const CancelToken&) = delete;

    void Cancel ();
    bool Cancelled () const { return cancelled_.load (std::memory_order_acquire); }
    // Sleeps up to waitMs in short slices; returns true as soon as Cancel() was called.
    bool WaitCancelled (int waitMs) const;

    // Transport-internal: registers / releases the active request handle of this token.
    // One token carries at most one active request at a time (each transport call owns its
    // own token or completes before the next call); Attach returns false when the token was
    // already cancelled.
    bool AttachRequestHandle (void* handle) const;
    // Returns true when the caller still owns the handle and must close it, false when
    // Cancel() already closed it.
    bool ReleaseRequestHandle (void* handle) const;

private:
    mutable std::mutex mutex_;
    std::atomic<bool> cancelled_ {false};
    mutable void* activeRequest_ = nullptr; // HINTERNET guarded by mutex_
};

// Value of the first "<name>=..." pair on a Set-Cookie response header line (empty when absent).
std::wstring SetCookieValue (const Result& result, const wchar_t* name);

std::wstring UserAgent ();

// Buffered GET. When followRedirects is false the redirect itself is returned (status 3xx).
// receiveTimeoutMs <= 0 uses the default receive timeout (15 s).
Result Get (const std::wstring& url, const std::wstring& headers, size_t maxBytes, bool followRedirects = true,
            const CancelToken* cancel = nullptr, int receiveTimeoutMs = 0);

// Buffered POST with Content-Type: application/x-www-form-urlencoded.
Result PostForm (const std::wstring& url, const std::wstring& headers, const std::string& body, size_t maxBytes,
                 const CancelToken* cancel = nullptr, int receiveTimeoutMs = 0);

// Resolves the final URL after following redirects without keeping the body.
std::wstring ResolveFinalUrl (const std::wstring& url, const std::wstring& headers, std::wstring* error = nullptr,
                              const CancelToken* cancel = nullptr);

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
                          const CancelToken* cancel);

// Lower-case hex MD5 of a file (empty on error).
std::wstring Md5File (const std::wstring& path);

// Lower-case hex MD5 of a memory buffer.
std::string Md5Bytes (const void* data, size_t len);

} // namespace Netmusic::Http
