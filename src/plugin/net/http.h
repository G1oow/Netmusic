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
    int winError = 0; // WinHTTP/system error code of the transport failure (0 when none)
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

// Absolute http(s) URL parser shared by the redirect policy and the share-link validator:
// lower-case scheme/host, default port (80/443), no userinfo, no whitespace/control chars.
// Rejects every non-http(s) scheme.
struct UrlParts
{
    std::wstring scheme;   // "http" / "https"
    std::wstring host;     // lower-case host without brackets
    int port = 0;
    std::wstring path;     // without query/fragment
    std::wstring query;    // without '?'
    std::wstring fragment; // without '#'
};
bool ParseUrl (const std::wstring& url, UrlParts& out);

// Manual redirect policy: WinHTTP's automatic REDIRECT_POLICY_ALWAYS is never used, so every
// hop is checked before the next request is sent.
struct RedirectPolicy
{
    int maxRedirects = 0;              // 0 = do not follow; the 3xx response is returned as-is
    bool forbidHttpsDowngrade = false; // refuse https -> http redirects
    bool requireHttps = false;         // every URL of the chain (initial one included) must be https
    bool loopbackHttpOnly = false;     // every http:// URL of the chain must target a loopback host
};

// Named policies: API requests carry the session cookie, so they must never downgrade to
// http; short-link resolution only follows https redirects; downloads/covers (no cookie)
// follow plain redirects.
RedirectPolicy SafeRedirectPolicy ();      // {5, false, false}
RedirectPolicy ApiRedirectPolicy ();       // {5, true, false}
RedirectPolicy HttpsOnlyRedirectPolicy (); // {5, true, true}

// One redirect hop decision (exposed for tests). crossOrigin is true when scheme, host or
// port changes; the caller then strips Cookie/Authorization headers before the next hop.
enum class RedirectAction
{
    Follow,
    Refuse,
};
struct RedirectCheck
{
    RedirectAction action = RedirectAction::Refuse;
    bool crossOrigin = false;
    std::wstring target; // absolute target URL
    std::wstring reason; // human-readable refusal reason
};
RedirectCheck CheckRedirect (const std::wstring& currentUrl, const std::wstring& location,
                             const RedirectPolicy& policy);

// Buffered GET. When followRedirects is false the redirect itself is returned (status 3xx).
// followRedirects=true uses SafeRedirectPolicy() (cross-origin strips Cookie, https -> http is
// NOT refused), which is fine for cookie-less fetches such as cover downloads. Callers that
// attach a session Cookie header must use GetWithPolicy(..., ApiRedirectPolicy()).
// receiveTimeoutMs <= 0 uses the default receive timeout (15 s).
Result Get (const std::wstring& url, const std::wstring& headers, size_t maxBytes, bool followRedirects = true,
            const CancelToken* cancel = nullptr, int receiveTimeoutMs = 0);

// Same as Get with an explicit manual redirect policy.
Result GetWithPolicy (const std::wstring& url, const std::wstring& headers, size_t maxBytes,
                      const RedirectPolicy& policy, const CancelToken* cancel = nullptr, int receiveTimeoutMs = 0);

// Buffered POST with Content-Type: application/x-www-form-urlencoded. Redirects are followed
// with ApiRedirectPolicy(): cross-origin hops drop the Cookie header, https -> http is refused.
Result PostForm (const std::wstring& url, const std::wstring& headers, const std::string& body, size_t maxBytes,
                 const CancelToken* cancel = nullptr, int receiveTimeoutMs = 0);

// Resolves the final URL after following up to 5 https-only redirects without keeping the body.
std::wstring ResolveFinalUrl (const std::wstring& url, const std::wstring& headers, std::wstring* error = nullptr,
                              const CancelToken* cancel = nullptr);

struct DownloadResult
{
    bool ok = false;
    bool cancelled = false;
    uint64_t bytes = 0;
    std::wstring md5;
    std::wstring error;
    // Secret-free diagnostics for the failure log: category is one of cancel | timeout | network |
    // http | io | interrupted | incomplete | empty | size | md5 | move; detail is a short summary
    // such as "http=404", "md5=<expected>/<actual>" or "size=<expected>/<actual>".
    std::wstring errorCategory;
    std::wstring errorDetail;
    int status = 0; // HTTP status of the download response (0 when the request never got a response)
};

// Streams url into destPath (via a temp ".part" file), verifies expectedMd5 when non-empty and
// expectedSize when non-zero, and only then moves the completed file into place (atomic rename).
// Any failure or cancellation removes the ".part" file.
DownloadResult Download (const std::wstring& url, const std::wstring& headers, const std::wstring& destPath,
                          const std::wstring& expectedMd5,
                          const std::function<void (uint64_t got, uint64_t total)>& progress,
                          const CancelToken* cancel, uint64_t expectedSize = 0);

// Streams a GET response body in chunks instead of buffering it (used by the in-plugin updater).
// Manual redirects follow |policy|; maxBytes caps the total body size (0 = unlimited) and fails
// when exceeded. onChunk returns false to abort: treated as cancelled when the token is set,
// otherwise as an aborted write. contentLength is the advertised Content-Length (0 when absent).
struct StreamResult
{
    bool ok = false;
    bool cancelled = false;
    int status = 0;
    uint64_t bytes = 0;
    uint64_t contentLength = 0;
    std::wstring finalUrl;
    std::wstring error;
    int winError = 0;
};
StreamResult GetStream (const std::wstring& url, const std::wstring& headers, size_t maxBytes,
                        const RedirectPolicy& policy,
                        const std::function<bool (const char* data, size_t len, uint64_t got, uint64_t total)>& onChunk,
                        const CancelToken* cancel = nullptr, int receiveTimeoutMs = 0, int connectTimeoutMs = 0);

// Same as GetWithPolicy but fails (instead of silently truncating) when the body exceeds maxBytes,
// and accepts an explicit connect timeout (0 = default).
Result GetWithPolicyLimit (const std::wstring& url, const std::wstring& headers, size_t maxBytes,
                           const RedirectPolicy& policy, const CancelToken* cancel = nullptr,
                           int receiveTimeoutMs = 0, int connectTimeoutMs = 0);

// Lower-case hex MD5 of a file (empty on error).
std::wstring Md5File (const std::wstring& path);

// Lower-case hex MD5 of a memory buffer.
std::string Md5Bytes (const void* data, size_t len);

} // namespace Netmusic::Http
