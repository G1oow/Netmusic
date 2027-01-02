// Minimal loopback HTTP test server for the test hosts (nettest / editortest).
// Pure WinSock, header-only, zero third-party dependencies. One Server listens on one
// ephemeral 127.0.0.1 port; tests create two servers to simulate two different origins.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
// Uses the Winsock 1.1 API subset (socket/bind/listen/accept/select/recv/send) so the header can
// be included after <windows.h> (the VST3 headers pull it in) without winsock2.h conflicts.
#include <winsock.h>
#include <windows.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace TestHttp {

inline void EnsureWinsock ()
{
    static std::once_flag once;
    std::call_once (once, [] () {
        WSADATA wsa {};
        WSAStartup (MAKEWORD (2, 2), &wsa);
    });
}

struct Request
{
    std::string method;
    std::string target; // path + query
    std::vector<std::pair<std::string, std::string>> headers; // header names lower-case
    std::string body;

    std::string Header (const std::string& name) const
    {
        std::string lower = name;
        for (char& c : lower)
            c = static_cast<char> (std::tolower (static_cast<unsigned char> (c)));
        for (const auto& kv : headers)
            if (kv.first == lower)
                return kv.second;
        return {};
    }
};

struct Response
{
    int status = 200;
    std::string contentType = "application/json; charset=utf-8";
    std::string body;
    std::vector<std::string> setCookies; // raw "Name=Value; Path=/" cookie values
    std::string location;                // Location header (302 etc.)
    bool hang = false;                   // accept the request and never respond until stopped
    int delayMs = 0;                     // delay before answering
    int chunkSize = 0;                   // > 0 with chunkDelayMs > 0: send the body in paced chunks
    int chunkDelayMs = 0;                // delay between paced body chunks (lets a client cancel mid-stream)
};

class Server
{
public:
    Server () = default;
    ~Server () { Stop (); }
    Server (const Server&) = delete;
    Server& operator= (const Server&) = delete;

    bool Start ()
    {
        if (listenSock_ != INVALID_SOCKET)
            return true;
        EnsureWinsock ();
        SOCKET s = socket (AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET)
            return false;
        sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl (INADDR_LOOPBACK);
        addr.sin_port = htons (0);
        if (bind (s, reinterpret_cast<sockaddr*> (&addr), sizeof addr) != 0)
        {
            closesocket (s);
            return false;
        }
        if (listen (s, SOMAXCONN) != 0)
        {
            closesocket (s);
            return false;
        }
        sockaddr_in bound {};
        int len = sizeof bound;
        if (getsockname (s, reinterpret_cast<sockaddr*> (&bound), &len) != 0)
        {
            closesocket (s);
            return false;
        }
        port_ = ntohs (bound.sin_port);
        listenSock_ = s;
        stop_ = false;
        acceptThread_ = std::thread ([this] () { AcceptLoop (); });
        return true;
    }

    void Stop ()
    {
        stop_ = true;
        // Let the accept loop observe stop_ and exit before closing the listening socket.
        if (acceptThread_.joinable ())
            acceptThread_.join ();
        if (listenSock_ != INVALID_SOCKET)
        {
            closesocket (listenSock_);
            listenSock_ = INVALID_SOCKET;
        }
        {
            std::lock_guard<std::mutex> lk (clientMutex_);
            for (SOCKET cs : activeClients_)
                shutdown (cs, 2); // SD_BOTH (winsock.h omits it)
        }
        for (auto& t : clientThreads_)
            if (t.joinable ())
                t.join ();
        clientThreads_.clear ();
        activeClients_.clear ();
    }

    int Port () const { return port_; }

    std::wstring BaseUrl () const
    {
        return L"http://127.0.0.1:" + std::to_wstring (port_);
    }

    // First route whose prefix matches the request target (path + query) wins.
    void Route (const std::string& pathPrefix, Response resp)
    {
        RouteSequence (pathPrefix, {std::move (resp)});
    }

    // Responds with the next scripted response; the last one repeats.
    void RouteSequence (const std::string& pathPrefix, std::vector<Response> seq)
    {
        std::lock_guard<std::mutex> lk (routeMutex_);
        RouteEntry entry;
        entry.prefix = pathPrefix;
        entry.responses = std::move (seq);
        routes_.push_back (std::move (entry));
    }

    // Replaces an existing route with the same prefix (or appends a new one) and resets its
    // sequence cursor. Lets one loopback server serve different scripted bodies across scenarios.
    void SetRoute (const std::string& pathPrefix, Response resp)
    {
        SetRouteSequence (pathPrefix, {std::move (resp)});
    }

    void SetRouteSequence (const std::string& pathPrefix, std::vector<Response> seq)
    {
        std::lock_guard<std::mutex> lk (routeMutex_);
        for (auto& r : routes_)
        {
            if (r.prefix != pathPrefix)
                continue;
            r.responses = std::move (seq);
            r.next = 0;
            return;
        }
        RouteEntry entry;
        entry.prefix = pathPrefix;
        entry.responses = std::move (seq);
        routes_.push_back (std::move (entry));
    }
    std::vector<Request> Requests () const
    {
        std::lock_guard<std::mutex> lk (requestMutex_);
        return requests_;
    }

    void ClearRequests ()
    {
        std::lock_guard<std::mutex> lk (requestMutex_);
        requests_.clear ();
    }

private:
    struct RouteEntry
    {
        std::string prefix;
        std::vector<Response> responses;
        size_t next = 0;
    };

    void AcceptLoop ()
    {
        while (! stop_.load ())
        {
            fd_set fds;
            FD_ZERO (&fds);
            FD_SET (listenSock_, &fds);
            timeval tv {0, 50000};
            const int n = select (0, &fds, nullptr, nullptr, &tv);
            if (stop_.load ())
                break;
            if (n <= 0)
                continue;
            SOCKET c = accept (listenSock_, nullptr, nullptr);
            if (c == INVALID_SOCKET)
                continue;
            {
                std::lock_guard<std::mutex> lk (clientMutex_);
                activeClients_.push_back (c);
                clientThreads_.emplace_back ([this, c] () { HandleClient (c); });
            }
        }
    }

    static std::string Lower (std::string s)
    {
        for (char& c : s)
            c = static_cast<char> (std::tolower (static_cast<unsigned char> (c)));
        return s;
    }

    static std::string Trim (std::string s)
    {
        while (! s.empty () && (s.front () == ' ' || s.front () == '\t'))
            s.erase (s.begin ());
        while (! s.empty () && (s.back () == ' ' || s.back () == '\t' || s.back () == '\r'))
            s.pop_back ();
        return s;
    }

    Response Pick (const std::string& target)
    {
        std::lock_guard<std::mutex> lk (routeMutex_);
        for (auto& r : routes_)
        {
            if (target.compare (0, r.prefix.size (), r.prefix) != 0)
                continue;
            if (r.responses.empty ())
                break;
            const size_t idx = r.next < r.responses.size () ? r.next : r.responses.size () - 1;
            Response resp = r.responses[idx];
            if (r.next + 1 < r.responses.size ())
                ++r.next;
            return resp;
        }
        Response missing;
        missing.status = 404;
        missing.body = "{\"error\":\"no route\"}";
        return missing;
    }

    void HandleClient (SOCKET c)
    {
        DWORD timeout = 4000;
        setsockopt (c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*> (&timeout), sizeof timeout);

        std::string data;
        char buf[4096];
        size_t headerEnd = std::string::npos;
        while (! stop_.load ())
        {
            const int n = recv (c, buf, static_cast<int> (sizeof buf), 0);
            if (n <= 0)
                break;
            data.append (buf, static_cast<size_t> (n));
            headerEnd = data.find ("\r\n\r\n");
            if (headerEnd != std::string::npos)
                break;
            if (data.size () > (1u << 20))
                break;
        }
        if (stop_.load () || headerEnd == std::string::npos)
        {
            Finish (c);
            return;
        }

        Request req;
        size_t lineEnd = data.find ("\r\n");
        if (lineEnd == std::string::npos)
            lineEnd = headerEnd;
        const std::string requestLine = data.substr (0, lineEnd);
        const size_t sp1 = requestLine.find (' ');
        const size_t sp2 = sp1 == std::string::npos ? std::string::npos : requestLine.find (' ', sp1 + 1);
        if (sp1 != std::string::npos)
        {
            req.method = requestLine.substr (0, sp1);
            req.target = requestLine.substr (sp1 + 1, sp2 == std::string::npos ? std::string::npos : sp2 - sp1 - 1);
        }
        size_t pos = lineEnd + 2;
        while (pos < headerEnd)
        {
            size_t eol = data.find ("\r\n", pos);
            if (eol == std::string::npos || eol > headerEnd)
                eol = headerEnd;
            const std::string line = data.substr (pos, eol - pos);
            pos = eol + 2;
            const size_t colon = line.find (':');
            if (colon == std::string::npos)
                continue;
            req.headers.emplace_back (Lower (Trim (line.substr (0, colon))), Trim (line.substr (colon + 1)));
        }
        size_t contentLength = 0;
        {
            const std::string cl = req.Header ("content-length");
            if (! cl.empty ())
                contentLength = static_cast<size_t> (std::strtoull (cl.c_str (), nullptr, 10));
        }
        const size_t bodyStart = headerEnd + 4;
        while (data.size () < bodyStart + contentLength && ! stop_.load ())
        {
            const int n = recv (c, buf, static_cast<int> (sizeof buf), 0);
            if (n <= 0)
                break;
            data.append (buf, static_cast<size_t> (n));
        }
        if (data.size () > bodyStart)
        {
            size_t take = data.size () - bodyStart;
            if (contentLength > 0 && take > contentLength)
                take = contentLength;
            req.body = data.substr (bodyStart, take);
        }
        {
            std::lock_guard<std::mutex> lk (requestMutex_);
            requests_.push_back (req);
        }

        const Response resp = Pick (req.target);
        if (resp.hang)
        {
            // Hold the connection open without answering until the server stops.
            const ULONGLONG start = GetTickCount64 ();
            while (! stop_.load () && GetTickCount64 () - start < 60000)
                Sleep (20);
            Finish (c);
            return;
        }
        if (resp.delayMs > 0)
        {
            int left = resp.delayMs;
            while (left > 0 && ! stop_.load ())
            {
                const int step = left > 20 ? 20 : left;
                Sleep (static_cast<DWORD> (step));
                left -= step;
            }
        }
        if (stop_.load ())
        {
            Finish (c);
            return;
        }

        const char* reason = "OK";
        if (resp.status == 302)
            reason = "Found";
        else if (resp.status == 404)
            reason = "Not Found";
        else if (resp.status == 500)
            reason = "Internal Server Error";
        std::string out = "HTTP/1.1 " + std::to_string (resp.status) + " " + reason + "\r\n";
        out += "Content-Type: " + resp.contentType + "\r\n";
        out += "Content-Length: " + std::to_string (resp.body.size ()) + "\r\n";
        out += "Connection: close\r\n";
        if (! resp.location.empty ())
            out += "Location: " + resp.location + "\r\n";
        for (const auto& cookie : resp.setCookies)
            out += "Set-Cookie: " + cookie + "\r\n";
        out += "\r\n";
        if (resp.chunkSize > 0 && resp.chunkDelayMs > 0 && ! resp.body.empty ())
        {
            // Headers first, then the body in paced chunks so a client can abort mid-download.
            size_t sentHead = 0;
            while (sentHead < out.size ())
            {
                const int n = send (c, out.data () + sentHead, static_cast<int> (out.size () - sentHead), 0);
                if (n <= 0)
                    break;
                sentHead += static_cast<size_t> (n);
            }
            size_t sentBody = 0;
            while (sentBody < resp.body.size () && ! stop_.load ())
            {
                const size_t take = static_cast<size_t> (resp.chunkSize) < resp.body.size () - sentBody
                                        ? static_cast<size_t> (resp.chunkSize)
                                        : resp.body.size () - sentBody;
                size_t chunkSent = 0;
                bool sendOk = true;
                while (chunkSent < take)
                {
                    const int n = send (c, resp.body.data () + sentBody + chunkSent,
                                        static_cast<int> (take - chunkSent), 0);
                    if (n <= 0)
                    {
                        sendOk = false;
                        break;
                    }
                    chunkSent += static_cast<size_t> (n);
                }
                if (! sendOk)
                    break;
                sentBody += take;
                int left = resp.chunkDelayMs;
                while (left > 0 && ! stop_.load ())
                {
                    const int step = left > 10 ? 10 : left;
                    Sleep (static_cast<DWORD> (step));
                    left -= step;
                }
            }
            Finish (c);
            return;
        }
        out += resp.body;
        size_t sent = 0;
        while (sent < out.size ())
        {
            const int n = send (c, out.data () + sent, static_cast<int> (out.size () - sent), 0);
            if (n <= 0)
                break;
            sent += static_cast<size_t> (n);
        }
        Finish (c);
    }

    void Finish (SOCKET c)
    {
        // Unregister before closing so Stop() never shuts down an already-closed (possibly reused) handle.
        {
            std::lock_guard<std::mutex> lk (clientMutex_);
            for (size_t i = 0; i < activeClients_.size (); ++i)
            {
                if (activeClients_[i] == c)
                {
                    activeClients_.erase (activeClients_.begin () + static_cast<std::ptrdiff_t> (i));
                    break;
                }
            }
        }
        closesocket (c);
    }

    SOCKET listenSock_ = INVALID_SOCKET;
    int port_ = 0;
    std::atomic<bool> stop_ {false};
    std::thread acceptThread_;
    mutable std::mutex clientMutex_;
    std::vector<SOCKET> activeClients_;
    std::vector<std::thread> clientThreads_;
    mutable std::mutex routeMutex_;
    std::vector<RouteEntry> routes_;
    mutable std::mutex requestMutex_;
    std::vector<Request> requests_;
};

} // namespace TestHttp
