// tools/setup/setup.cpp
// Netmusic 原生 Windows 安装器（零外部依赖，单文件 C++20）。
//
// setup.exe = stubBytes + payload + footer
//   payload: "NMSETUP1" + formatVersion(u32=1) + version + mode + entryCount + entries(按 relPath UTF-8 字节序严格递增)
//   footer : 56 字节 "NMEND001" + payloadOffset(u64) + payloadSize(u64) + contentSha256(32)
//
// 命令行：
//   --self-test
//   --pack --input-dir <dir> --manifest <manifest.json> --out <outExe> [--stub <stubExe>]
//   --verify <exePath>
//   /UNINSTALL | --uninstall   [ /SILENT | /VERYSILENT | --silent ] [ /DIR=<dir> ]
//   /SILENT /DIR=<dir>          安装
//   --finish-cleanup --wait-pid=<pid> [--dir=<dir>] [--also-remove=<exe>] [--remove-root-if-empty=1]（隐藏内部模式）

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <commctrl.h>
#include <bcrypt.h>
#include <compressapi.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include <filesystem>
#include <functional>

#if __has_include("netmusic_version.h")
#include "netmusic_version.h"
#endif
#ifndef NETMUSIC_VERSION_STRING
#define NETMUSIC_VERSION_STRING L"0.0.0"
#endif

#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "cabinet.lib")
#pragma comment(lib, "uuid.lib")

namespace fs = std::filesystem;

namespace {

// ---------------------------------------------------------------------------
// 容器常量
// ---------------------------------------------------------------------------
const char kPayloadMagic[8] = {'N', 'M', 'S', 'E', 'T', 'U', 'P', '1'};
const char kFooterMagic[8] = {'N', 'M', 'E', 'N', 'D', '0', '0', '1'};
constexpr size_t kFooterSize = 56;
constexpr uint32_t kFormatVersion = 1;
constexpr uint32_t kMethodStored = 0;
constexpr uint32_t kMethodXpressHuff = 4;
constexpr uint64_t kMaxEntrySize = 256ull * 1024 * 1024;
constexpr uint64_t kMaxTotalSize = 512ull * 1024 * 1024;
constexpr uint32_t kMaxEntries = 4096;
constexpr size_t kMaxPathLen = 512;
constexpr size_t kMaxInstallDirLen = 240;

// 退出码
constexpr int kExitOk = 0;
constexpr int kExitBadArgs = 1;
constexpr int kExitBadPayload = 2;
constexpr int kExitWriteFailed = 3;
constexpr int kExitNoManifest = 4;
constexpr int kExitUninstallFailed = 5;

// ---------------------------------------------------------------------------
// UTF-8 / UTF-16 与输出
// ---------------------------------------------------------------------------
std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int need = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (need <= 0) return std::wstring();
    std::wstring out((size_t)need, L'\0');
    if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), out.data(), need) <= 0) return std::wstring();
    return out;
}

bool WideToUtf8(const std::wstring& s, std::string& out) {
    out.clear();
    if (s.empty()) return true;
    int need = ::WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return false;
    out.assign((size_t)need, '\0');
    if (::WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), need, nullptr, nullptr) <= 0) return false;
    return true;
}

HANDLE g_stdOut = nullptr;
HANDLE g_stdErr = nullptr;
bool g_stdReady = false;

void EnsureStdHandles() {
    if (g_stdReady) return;
    g_stdReady = true;
    HANDLE o = ::GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE e = ::GetStdHandle(STD_ERROR_HANDLE);
    if (o == nullptr || o == INVALID_HANDLE_VALUE || e == nullptr || e == INVALID_HANDLE_VALUE) {
        if (::AttachConsole(ATTACH_PARENT_PROCESS)) {
            if (o == nullptr || o == INVALID_HANDLE_VALUE) o = ::GetStdHandle(STD_OUTPUT_HANDLE);
            if (e == nullptr || e == INVALID_HANDLE_VALUE) e = ::GetStdHandle(STD_ERROR_HANDLE);
        }
    }
    g_stdOut = o;
    g_stdErr = e;
}

void WriteUtf8To(HANDLE h, const std::wstring& text) {
    if (h == nullptr || h == INVALID_HANDLE_VALUE || text.empty()) return;
    int need = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return;
    std::string buf((size_t)need, '\0');
    if (::WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), buf.data(), need, nullptr, nullptr) <= 0) return;
    DWORD written = 0;
    ::WriteFile(h, buf.data(), (DWORD)buf.size(), &written, nullptr);
}

void OutLine(const std::wstring& s) {
    EnsureStdHandles();
    WriteUtf8To(g_stdOut, s + L"\n");
}

void ErrLine(const std::wstring& s) {
    EnsureStdHandles();
    WriteUtf8To(g_stdErr, s + L"\n");
}

std::wstring Win32ErrText(DWORD code) {
    wchar_t* buf = nullptr;
    DWORD n = ::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                               reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::wstring text;
    if (n > 0 && buf != nullptr) {
        text.assign(buf, n);
        ::LocalFree(buf);
    }
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ' || text.back() == L'.')) text.pop_back();
    if (text.empty()) text = L"错误码 " + std::to_wstring(code);
    return text;
}

bool EqualsNoCase(const std::wstring& a, const std::wstring& b) {
    return ::CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

std::wstring LowerAscii(const std::wstring& s) {
    std::wstring r = s;
    for (auto& c : r) {
        if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
    }
    return r;
}

std::wstring TrimWs(const std::wstring& s) {
    size_t a = 0, b = s.size();
    auto isws = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x3000; };
    while (a < b && isws(s[a])) ++a;
    while (b > a && isws(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring StripPairedQuotes(const std::wstring& s) {
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') return s.substr(1, s.size() - 2);
    return s;
}

// ---------------------------------------------------------------------------
// 文件读写
// ---------------------------------------------------------------------------
bool ReadWholeFile(const std::wstring& path, std::vector<unsigned char>& out, std::wstring& err) {
    out.clear();
    HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"无法打开文件：" + path + L"（" + Win32ErrText(::GetLastError()) + L"）";
        return false;
    }
    LARGE_INTEGER li{};
    if (!::GetFileSizeEx(h, &li) || li.QuadPart < 0 || li.QuadPart > (LONGLONG)(1536LL * 1024 * 1024)) {
        err = L"无法获取文件大小：" + path;
        ::CloseHandle(h);
        return false;
    }
    out.resize((size_t)li.QuadPart);
    size_t off = 0;
    while (off < out.size()) {
        DWORD chunk = (DWORD)std::min<size_t>(out.size() - off, (size_t)(4u << 20));
        DWORD got = 0;
        if (!::ReadFile(h, out.data() + off, chunk, &got, nullptr)) {
            err = L"读取文件失败：" + path + L"（" + Win32ErrText(::GetLastError()) + L"）";
            ::CloseHandle(h);
            out.clear();
            return false;
        }
        if (got == 0) {
            err = L"读取文件时意外结束：" + path;
            ::CloseHandle(h);
            out.clear();
            return false;
        }
        off += got;
    }
    ::CloseHandle(h);
    return true;
}

bool WriteWholeFile(const std::wstring& path, const void* data, size_t len, std::wstring& err) {
    HANDLE h = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"无法写入文件：" + path + L"（" + Win32ErrText(::GetLastError()) + L"）";
        return false;
    }
    const unsigned char* p = static_cast<const unsigned char*>(data);
    size_t off = 0;
    bool ok = true;
    while (off < len) {
        DWORD chunk = (DWORD)std::min<size_t>(len - off, (size_t)(4u << 20));
        DWORD wrote = 0;
        if (!::WriteFile(h, p + off, chunk, &wrote, nullptr) || wrote != chunk) {
            err = L"写入文件失败：" + path + L"（" + Win32ErrText(::GetLastError()) + L"）";
            ok = false;
            break;
        }
        off += wrote;
    }
    ::CloseHandle(h);
    if (ok) return true;
    ::DeleteFileW(path.c_str());
    return false;
}

std::wstring ModulePath() {
    std::wstring buf((size_t)MAX_PATH, L'\0');
    for (;;) {
        DWORD n = ::GetModuleFileNameW(nullptr, buf.data(), (DWORD)buf.size());
        if (n == 0) return std::wstring();
        if (n < buf.size()) {
            buf.resize(n);
            return buf;
        }
        if (buf.size() > 32768) return std::wstring();
        buf.resize(buf.size() * 2);
    }
}

std::wstring FileNameOf(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

std::wstring ParentDirOf(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return std::wstring();
    if (pos == 0) return std::wstring();
    if (pos == 2 && path[1] == L':') return path.substr(0, 3);
    return path.substr(0, pos);
}

std::wstring FileStemOf(const std::wstring& name) {
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return name;
    return name.substr(0, dot);
}

std::wstring FullPathOf(const std::wstring& p) {
    if (p.empty()) return std::wstring();
    DWORD need = ::GetFullPathNameW(p.c_str(), 0, nullptr, nullptr);
    if (need == 0) return std::wstring();
    std::wstring buf((size_t)need, L'\0');
    DWORD got = ::GetFullPathNameW(p.c_str(), need, buf.data(), nullptr);
    if (got == 0 || got >= need) return std::wstring();
    buf.resize(got);
    return buf;
}

// ---------------------------------------------------------------------------
// SHA-256（CNG/bcrypt）
// ---------------------------------------------------------------------------
class Sha256 {
public:
    Sha256() = default;
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    ~Sha256() { Reset(); }

    bool Init() {
        Reset();
        if (::BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
            alg_ = nullptr;
            return false;
        }
        if (::BCryptCreateHash(alg_, &hash_, nullptr, 0, nullptr, 0, 0) != 0) {
            hash_ = nullptr;
            Reset();
            return false;
        }
        return true;
    }

    bool Update(const void* data, size_t len) {
        if (hash_ == nullptr) return false;
        const unsigned char* p = static_cast<const unsigned char*>(data);
        while (len > 0) {
            ULONG chunk = (len > 0x20000000u) ? 0x20000000u : (ULONG)len;
            if (::BCryptHashData(hash_, const_cast<PUCHAR>(p), chunk, 0) != 0) return false;
            p += chunk;
            len -= chunk;
        }
        return true;
    }

    bool Final(unsigned char out[32]) {
        if (hash_ == nullptr) return false;
        bool ok = ::BCryptFinishHash(hash_, out, 32, 0) == 0;
        Reset();
        return ok;
    }

    void Reset() {
        if (hash_ != nullptr) {
            ::BCryptDestroyHash(hash_);
            hash_ = nullptr;
        }
        if (alg_ != nullptr) {
            ::BCryptCloseAlgorithmProvider(alg_, 0);
            alg_ = nullptr;
        }
    }

    static bool Hash(const void* data, size_t len, unsigned char out[32]) {
        Sha256 h;
        if (!h.Init()) return false;
        if (len > 0 && !h.Update(data, len)) return false;
        return h.Final(out);
    }

private:
    BCRYPT_ALG_HANDLE alg_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
};

std::string HexLower(const unsigned char* d, size_t n) {
    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        out.push_back(kHex[(d[i] >> 4) & 0xF]);
        out.push_back(kHex[d[i] & 0xF]);
    }
    return out;
}

bool HexToBytes32(const std::string& hex, unsigned char out[32]) {
    if (hex.size() != 64) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < 32; ++i) {
        int hi = nib(hex[i * 2]);
        int lo = nib(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    return true;
}

// ---------------------------------------------------------------------------
// XPRESS_HUFF 压缩 / 解压
// ---------------------------------------------------------------------------
bool XpressCompressBuf(const unsigned char* src, size_t srcLen, std::vector<unsigned char>& out) {
    out.clear();
    if (srcLen == 0) return false;
    COMPRESSOR_HANDLE h = nullptr;
    if (!::CreateCompressor(COMPRESSION_FORMAT_XPRESS_HUFF, nullptr, &h)) return false;
    bool ok = false;
    SIZE_T needed = 0;
    ::SetLastError(0);
    if (!::Compress(h, src, srcLen, nullptr, 0, &needed) && ::GetLastError() == ERROR_INSUFFICIENT_BUFFER && needed > 0) {
        out.resize((size_t)needed);
        SIZE_T got = 0;
        if (::Compress(h, src, srcLen, out.data(), needed, &got) && got > 0 && got <= needed) {
            out.resize((size_t)got);
            ok = true;
        } else {
            out.clear();
        }
    }
    ::CloseCompressor(h);
    return ok;
}

bool XpressDecompressBuf(const unsigned char* src, size_t srcLen, size_t expectedLen, std::vector<unsigned char>& out) {
    out.clear();
    if (expectedLen == 0) return srcLen == 0;
    if (expectedLen > (size_t)kMaxEntrySize) return false;
    DECOMPRESSOR_HANDLE h = nullptr;
    if (!::CreateDecompressor(COMPRESSION_FORMAT_XPRESS_HUFF, nullptr, &h)) return false;
    out.resize(expectedLen);
    SIZE_T actual = 0;
    BOOL r = ::Decompress(h, src, srcLen, out.data(), expectedLen, &actual);
    ::CloseDecompressor(h);
    if (!r || actual != expectedLen) {
        out.clear();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 极简严格 JSON
// ---------------------------------------------------------------------------
struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    std::string numberRaw;
    std::wstring str;
    std::vector<JsonValue> items;
    std::vector<std::pair<std::wstring, JsonValue>> members;

    const JsonValue* Find(const wchar_t* key) const {
        for (const auto& m : members) {
            if (m.first == key) return &m.second;
        }
        return nullptr;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& text) : s_(text) {}

    bool Parse(JsonValue& out, std::wstring& err) {
        SkipWs();
        if (!ParseValue(out, 0)) {
            err = err_.empty() ? L"JSON 解析失败" : err_;
            return false;
        }
        SkipWs();
        if (i_ != s_.size()) {
            err = L"JSON 尾部存在多余内容";
            return false;
        }
        return true;
    }

private:
    const std::string& s_;
    size_t i_ = 0;
    std::wstring err_;

    bool Fail(const wchar_t* m) {
        if (err_.empty()) err_ = m;
        return false;
    }

    void SkipWs() {
        while (i_ < s_.size()) {
            char c = s_[i_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++i_;
            } else {
                break;
            }
        }
    }

    bool ParseHex4(uint32_t& out) {
        if (i_ + 4 > s_.size()) return Fail(L"JSON 的 \\u 转义长度不足");
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            char ch = s_[i_ + (size_t)k];
            int d;
            if (ch >= '0' && ch <= '9') {
                d = ch - '0';
            } else if (ch >= 'a' && ch <= 'f') {
                d = ch - 'a' + 10;
            } else if (ch >= 'A' && ch <= 'F') {
                d = ch - 'A' + 10;
            } else {
                return Fail(L"JSON 的 \\u 转义含非法 hex 字符");
            }
            v = (v << 4) | (uint32_t)d;
        }
        i_ += 4;
        out = v;
        return true;
    }

    bool DecodeUtf8(uint32_t& cp) {
        const unsigned char c0 = (unsigned char)s_[i_];
        int extra;
        uint32_t v;
        if ((c0 & 0xE0) == 0xC0) {
            extra = 1;
            v = c0 & 0x1Fu;
        } else if ((c0 & 0xF0) == 0xE0) {
            extra = 2;
            v = c0 & 0x0Fu;
        } else if ((c0 & 0xF8) == 0xF0) {
            extra = 3;
            v = c0 & 0x07u;
        } else {
            return false;
        }
        if (i_ + (size_t)extra >= s_.size()) return false;
        for (int k = 1; k <= extra; ++k) {
            unsigned char ck = (unsigned char)s_[i_ + (size_t)k];
            if ((ck & 0xC0) != 0x80) return false;
            v = (v << 6) | (ck & 0x3Fu);
        }
        i_ += (size_t)extra + 1;
        if (extra == 1 && v < 0x80) return false;
        if (extra == 2 && v < 0x800) return false;
        if (extra == 3 && v < 0x10000) return false;
        if (v > 0x10FFFF) return false;
        if (v >= 0xD800 && v <= 0xDFFF) return false;
        cp = v;
        return true;
    }

    bool ParseString(std::wstring& out) {
        if (i_ >= s_.size() || s_[i_] != '"') return Fail(L"JSON 缺少字符串起始引号");
        ++i_;
        out.clear();
        for (;;) {
            if (i_ >= s_.size()) return Fail(L"JSON 字符串未闭合");
            unsigned char c = (unsigned char)s_[i_];
            if (c == '"') {
                ++i_;
                return true;
            }
            if (c == '\\') {
                ++i_;
                if (i_ >= s_.size()) return Fail(L"JSON 转义不完整");
                char e = s_[i_++];
                switch (e) {
                    case '"': out.push_back(L'"'); break;
                    case '\\': out.push_back(L'\\'); break;
                    case '/': out.push_back(L'/'); break;
                    case 'b': out.push_back(L'\b'); break;
                    case 'f': out.push_back(L'\f'); break;
                    case 'n': out.push_back(L'\n'); break;
                    case 'r': out.push_back(L'\r'); break;
                    case 't': out.push_back(L'\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!ParseHex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (i_ + 1 >= s_.size() || s_[i_] != '\\' || s_[i_ + 1] != 'u') return Fail(L"JSON 代理对不完整");
                            i_ += 2;
                            uint32_t lo = 0;
                            if (!ParseHex4(lo)) return false;
                            if (lo < 0xDC00 || lo > 0xDFFF) return Fail(L"JSON 低位代理非法");
                            out.push_back((wchar_t)cp);
                            out.push_back((wchar_t)lo);
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            return Fail(L"JSON 高位代理缺失");
                        } else {
                            out.push_back((wchar_t)cp);
                        }
                        break;
                    }
                    default: return Fail(L"JSON 非法转义序列");
                }
                continue;
            }
            if (c < 0x20) return Fail(L"JSON 字符串包含未转义控制字符");
            if (c < 0x80) {
                out.push_back((wchar_t)c);
                ++i_;
                continue;
            }
            uint32_t cp = 0;
            if (!DecodeUtf8(cp)) return Fail(L"JSON 字符串包含非法 UTF-8 字节");
            if (cp <= 0xFFFF) {
                out.push_back((wchar_t)cp);
            } else {
                cp -= 0x10000;
                out.push_back((wchar_t)(0xD800 + (cp >> 10)));
                out.push_back((wchar_t)(0xDC00 + (cp & 0x3FF)));
            }
        }
    }

    bool ParseNumber(JsonValue& out) {
        size_t start = i_;
        if (i_ < s_.size() && s_[i_] == '-') ++i_;
        if (i_ >= s_.size()) return Fail(L"JSON 数字不完整");
        if (s_[i_] == '0') {
            ++i_;
        } else if (s_[i_] >= '1' && s_[i_] <= '9') {
            while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') ++i_;
        } else {
            return Fail(L"JSON 数字格式非法");
        }
        if (i_ < s_.size() && s_[i_] == '.') {
            ++i_;
            if (i_ >= s_.size() || s_[i_] < '0' || s_[i_] > '9') return Fail(L"JSON 数字小数部分非法");
            while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') ++i_;
        }
        if (i_ < s_.size() && (s_[i_] == 'e' || s_[i_] == 'E')) {
            ++i_;
            if (i_ < s_.size() && (s_[i_] == '+' || s_[i_] == '-')) ++i_;
            if (i_ >= s_.size() || s_[i_] < '0' || s_[i_] > '9') return Fail(L"JSON 数字指数部分非法");
            while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') ++i_;
        }
        out.type = JsonValue::Type::Number;
        out.numberRaw = s_.substr(start, i_ - start);
        return true;
    }

    bool ParseValue(JsonValue& out, int depth) {
        if (depth > 64) return Fail(L"JSON 嵌套过深");
        if (i_ >= s_.size()) return Fail(L"JSON 意外结束");
        char c = s_[i_];
        if (c == '{') {
            ++i_;
            out.type = JsonValue::Type::Object;
            out.members.clear();
            SkipWs();
            if (i_ < s_.size() && s_[i_] == '}') {
                ++i_;
                return true;
            }
            for (;;) {
                SkipWs();
                std::wstring key;
                if (!ParseString(key)) return false;
                for (const auto& m : out.members) {
                    if (m.first == key) return Fail(L"JSON 对象存在重复键");
                }
                SkipWs();
                if (i_ >= s_.size() || s_[i_] != ':') return Fail(L"JSON 对象缺少冒号");
                ++i_;
                SkipWs();
                JsonValue val;
                if (!ParseValue(val, depth + 1)) return false;
                out.members.emplace_back(std::move(key), std::move(val));
                SkipWs();
                if (i_ >= s_.size()) return Fail(L"JSON 对象未闭合");
                if (s_[i_] == ',') {
                    ++i_;
                    continue;
                }
                if (s_[i_] == '}') {
                    ++i_;
                    return true;
                }
                return Fail(L"JSON 对象中出现意外字符");
            }
        }
        if (c == '[') {
            ++i_;
            out.type = JsonValue::Type::Array;
            out.items.clear();
            SkipWs();
            if (i_ < s_.size() && s_[i_] == ']') {
                ++i_;
                return true;
            }
            for (;;) {
                SkipWs();
                JsonValue item;
                if (!ParseValue(item, depth + 1)) return false;
                out.items.push_back(std::move(item));
                SkipWs();
                if (i_ >= s_.size()) return Fail(L"JSON 数组未闭合");
                if (s_[i_] == ',') {
                    ++i_;
                    continue;
                }
                if (s_[i_] == ']') {
                    ++i_;
                    return true;
                }
                return Fail(L"JSON 数组中出现意外字符");
            }
        }
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return ParseString(out.str);
        }
        if (c == 't') {
            if (s_.compare(i_, 4, "true") == 0) {
                i_ += 4;
                out.type = JsonValue::Type::Bool;
                out.boolean = true;
                return true;
            }
            return Fail(L"JSON 非法字面量");
        }
        if (c == 'f') {
            if (s_.compare(i_, 5, "false") == 0) {
                i_ += 5;
                out.type = JsonValue::Type::Bool;
                out.boolean = false;
                return true;
            }
            return Fail(L"JSON 非法字面量");
        }
        if (c == 'n') {
            if (s_.compare(i_, 4, "null") == 0) {
                i_ += 4;
                out.type = JsonValue::Type::Null;
                return true;
            }
            return Fail(L"JSON 非法字面量");
        }
        if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(out);
        return Fail(L"JSON 中出现意外字符");
    }
};

bool ParseJsonText(const std::string& text, JsonValue& out, std::wstring& err) {
    JsonParser p(text);
    return p.Parse(out, err);
}

void AppendUtf8Cp(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back((char)cp);
    } else if (cp < 0x800) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

void AppendUnicodeEscape(std::string& out, uint32_t cp) {
    static const char* kHex = "0123456789abcdef";
    out += "\\u";
    out.push_back(kHex[(cp >> 12) & 0xF]);
    out.push_back(kHex[(cp >> 8) & 0xF]);
    out.push_back(kHex[(cp >> 4) & 0xF]);
    out.push_back(kHex[cp & 0xF]);
}

void JsonEscapeInto(const std::wstring& s, std::string& out) {
    out.push_back('"');
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        switch (c) {
            case L'"': out += "\\\""; continue;
            case L'\\': out += "\\\\"; continue;
            case L'\b': out += "\\b"; continue;
            case L'\f': out += "\\f"; continue;
            case L'\n': out += "\\n"; continue;
            case L'\r': out += "\\r"; continue;
            case L'\t': out += "\\t"; continue;
            default: break;
        }
        if (c < 0x20 || c == 0x7F) {
            AppendUnicodeEscape(out, (uint32_t)c);
        } else if (c < 0x80) {
            out.push_back((char)c);
        } else if (c >= 0xD800 && c <= 0xDBFF) {
            if (i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
                uint32_t cp = 0x10000u + (((uint32_t)(c - 0xD800)) << 10) + (uint32_t)(s[i + 1] - 0xDC00);
                ++i;
                AppendUtf8Cp(out, cp);
            } else {
                AppendUnicodeEscape(out, (uint32_t)c);
            }
        } else if (c >= 0xDC00 && c <= 0xDFFF) {
            AppendUnicodeEscape(out, (uint32_t)c);
        } else {
            AppendUtf8Cp(out, (uint32_t)c);
        }
    }
    out.push_back('"');
}

void JsonDumpInto(const JsonValue& v, std::string& out) {
    switch (v.type) {
        case JsonValue::Type::Null: out += "null"; break;
        case JsonValue::Type::Bool: out += v.boolean ? "true" : "false"; break;
        case JsonValue::Type::Number: out += v.numberRaw; break;
        case JsonValue::Type::String: JsonEscapeInto(v.str, out); break;
        case JsonValue::Type::Array:
            out.push_back('[');
            for (size_t i = 0; i < v.items.size(); ++i) {
                if (i != 0) out.push_back(',');
                JsonDumpInto(v.items[i], out);
            }
            out.push_back(']');
            break;
        case JsonValue::Type::Object:
            out.push_back('{');
            for (size_t i = 0; i < v.members.size(); ++i) {
                if (i != 0) out.push_back(',');
                JsonEscapeInto(v.members[i].first, out);
                out.push_back(':');
                JsonDumpInto(v.members[i].second, out);
            }
            out.push_back('}');
            break;
    }
}

std::string JsonDump(const JsonValue& v) {
    std::string out;
    JsonDumpInto(v, out);
    return out;
}

bool JsonToU64(const JsonValue& v, uint64_t& out) {
    if (v.type != JsonValue::Type::Number) return false;
    const std::string& raw = v.numberRaw;
    if (raw.empty() || raw[0] == '-') return false;
    for (char c : raw) {
        if (c < '0' || c > '9') return false;
    }
    uint64_t val = 0;
    auto res = std::from_chars(raw.data(), raw.data() + raw.size(), val);
    if (res.ec != std::errc() || res.ptr != raw.data() + raw.size()) return false;
    out = val;
    return true;
}

// ---------------------------------------------------------------------------
// 路径安全
// ---------------------------------------------------------------------------
bool IsReservedDeviceName(const std::wstring& stem) {
    std::wstring up = stem;
    for (auto& c : up) {
        if (c >= L'a' && c <= L'z') c = (wchar_t)(c - L'a' + L'A');
    }
    if (up == L"CON" || up == L"PRN" || up == L"AUX" || up == L"NUL") return true;
    if (up.size() == 4) {
        if (up.compare(0, 3, L"COM") == 0 || up.compare(0, 3, L"LPT") == 0) {
            if (up[3] >= L'1' && up[3] <= L'9') return true;
        }
    }
    return false;
}

// 相对路径安全校验（容器与安装清单共用的第一道防线）
bool IsSafeRelPath(const std::wstring& p, std::wstring* why) {
    auto fail = [&](const wchar_t* m) {
        if (why != nullptr) *why = m;
        return false;
    };
    if (p.empty()) return fail(L"路径为空");
    std::string u8;
    if (!WideToUtf8(p, u8)) return fail(L"路径含非法字符");
    if (u8.size() > kMaxPathLen) return fail(L"路径过长");
    if (p.front() == L'/' || p.back() == L'/') return fail(L"路径不能以斜杠开头或结尾");
    for (wchar_t c : p) {
        if (c == L'\\') return fail(L"路径不能包含反斜杠");
        if (c == L':') return fail(L"路径不能包含冒号");
        if (c < 0x20 || c == 0x7F) return fail(L"路径不能包含控制字符");
    }
    size_t start = 0;
    for (;;) {
        size_t slash = p.find(L'/', start);
        std::wstring seg = (slash == std::wstring::npos) ? p.substr(start) : p.substr(start, slash - start);
        if (seg.empty()) return fail(L"路径包含空段");
        if (seg == L"." || seg == L"..") return fail(L"路径包含 . 或 .. 段");
        if (seg.back() == L' ' || seg.back() == L'.') return fail(L"路径段不能以空格或点结尾");
        std::wstring stem = seg.substr(0, seg.find(L'.'));
        if (IsReservedDeviceName(stem)) return fail(L"路径包含 Windows 保留设备名");
        if (slash == std::wstring::npos) break;
        start = slash + 1;
    }
    return true;
}

// 安装包不应携带的运行时/配置文件名
bool IsBlacklistedRelPath(const std::wstring& rel, std::wstring* why) {
    std::wstring low = LowerAscii(rel);
    size_t start = 0;
    for (;;) {
        size_t slash = low.find(L'/', start);
        std::wstring seg = (slash == std::wstring::npos) ? low.substr(start) : low.substr(start, slash - start);
        if (seg == L"config.json" || seg == L"agents.md" || seg == L".runtime" || seg == L"cache" || seg == L"logs") {
            if (why != nullptr) *why = L"包含不允许安装到目标目录的运行时/配置文件";
            return true;
        }
        if (slash == std::wstring::npos) break;
        start = slash + 1;
    }
    if (low == L"uninstall.exe" || low == L".netmusic-install.json") {
        if (why != nullptr) *why = L"与安装器自身生成的文件冲突";
        return true;
    }
    if (low.size() >= 13 && low.compare(low.size() - 13, 13, L".analysis.txt") == 0) {
        if (why != nullptr) *why = L"不允许安装分析缓存文件";
        return true;
    }
    if (low.size() >= 9 && low.compare(low.size() - 9, 9, L".meta.txt") == 0) {
        if (why != nullptr) *why = L"不允许安装缓存元数据文件";
        return true;
    }
    return false;
}

std::wstring RelToNative(const std::wstring& rel) {
    std::wstring s = rel;
    for (auto& c : s) {
        if (c == L'/') c = L'\\';
    }
    return s;
}

bool IsUnderDirNoCase(const std::wstring& dirNorm, const std::wstring& fullNorm) {
    if (dirNorm.empty() || fullNorm.size() <= dirNorm.size()) return false;
    if (::CompareStringOrdinal(fullNorm.c_str(), (int)dirNorm.size(), dirNorm.c_str(), (int)dirNorm.size(), TRUE) != CSTR_EQUAL) return false;
    return fullNorm[dirNorm.size()] == L'\\';
}

bool IsDriveRoot(const std::wstring& p) {
    return p.size() == 3 && p[1] == L':' && p[2] == L'\\';
}

std::wstring StripTrailingSlashes(std::wstring p) {
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    return p;
}

// 规范化安装/卸载目录：绝对路径、去尾斜杠、拒绝盘符根与系统目录
bool NormalizeInstallDir(const std::wstring& raw, std::wstring& out, std::wstring& err) {
    std::wstring in = TrimWs(raw);
    if (in.empty()) {
        err = L"安装目录不能为空";
        return false;
    }
    std::wstring full = FullPathOf(in);
    if (full.empty()) {
        err = L"安装目录路径无效：" + raw;
        return false;
    }
    full = StripTrailingSlashes(full);
    if (IsDriveRoot(full)) {
        err = L"不能安装到盘符根目录，请选择单独的子目录：" + full;
        return false;
    }
    wchar_t winDir[MAX_PATH * 2] = {};
    DWORD wn = ::GetWindowsDirectoryW(winDir, (DWORD)(sizeof(winDir) / sizeof(winDir[0])));
    if (wn > 0 && wn < (DWORD)(sizeof(winDir) / sizeof(winDir[0]))) {
        std::wstring windir = StripTrailingSlashes(std::wstring(winDir, wn));
        if (EqualsNoCase(full, windir) || IsUnderDirNoCase(full, windir + L"\\x")) {
            err = L"不能安装到 Windows 系统目录或其上级目录：" + full;
            return false;
        }
        // 拒绝 Windows 目录本身及其任意上级（例如把安装目录设为 C:\Windows 的父目录）
        std::wstring winParent = ParentDirOf(windir);
        if (!winParent.empty() && (EqualsNoCase(full, winParent) || EqualsNoCase(full, windir))) {
            err = L"不能安装到 Windows 系统目录或其上级目录：" + full;
            return false;
        }
    }
    wchar_t sysDir[MAX_PATH * 2] = {};
    DWORD sn = ::GetSystemDirectoryW(sysDir, (DWORD)(sizeof(sysDir) / sizeof(sysDir[0])));
    if (sn > 0 && sn < (DWORD)(sizeof(sysDir) / sizeof(sysDir[0]))) {
        std::wstring sd = StripTrailingSlashes(std::wstring(sysDir, sn));
        if (EqualsNoCase(full, sd)) {
            err = L"不能安装到 Windows 系统目录：" + full;
            return false;
        }
    }
    if (full.size() >= kMaxInstallDirLen) {
        err = L"安装目录路径过长（需少于 240 个字符）：" + full;
        return false;
    }
    out = full;
    return true;
}

bool CreateDirTreeSimple(const std::wstring& fullDir) {
    if (fullDir.empty()) return true;
    std::error_code ec;
    if (fs::exists(fs::path(fullDir), ec)) return fs::is_directory(fs::path(fullDir), ec);
    fs::create_directories(fs::path(fullDir), ec);
    if (fs::is_directory(fs::path(fullDir), ec)) return true;
    return false;
}

// 在 rootDir 下创建 relDirNative 目录链；遇到重解析点/非目录即拒绝
bool CreateSubDirTree(const std::wstring& rootDir, const std::wstring& relDirNative, std::wstring& err) {
    if (relDirNative.empty()) return true;
    std::wstring cur = rootDir;
    size_t start = 0;
    for (;;) {
        size_t slash = relDirNative.find(L'\\', start);
        std::wstring seg = (slash == std::wstring::npos) ? relDirNative.substr(start) : relDirNative.substr(start, slash - start);
        if (!seg.empty()) {
            cur += L"\\" + seg;
            DWORD attrs = ::GetFileAttributesW(cur.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES) {
                if (!::CreateDirectoryW(cur.c_str(), nullptr)) {
                    DWORD e = ::GetLastError();
                    if (e != ERROR_ALREADY_EXISTS) {
                        err = L"无法创建目录：" + cur + L"（" + Win32ErrText(e) + L"）";
                        return false;
                    }
                }
            } else {
                if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                    err = L"安装目录中存在重解析点（符号链接/联接），拒绝写入：" + cur;
                    return false;
                }
                if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                    err = L"目标路径不是目录：" + cur;
                    return false;
                }
            }
        }
        if (slash == std::wstring::npos) break;
        start = slash + 1;
    }
    return true;
}

bool EnsureParentDirs(const std::wstring& rootDir, const std::wstring& relNative, std::wstring& err) {
    size_t slash = relNative.find_last_of(L'\\');
    if (slash == std::wstring::npos) return true;
    return CreateSubDirTree(rootDir, relNative.substr(0, slash), err);
}

// 尽力移除 relNative 的父目录链（非递归，遇到非空即停）
void TryRemoveEmptyDirChain(const std::wstring& rootDir, const std::wstring& relNative) {
    std::vector<std::wstring> parents;
    size_t pos = 0;
    while ((pos = relNative.find(L'\\', pos)) != std::wstring::npos) {
        parents.push_back(relNative.substr(0, pos));
        ++pos;
    }
    for (auto it = parents.rbegin(); it != parents.rend(); ++it) {
        if (!::RemoveDirectoryW((rootDir + L"\\" + *it).c_str())) break;
    }
}

// ---------------------------------------------------------------------------
// 版本与模式字段校验
// ---------------------------------------------------------------------------
bool IsValidVersionString(const std::string& v) {
    if (v.empty() || v.size() > 32) return false;
    int parts = 0;
    size_t i = 0;
    while (i < v.size()) {
        size_t start = i;
        while (i < v.size() && v[i] >= '0' && v[i] <= '9') ++i;
        if (i == start) return false;
        ++parts;
        if (i < v.size()) {
            if (v[i] != '.') return false;
            ++i;
            if (i == v.size()) return false;
        }
    }
    return parts == 3;
}

bool IsValidModeString(const std::string& m) {
    if (m.empty() || m.size() > 64) return false;
    for (char c : m) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 容器结构
// ---------------------------------------------------------------------------
struct EntryMeta {
    std::string relPath;
    std::wstring relPathW;
    uint32_t method = 0;
    uint64_t uncompressedSize = 0;
    uint64_t compressedSize = 0;
    unsigned char sha256[32] = {};
    uint64_t dataOffset = 0;  // 相对 payload 起点
};

struct PackageInfo {
    uint32_t formatVersion = 0;
    std::string version;
    std::string mode;
    std::vector<EntryMeta> entries;
    uint64_t payloadOffset = 0;
    uint64_t payloadSize = 0;
    unsigned char contentSha256[32] = {};
};

struct BufferReader {
    const unsigned char* base;
    size_t size;
    size_t off = 0;

    bool Need(size_t n) const { return n <= size && off <= size - n; }
    bool U32(uint32_t& v) {
        if (!Need(4)) return false;
        v = (uint32_t)base[off] | ((uint32_t)base[off + 1] << 8) | ((uint32_t)base[off + 2] << 16) | ((uint32_t)base[off + 3] << 24);
        off += 4;
        return true;
    }
    bool U64(uint64_t& v) {
        if (!Need(8)) return false;
        uint64_t r = 0;
        for (int k = 7; k >= 0; --k) r = (r << 8) | (uint64_t)base[off + (size_t)k];
        v = r;
        off += 8;
        return true;
    }
    bool Bytes(size_t n, const unsigned char*& out) {
        if (!Need(n)) return false;
        out = base + off;
        off += n;
        return true;
    }
    bool Raw(size_t n, std::string& out) {
        if (!Need(n)) return false;
        out.assign(reinterpret_cast<const char*>(base + off), n);
        off += n;
        return true;
    }
};

uint64_t ReadLE64(const unsigned char* p) {
    uint64_t v = 0;
    for (int k = 7; k >= 0; --k) v = (v << 8) | (uint64_t)p[k];
    return v;
}

void WriteLE32(std::vector<unsigned char>& buf, uint32_t v) {
    for (int k = 0; k < 4; ++k) buf.push_back((unsigned char)((v >> (8 * k)) & 0xFF));
}

void WriteLE64(std::vector<unsigned char>& buf, uint64_t v) {
    for (int k = 0; k < 8; ++k) buf.push_back((unsigned char)((v >> (8 * k)) & 0xFF));
}

// 解析容器（仅结构与完整性，不落盘、不解压数据）
bool ParsePackage(const std::vector<unsigned char>& bytes, PackageInfo& info, std::wstring& err) {
    info = PackageInfo{};
    const size_t n = bytes.size();
    if (n < kFooterSize) {
        err = L"这不是完整安装包（缺少内嵌载荷）";
        return false;
    }
    const unsigned char* f = bytes.data() + (n - kFooterSize);
    if (std::memcmp(f, kFooterMagic, 8) != 0) {
        err = L"这不是完整安装包（缺少内嵌载荷）";
        return false;
    }
    uint64_t po = ReadLE64(f + 8);
    uint64_t ps = ReadLE64(f + 16);
    if (po < 64 || ps < 40 || po > (uint64_t)(n - kFooterSize) || ps != (uint64_t)(n - kFooterSize) - po) {
        err = L"安装包结构损坏（footer 中的偏移与文件大小不一致）";
        return false;
    }
    if (po > (uint64_t)n || bytes[0] != 'M' || bytes[1] != 'Z') {
        err = L"安装包结构损坏（内嵌的安装器映像无效）";
        return false;
    }
    unsigned char digest[32];
    if (!Sha256::Hash(bytes.data(), (size_t)(po + ps), digest)) {
        err = L"SHA-256 计算失败";
        return false;
    }
    if (std::memcmp(digest, f + 24, 32) != 0) {
        err = L"安装包完整性校验失败（文件内容哈希不符，文件可能被篡改或损坏）";
        return false;
    }
    info.payloadOffset = po;
    info.payloadSize = ps;
    std::memcpy(info.contentSha256, f + 24, 32);

    BufferReader r{bytes.data() + (size_t)po, (size_t)ps, 0};
    const unsigned char* magic = nullptr;
    if (!r.Bytes(8, magic) || std::memcmp(magic, kPayloadMagic, 8) != 0) {
        err = L"安装包载荷格式非法（magic 不符）";
        return false;
    }
    if (!r.U32(info.formatVersion) || info.formatVersion != kFormatVersion) {
        err = L"不支持的安装包格式版本";
        return false;
    }
    uint32_t versionLen = 0;
    if (!r.U32(versionLen) || versionLen < 1 || versionLen > 32 || !r.Raw(versionLen, info.version)) {
        err = L"安装包载荷结构损坏（版本字段越界）";
        return false;
    }
    uint32_t modeLen = 0;
    if (!r.U32(modeLen) || modeLen < 1 || modeLen > 64 || !r.Raw(modeLen, info.mode)) {
        err = L"安装包载荷结构损坏（模式字段越界）";
        return false;
    }
    if (!IsValidVersionString(info.version)) {
        err = L"安装包版本字段非法：" + Utf8ToWide(info.version);
        return false;
    }
    if (!IsValidModeString(info.mode)) {
        err = L"安装包模式字段非法：" + Utf8ToWide(info.mode);
        return false;
    }
    uint32_t entryCount = 0;
    if (!r.U32(entryCount) || entryCount < 1 || entryCount > kMaxEntries) {
        err = L"安装包载荷结构损坏（条目数量非法）";
        return false;
    }
    uint64_t totalUncompressed = 0;
    uint32_t prevMethod = 0;
    info.entries.reserve(entryCount);
    for (uint32_t idx = 0; idx < entryCount; ++idx) {
        EntryMeta e;
        uint32_t relLen = 0;
        if (!r.U32(relLen) || relLen < 1 || relLen > kMaxPathLen || !r.Raw(relLen, e.relPath)) {
            err = L"安装包载荷结构损坏（路径字段越界）";
            return false;
        }
        e.relPathW = Utf8ToWide(e.relPath);
        std::wstring why;
        if (e.relPathW.empty() || !IsSafeRelPath(e.relPathW, &why)) {
            err = L"安装包包含非法路径：" + Utf8ToWide(e.relPath) + L"（" + why + L"）";
            return false;
        }
        if (!info.entries.empty()) {
            const EntryMeta& prev = info.entries.back();
            if (!(prev.relPath < e.relPath)) {
                err = L"安装包条目未按路径字节序严格递增（或存在重复路径）";
                return false;
            }
            if (EqualsNoCase(prev.relPathW, e.relPathW)) {
                err = L"安装包存在仅大小写不同的重复路径：" + e.relPathW;
                return false;
            }
        }
        if (!r.U32(e.method)) {
            err = L"安装包载荷结构损坏（压缩方式字段越界）";
            return false;
        }
        if (e.method != kMethodStored && e.method != kMethodXpressHuff) {
            err = L"不支持的压缩方式：" + std::to_wstring(e.method);
            return false;
        }
        if (!r.U64(e.uncompressedSize) || !r.U64(e.compressedSize)) {
            err = L"安装包载荷结构损坏（大小字段越界）";
            return false;
        }
        const unsigned char* sha = nullptr;
        if (!r.Bytes(32, sha)) {
            err = L"安装包载荷结构损坏（摘要字段越界）";
            return false;
        }
        std::memcpy(e.sha256, sha, 32);
        if (e.uncompressedSize > kMaxEntrySize || e.compressedSize > kMaxEntrySize) {
            err = L"安装包条目过大：" + e.relPathW;
            return false;
        }
        if (e.method == kMethodStored && e.compressedSize != e.uncompressedSize) {
            err = L"安装包条目不合法（未压缩条目大小不一致）：" + e.relPathW;
            return false;
        }
        if (e.compressedSize > (uint64_t)(r.size - r.off)) {
            err = L"安装包载荷结构损坏（条目数据越界）";
            return false;
        }
        e.dataOffset = (uint64_t)r.off;
        r.off += (size_t)e.compressedSize;
        totalUncompressed += e.uncompressedSize;
        if (totalUncompressed > kMaxTotalSize) {
            err = L"安装包解压总大小超出上限";
            return false;
        }
        prevMethod = e.method;
        (void)prevMethod;
        info.entries.push_back(std::move(e));
    }
    if (r.off != r.size) {
        err = L"安装包载荷尾部存在多余数据";
        return false;
    }
    return true;
}

// 解压/读取单个条目并核对大小与 SHA-256
bool ExtractEntry(const std::vector<unsigned char>& fileBytes, const PackageInfo& info, size_t idx, std::vector<unsigned char>& out,
                  std::wstring& err) {
    const EntryMeta& e = info.entries[idx];
    const unsigned char* src = fileBytes.data() + (size_t)(info.payloadOffset + e.dataOffset);
    out.clear();
    if (e.method == kMethodStored) {
        if (e.compressedSize > 0) out.assign(src, src + (size_t)e.compressedSize);
    } else if (e.method == kMethodXpressHuff) {
        if (!XpressDecompressBuf(src, (size_t)e.compressedSize, (size_t)e.uncompressedSize, out)) {
            err = L"条目解压失败：" + e.relPathW;
            return false;
        }
    } else {
        err = L"不支持的压缩方式：" + e.relPathW;
        return false;
    }
    if (out.size() != (size_t)e.uncompressedSize) {
        err = L"条目解压后大小不符：" + e.relPathW;
        return false;
    }
    unsigned char digest[32];
    if (!Sha256::Hash(out.data(), out.size(), digest)) {
        err = L"SHA-256 计算失败";
        return false;
    }
    if (std::memcmp(digest, e.sha256, 32) != 0) {
        err = L"文件 SHA-256 校验失败：" + e.relPathW;
        return false;
    }
    return true;
}

bool VerifyAllEntries(const std::vector<unsigned char>& fileBytes, const PackageInfo& info, std::wstring& err) {
    std::vector<unsigned char> tmp;
    for (size_t i = 0; i < info.entries.size(); ++i) {
        if (!ExtractEntry(fileBytes, info, i, tmp, err)) return false;
    }
    return true;
}

bool ParseAndVerifyPackage(const std::vector<unsigned char>& fileBytes, PackageInfo& info, std::wstring& err) {
    if (!ParsePackage(fileBytes, info, err)) return false;
    return VerifyAllEntries(fileBytes, info, err);
}

struct PackEntry {
    std::string relPath;
    std::vector<unsigned char> data;
};

// stub + payload + footer
bool BuildPackage(const std::vector<unsigned char>& stub, const std::string& version, const std::string& mode,
                  std::vector<PackEntry> entries, std::vector<unsigned char>& out, std::wstring& err) {
    out.clear();
    if (stub.size() < 64 || stub[0] != 'M' || stub[1] != 'Z') {
        err = L"stub 不是有效的可执行映像";
        return false;
    }
    if (!IsValidVersionString(version)) {
        err = L"版本号必须为 major.minor.patch（纯数字，长度不超过 32）";
        return false;
    }
    if (!IsValidModeString(mode)) {
        err = L"模式字段非法（仅允许 1..64 个 [A-Za-z0-9-] 字符）";
        return false;
    }
    if (entries.empty() || entries.size() > kMaxEntries) {
        err = L"条目数量非法（需为 1..4096）";
        return false;
    }
    uint64_t totalUncompressed = 0;
    for (const auto& e : entries) {
        std::wstring w = Utf8ToWide(e.relPath);
        std::wstring why;
        if (w.empty() || !IsSafeRelPath(w, &why)) {
            err = L"条目路径不安全：" + (w.empty() ? Utf8ToWide(e.relPath) : w) + L"（" + why + L"）";
            return false;
        }
        if ((uint64_t)e.data.size() > kMaxEntrySize) {
            err = L"条目过大：" + w;
            return false;
        }
        totalUncompressed += (uint64_t)e.data.size();
        if (totalUncompressed > kMaxTotalSize) {
            err = L"解压总大小超出上限（512 MiB）";
            return false;
        }
    }
    std::sort(entries.begin(), entries.end(), [](const PackEntry& a, const PackEntry& b) { return a.relPath < b.relPath; });
    for (size_t i = 1; i < entries.size(); ++i) {
        if (entries[i].relPath == entries[i - 1].relPath) {
            err = L"存在重复条目的路径：" + Utf8ToWide(entries[i].relPath);
            return false;
        }
        if (EqualsNoCase(Utf8ToWide(entries[i - 1].relPath), Utf8ToWide(entries[i].relPath))) {
            err = L"存在仅大小写不同的重复路径：" + Utf8ToWide(entries[i].relPath);
            return false;
        }
    }

    std::vector<unsigned char> payload;
    payload.insert(payload.end(), kPayloadMagic, kPayloadMagic + 8);
    WriteLE32(payload, kFormatVersion);
    WriteLE32(payload, (uint32_t)version.size());
    payload.insert(payload.end(), version.begin(), version.end());
    WriteLE32(payload, (uint32_t)mode.size());
    payload.insert(payload.end(), mode.begin(), mode.end());
    WriteLE32(payload, (uint32_t)entries.size());

    for (const auto& e : entries) {
        unsigned char digest[32];
        if (!Sha256::Hash(e.data.data(), e.data.size(), digest)) {
            err = L"SHA-256 计算失败";
            return false;
        }
        uint32_t method = kMethodStored;
        std::vector<unsigned char> body;
        if (e.data.size() > 0) {
            std::vector<unsigned char> comp;
            if (XpressCompressBuf(e.data.data(), e.data.size(), comp) && comp.size() < e.data.size()) {
                // 立即回读验证，避免写入无法还原的压缩数据
                std::vector<unsigned char> check;
                if (XpressDecompressBuf(comp.data(), comp.size(), e.data.size(), check) && check == e.data) {
                    method = kMethodXpressHuff;
                    body.swap(comp);
                }
            }
        }
        if (method == kMethodStored) body = e.data;

        WriteLE32(payload, (uint32_t)e.relPath.size());
        payload.insert(payload.end(), e.relPath.begin(), e.relPath.end());
        WriteLE32(payload, method);
        WriteLE64(payload, (uint64_t)e.data.size());
        WriteLE64(payload, (uint64_t)body.size());
        payload.insert(payload.end(), digest, digest + 32);
        payload.insert(payload.end(), body.begin(), body.end());
    }

    // contentSha256 = SHA256(stub || payload)
    unsigned char content[32];
    {
        Sha256 h;
        if (!h.Init()) {
            err = L"SHA-256 计算失败";
            return false;
        }
        if (!h.Update(stub.data(), stub.size()) || !h.Update(payload.data(), payload.size()) || !h.Final(content)) {
            err = L"SHA-256 计算失败";
            return false;
        }
    }

    out.reserve(stub.size() + payload.size() + kFooterSize);
    out.insert(out.end(), stub.begin(), stub.end());
    out.insert(out.end(), payload.begin(), payload.end());
    out.insert(out.end(), kFooterMagic, kFooterMagic + 8);
    WriteLE64(out, (uint64_t)stub.size());
    WriteLE64(out, (uint64_t)payload.size());
    out.insert(out.end(), content, content + 32);
    return true;
}

// ---------------------------------------------------------------------------
// 安装清单（.netmusic-install.json）
// ---------------------------------------------------------------------------
bool ParseInstallManifest(const std::vector<unsigned char>& bytes, std::vector<std::string>& filesOut, bool& createdRootOut,
                          std::wstring& err) {
    filesOut.clear();
    createdRootOut = false;
    std::string text(bytes.begin(), bytes.end());
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) {
        text.erase(0, 3);
    }
    JsonValue root;
    std::wstring jerr;
    if (!ParseJsonText(text, root, jerr)) {
        err = L"安装清单 JSON 解析失败：" + jerr;
        return false;
    }
    if (root.type != JsonValue::Type::Object) {
        err = L"安装清单结构非法（根节点不是对象）";
        return false;
    }
    const JsonValue* f = root.Find(L"files");
    if (f == nullptr || f->type != JsonValue::Type::Array) {
        err = L"安装清单缺少 files 数组";
        return false;
    }
    for (const auto& item : f->items) {
        if (item.type != JsonValue::Type::String) {
            err = L"安装清单 files 含非字符串项";
            return false;
        }
        std::string u8;
        if (!WideToUtf8(item.str, u8) || u8.empty()) {
            err = L"安装清单 files 含非法路径";
            return false;
        }
        filesOut.push_back(u8);
    }
    const JsonValue* cr = root.Find(L"createdRoot");
    if (cr != nullptr && cr->type == JsonValue::Type::Bool) createdRootOut = cr->boolean;
    return true;
}

std::string BuildInstallManifestJson(const std::string& version, const std::string& mode, const std::wstring& installDir,
                                     bool createdRoot, const std::vector<std::string>& files,
                                     const std::vector<std::pair<std::string, std::string>>& fileSha) {
    std::string out = "{";
    out += "\"version\":";
    JsonEscapeInto(Utf8ToWide(version), out);
    out += ",\"mode\":";
    JsonEscapeInto(Utf8ToWide(mode), out);
    out += ",\"installDir\":";
    JsonEscapeInto(installDir, out);
    out += ",\"createdRoot\":";
    out += createdRoot ? "true" : "false";
    out += ",\"files\":[";
    for (size_t i = 0; i < files.size(); ++i) {
        if (i != 0) out += ",";
        JsonEscapeInto(Utf8ToWide(files[i]), out);
    }
    out += "],\"fileSha256\":{";
    std::vector<std::pair<std::string, std::string>> sorted = fileSha;
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (size_t i = 0; i < sorted.size(); ++i) {
        if (i != 0) out += ",";
        JsonEscapeInto(Utf8ToWide(sorted[i].first), out);
        out += ":";
        JsonEscapeInto(Utf8ToWide(sorted[i].second), out);
    }
    out += "}}\n";
    return out;
}

// ---------------------------------------------------------------------------
// 参数解析
// ---------------------------------------------------------------------------
struct Options {
    bool selfTest = false;
    bool pack = false;
    bool verify = false;
    bool uninstall = false;
    bool silent = false;
    bool finishCleanup = false;
    bool removeRootIfEmpty = false;
    bool dirSpecified = false;
    bool stubSpecified = false;
    std::wstring dir;
    std::wstring inputDir;
    std::wstring manifest;
    std::wstring out;
    std::wstring stub;
    std::wstring verifyPath;
    std::wstring alsoRemove;
    uint32_t waitPid = 0;
};

bool ParseArgs(const std::vector<std::wstring>& args, Options& out, std::wstring& err) {
    out = Options{};
    int modeCount = 0;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        std::wstring sw;
        if (a.size() >= 2 && a[0] == L'-' && a[1] == L'-') {
            sw = a.substr(2);
        } else if (a.size() >= 2 && (a[0] == L'/' || a[0] == L'-')) {
            sw = a.substr(1);
        } else {
            err = L"未知参数：" + a;
            return false;
        }
        if (sw.empty()) {
            err = L"未知参数：" + a;
            return false;
        }
        std::wstring name = sw;
        std::wstring value;
        bool hasValue = false;
        size_t eq = sw.find(L'=');
        if (eq != std::wstring::npos) {
            name = sw.substr(0, eq);
            value = sw.substr(eq + 1);
            hasValue = true;
        }
        std::wstring lname = LowerAscii(name);
        auto takeValue = [&]() -> bool {
            if (hasValue) return true;
            if (i + 1 < args.size()) {
                value = args[i + 1];
                ++i;
                return true;
            }
            err = L"参数缺少取值：" + a;
            return false;
        };
        auto rejectValue = [&]() -> bool {
            if (hasValue) {
                err = L"参数不接受取值：" + a;
                return false;
            }
            return true;
        };

        if (lname == L"silent" || lname == L"verysilent") {
            if (!rejectValue()) return false;
            out.silent = true;
        } else if (lname == L"self-test" || lname == L"selftest") {
            if (!rejectValue()) return false;
            if (!out.selfTest) ++modeCount;
            out.selfTest = true;
        } else if (lname == L"pack") {
            if (!rejectValue()) return false;
            if (!out.pack) ++modeCount;
            out.pack = true;
        } else if (lname == L"verify") {
            if (!out.verify) ++modeCount;
            out.verify = true;
            if (!takeValue()) return false;
            out.verifyPath = StripPairedQuotes(value);
        } else if (lname == L"uninstall") {
            if (!rejectValue()) return false;
            out.uninstall = true;
        } else if (lname == L"finish-cleanup") {
            if (!rejectValue()) return false;
            if (!out.finishCleanup) ++modeCount;
            out.finishCleanup = true;
        } else if (lname == L"dir") {
            if (!takeValue()) return false;
            out.dir = StripPairedQuotes(value);
            out.dirSpecified = true;
        } else if (lname == L"input-dir") {
            if (!takeValue()) return false;
            out.inputDir = StripPairedQuotes(value);
        } else if (lname == L"manifest") {
            if (!takeValue()) return false;
            out.manifest = StripPairedQuotes(value);
        } else if (lname == L"out") {
            if (!takeValue()) return false;
            out.out = StripPairedQuotes(value);
        } else if (lname == L"stub") {
            if (!takeValue()) return false;
            out.stub = StripPairedQuotes(value);
            out.stubSpecified = true;
        } else if (lname == L"also-remove") {
            if (!takeValue()) return false;
            out.alsoRemove = StripPairedQuotes(value);
        } else if (lname == L"wait-pid") {
            if (!takeValue()) return false;
            std::wstring w = TrimWs(value);
            if (w.empty()) {
                err = L"参数 --wait-pid 取值非法";
                return false;
            }
            uint64_t v = 0;
            std::string narrow;
            if (!WideToUtf8(w, narrow)) {
                err = L"参数 --wait-pid 取值非法";
                return false;
            }
            auto res = std::from_chars(narrow.data(), narrow.data() + narrow.size(), v);
            if (res.ec != std::errc() || res.ptr != narrow.data() + narrow.size()) {
                err = L"参数 --wait-pid 取值非法";
                return false;
            }
            out.waitPid = (uint32_t)v;
        } else if (lname == L"remove-root-if-empty") {
            if (hasValue) {
                out.removeRootIfEmpty = (value == L"1" || LowerAscii(value) == L"true");
            } else {
                out.removeRootIfEmpty = true;
            }
        } else {
            err = L"未知参数：" + a;
            return false;
        }
    }
    if (modeCount > 1) {
        err = L"参数冲突：--self-test / --pack / --verify / --finish-cleanup 只能指定一种";
        return false;
    }
    if (out.pack) {
        if (out.inputDir.empty() || out.manifest.empty() || out.out.empty()) {
            err = L"--pack 需要同时提供 --input-dir、--manifest 与 --out";
            return false;
        }
    }
    if (out.verify && out.verifyPath.empty()) {
        err = L"--verify 需要提供安装器文件路径";
        return false;
    }
    return true;
}

bool HasSilentToken(const std::vector<std::wstring>& args) {
    for (const auto& a : args) {
        std::wstring sw;
        if (a.size() >= 2 && a[0] == L'-' && a[1] == L'-') {
            sw = a.substr(2);
        } else if (a.size() >= 2 && (a[0] == L'/' || a[0] == L'-')) {
            sw = a.substr(1);
        } else {
            continue;
        }
        std::wstring lname = LowerAscii(sw);
        if (lname == L"silent" || lname == L"verysilent") return true;
    }
    return false;
}

std::vector<std::wstring> CommandLineArgs() {
    std::vector<std::wstring> out;
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    if (argv == nullptr) return out;
    for (int i = 1; i < argc; ++i) out.emplace_back(argv[i]);
    ::LocalFree(argv);
    return out;
}

// ---------------------------------------------------------------------------
// 默认安装目录
// ---------------------------------------------------------------------------
std::wstring DefaultInstallDir() {
    std::wstring base;
    wchar_t buf[1024] = {};
    DWORD n = ::GetEnvironmentVariableW(L"LOCALAPPDATA", buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n > 0 && n < (DWORD)(sizeof(buf) / sizeof(buf[0]))) base.assign(buf, n);
    if (base.empty()) {
        PWSTR p = nullptr;
        if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)) && p != nullptr) {
            base = p;
            ::CoTaskMemFree(p);
        }
    }
    if (base.empty()) {
        wchar_t p2[MAX_PATH] = {};
        if (SUCCEEDED(::SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, nullptr, 0, p2))) base = p2;
    }
    base = StripTrailingSlashes(base);
    if (base.empty()) return L"C:\\ProgramData\\Netmusic";
    return base + L"\\Programs\\Netmusic";
}

// ---------------------------------------------------------------------------
// 安装核心
// ---------------------------------------------------------------------------
using ProgressFn = std::function<void(const std::wstring& status, const std::wstring& detail, int percent)>;

struct InstallOutcome {
    std::wstring installDir;
    std::wstring modelDir;
    std::string version;
    std::string mode;
    size_t fileCount = 0;
    bool upgraded = false;
};

struct StagingGuard {
    std::wstring path;
    ~StagingGuard() {
        if (!path.empty()) {
            std::error_code ec;
            fs::remove_all(fs::path(path), ec);
        }
    }
};

int InstallPackage(const std::wstring& dirRaw, const std::vector<unsigned char>& containerBytes,
                   const std::vector<unsigned char>& uninstallerBytes, const ProgressFn& progress, std::wstring& err,
                   InstallOutcome& outcome) {
    outcome = InstallOutcome{};

    PackageInfo info;
    if (!ParsePackage(containerBytes, info, err)) return kExitBadPayload;

    for (const auto& e : info.entries) {
        std::wstring why;
        if (IsBlacklistedRelPath(e.relPathW, &why)) {
            err = L"安装包包含不允许安装的文件：" + e.relPathW + L"（" + why + L"）";
            return kExitBadPayload;
        }
    }

    std::wstring dir;
    if (!NormalizeInstallDir(dirRaw, dir, err)) return kExitBadArgs;

    size_t maxRel = 0;
    for (const auto& e : info.entries) maxRel = std::max(maxRel, e.relPathW.size());
    maxRel = std::max<size_t>(maxRel, std::wstring(L"uninstall.exe").size());
    if (dir.size() + 1 + maxRel >= kMaxInstallDirLen) {
        err = L"安装路径过长（安装目录与文件名合计需少于 240 个字符），请选择更短的安装位置";
        return kExitBadArgs;
    }

    // ---- 阶段一：全部在内存中校验，任何失败都不碰磁盘 ----
    if (progress) progress(L"校验安装包…", L"", 0);
    {
        std::vector<unsigned char> tmp;
        const int total = (int)info.entries.size();
        for (int i = 0; i < total; ++i) {
            if (!ExtractEntry(containerBytes, info, (size_t)i, tmp, err)) return kExitBadPayload;
            if (progress) progress(L"校验安装包…", Utf8ToWide(info.entries[(size_t)i].relPath), 30 * (i + 1) / (total > 0 ? total : 1));
        }
    }

    // ---- 阶段二：准备暂存目录（RAII 保证清理） ----
    std::error_code ec;
    const bool existedBefore = fs::exists(fs::path(dir), ec);

    bool oldManifestValid = false;
    bool oldCreatedRoot = false;
    std::vector<std::string> oldFiles;
    {
        const std::wstring oldManifestPath = dir + L"\\.netmusic-install.json";
        if (fs::exists(fs::path(oldManifestPath), ec)) {
            std::vector<unsigned char> mb;
            std::wstring ignored;
            if (ReadWholeFile(oldManifestPath, mb, ignored)) {
                std::vector<std::string> f;
                bool cr = false;
                std::wstring merr;
                if (ParseInstallManifest(mb, f, cr, merr)) {
                    oldManifestValid = true;
                    oldFiles = std::move(f);
                    oldCreatedRoot = cr;
                }
            }
        }
    }
    const bool createdRoot = oldManifestValid ? oldCreatedRoot : !existedBefore;

    std::vector<std::string> outFiles;
    outFiles.reserve(info.entries.size() + 1);
    for (const auto& e : info.entries) outFiles.push_back(e.relPath);
    outFiles.push_back("uninstall.exe");
    std::sort(outFiles.begin(), outFiles.end());

    std::vector<std::string> obsolete;
    if (oldManifestValid) {
        for (const auto& f : oldFiles) {
            if (!std::binary_search(outFiles.begin(), outFiles.end(), f)) obsolete.push_back(f);
        }
    }

    const DWORD pid = ::GetCurrentProcessId();
    const std::wstring staging = dir + L"\\.netmusic-setup-" + std::to_wstring(pid) + L".tmp";
    const std::wstring stagingFiles = staging + L"\\files";
    const std::wstring stagingBackup = staging + L"\\backup";

    bool createdInstallDir = false;
    if (!fs::exists(fs::path(dir), ec)) {
        if (!CreateDirTreeSimple(dir)) {
            err = L"无法创建安装目录：" + dir;
            return kExitWriteFailed;
        }
        createdInstallDir = true;
    } else if (!fs::is_directory(fs::path(dir), ec)) {
        err = L"安装位置已存在同名文件而不是目录：" + dir;
        return kExitWriteFailed;
    }
    if (fs::exists(fs::path(staging), ec)) fs::remove_all(fs::path(staging), ec);
    if (!CreateDirTreeSimple(stagingFiles) || !CreateDirTreeSimple(stagingBackup)) {
        err = L"无法创建暂存目录：" + staging;
        if (createdInstallDir) ::RemoveDirectoryW(dir.c_str());
        return kExitWriteFailed;
    }
    StagingGuard guard{staging};

    auto dropCreatedRoot = [&]() {
        if (createdInstallDir) {
            ::RemoveDirectoryW(staging.c_str());
            ::RemoveDirectoryW(dir.c_str());
        }
    };

    // ---- 阶段三：写入暂存文件并逐文件重读校验 ----
    std::vector<std::pair<std::string, std::string>> fileSha;
    {
        std::vector<unsigned char> data;
        const int total = (int)info.entries.size();
        for (int i = 0; i < total; ++i) {
            const EntryMeta& e = info.entries[(size_t)i];
            if (!ExtractEntry(containerBytes, info, (size_t)i, data, err)) {
                dropCreatedRoot();
                return kExitBadPayload;
            }
            const std::wstring relNative = RelToNative(e.relPathW);
            if (!EnsureParentDirs(stagingFiles, relNative, err)) {
                dropCreatedRoot();
                return kExitWriteFailed;
            }
            const std::wstring target = stagingFiles + L"\\" + relNative;
            if (!WriteWholeFile(target, data.data(), data.size(), err)) {
                dropCreatedRoot();
                return kExitWriteFailed;
            }
            std::vector<unsigned char> back;
            if (!ReadWholeFile(target, back, err)) {
                dropCreatedRoot();
                return kExitWriteFailed;
            }
            unsigned char digest[32];
            if (back.size() != data.size() || !Sha256::Hash(back.data(), back.size(), digest) ||
                std::memcmp(digest, e.sha256, 32) != 0) {
                err = L"暂存文件写入校验失败：" + e.relPathW;
                dropCreatedRoot();
                return kExitWriteFailed;
            }
            fileSha.emplace_back(e.relPath, HexLower(e.sha256, 32));
            if (progress) progress(L"正在写入文件…", e.relPathW, 30 + 45 * (i + 1) / (total > 0 ? total : 1));
        }
    }

    // 自身覆盖保护：目标 uninstall.exe 就是当前正在运行的 exe 时跳过覆盖
    const std::wstring modulePath = ModulePath();
    const std::wstring uninstallTarget = dir + L"\\uninstall.exe";
    const bool skipSelfOverwrite = !modulePath.empty() && EqualsNoCase(modulePath, uninstallTarget);
    {
        std::string uninstallSha;
        bool haveSha = false;
        if (skipSelfOverwrite) {
            std::vector<unsigned char> existing;
            std::wstring ignored;
            unsigned char d[32];
            if (ReadWholeFile(uninstallTarget, existing, ignored) && Sha256::Hash(existing.data(), existing.size(), d)) {
                uninstallSha = HexLower(d, 32);
                haveSha = true;
            }
        }
        if (!haveSha) {
            unsigned char d[32];
            if (!Sha256::Hash(uninstallerBytes.data(), uninstallerBytes.size(), d)) {
                err = L"SHA-256 计算失败";
                dropCreatedRoot();
                return kExitWriteFailed;
            }
            uninstallSha = HexLower(d, 32);
        }
        fileSha.emplace_back("uninstall.exe", uninstallSha);
    }

    const std::wstring stagingUninstall = staging + L"\\uninstall.exe";
    if (!skipSelfOverwrite) {
        if (!WriteWholeFile(stagingUninstall, uninstallerBytes.data(), uninstallerBytes.size(), err)) {
            dropCreatedRoot();
            return kExitWriteFailed;
        }
    }

    const std::string manifestJson = BuildInstallManifestJson(info.version, info.mode, dir, createdRoot, outFiles, fileSha);
    const std::wstring stagingManifest = staging + L"\\.netmusic-install.json";
    if (!WriteWholeFile(stagingManifest, manifestJson.data(), manifestJson.size(), err)) {
        dropCreatedRoot();
        return kExitWriteFailed;
    }

    // ---- 阶段四：提交（备份旧文件 → 原子移动新文件） ----
    struct Placed {
        std::wstring relNative;
        bool hadBackup = false;
    };
    std::vector<Placed> placed;
    bool manifestBackedUp = false;
    const std::wstring manifestFinal = dir + L"\\.netmusic-install.json";

    auto rollback = [&]() {
        for (auto it = placed.rbegin(); it != placed.rend(); ++it) {
            const std::wstring fin = dir + L"\\" + it->relNative;
            ::DeleteFileW(fin.c_str());
            if (it->hadBackup) {
                const std::wstring bkp = stagingBackup + L"\\" + it->relNative;
                if (::GetFileAttributesW(bkp.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    if (!::MoveFileExW(bkp.c_str(), fin.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                        ::CopyFileW(bkp.c_str(), fin.c_str(), FALSE);
                    }
                }
            }
            TryRemoveEmptyDirChain(dir, it->relNative);
        }
        if (manifestBackedUp) {
            ::DeleteFileW(manifestFinal.c_str());
            ::MoveFileExW((stagingBackup + L"\\.netmusic-install.json").c_str(), manifestFinal.c_str(),
                          MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        }
        if (createdInstallDir) {
            ::RemoveDirectoryW(staging.c_str());
            ::RemoveDirectoryW(dir.c_str());
        }
    };

    auto failCommit = [&](const std::wstring& msg) -> int {
        err = msg;
        rollback();
        return kExitWriteFailed;
    };

    {
        const int total = (int)outFiles.size();
        for (int i = 0; i < total; ++i) {
            const std::string& relUtf8 = outFiles[(size_t)i];
            const std::wstring relW = Utf8ToWide(relUtf8);
            const std::wstring relNative = RelToNative(relW);
            if (relUtf8 == "uninstall.exe" && skipSelfOverwrite) continue;
            const std::wstring src = (relUtf8 == "uninstall.exe") ? stagingUninstall : (stagingFiles + L"\\" + relNative);
            const std::wstring dst = dir + L"\\" + relNative;
            if (!EnsureParentDirs(dir, relNative, err)) return failCommit(err);

            bool hadBackup = false;
            const std::wstring bkp = stagingBackup + L"\\" + relNative;
            if (::GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES) {
                if (!CreateDirTreeSimple(ParentDirOf(bkp)) || !::MoveFileExW(dst.c_str(), bkp.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                    const DWORD e = ::GetLastError();
                    if (e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED || e == ERROR_LOCK_VIOLATION) {
                        return failCommit(L"文件正被占用（可能 FL Studio 正在加载插件，请关闭 FL Studio 后重试）：" + dst);
                    }
                    return failCommit(L"备份原文件失败：" + dst + L"（" + Win32ErrText(e) + L"）");
                }
                hadBackup = true;
            }
            if (!::MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_WRITE_THROUGH)) {
                const DWORD e = ::GetLastError();
                if (hadBackup) ::MoveFileExW(bkp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
                if (e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED || e == ERROR_LOCK_VIOLATION) {
                    return failCommit(L"文件正被占用（可能 FL Studio 正在加载插件，请关闭 FL Studio 后重试）：" + dst);
                }
                return failCommit(L"写入文件失败：" + dst + L"（" + Win32ErrText(e) + L"）");
            }
            placed.push_back(Placed{relNative, hadBackup});
            if (progress) progress(L"正在提交文件…", relW, 75 + 20 * (i + 1) / (total > 0 ? total : 1));
        }
    }

    // 安装清单最后原子替换
    if (::GetFileAttributesW(manifestFinal.c_str()) != INVALID_FILE_ATTRIBUTES) {
        const std::wstring bkp = stagingBackup + L"\\.netmusic-install.json";
        if (!CreateDirTreeSimple(stagingBackup) || !::MoveFileExW(manifestFinal.c_str(), bkp.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            return failCommit(L"备份旧安装清单失败：" + manifestFinal + L"（" + Win32ErrText(::GetLastError()) + L"）");
        }
        manifestBackedUp = true;
    }
    if (!::MoveFileExW(stagingManifest.c_str(), manifestFinal.c_str(), MOVEFILE_WRITE_THROUGH)) {
        return failCommit(L"写入安装清单失败：" + manifestFinal + L"（" + Win32ErrText(::GetLastError()) + L"）");
    }

    // ---- 阶段五：清理升级遗留（尽力而为，失败仅忽略） ----
    if (progress) progress(L"清理旧版本文件…", L"", 98);
    for (const auto& relUtf8 : obsolete) {
        const std::wstring relW = Utf8ToWide(relUtf8);
        if (relW.empty() || !IsSafeRelPath(relW, nullptr)) continue;
        const std::wstring relNative = RelToNative(relW);
        const std::wstring full = FullPathOf(dir + L"\\" + relNative);
        if (!IsUnderDirNoCase(dir, full)) continue;
        if (::GetFileAttributesW(full.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ::DeleteFileW(full.c_str());
            TryRemoveEmptyDirChain(dir, relNative);
        }
    }

    outcome.installDir = dir;
    outcome.modelDir = dir + L"\\model";
    outcome.version = info.version;
    outcome.mode = info.mode;
    outcome.fileCount = outFiles.size();
    outcome.upgraded = oldManifestValid;
    if (progress) progress(L"安装完成", L"", 100);
    return kExitOk;
}

// ---------------------------------------------------------------------------
// 卸载核心
// ---------------------------------------------------------------------------
int UninstallFromDir(const std::wstring& dirRaw, const ProgressFn& progress, const std::function<void(bool)>& onDone,
                     std::wstring& normDirOut, std::wstring& err) {
    normDirOut.clear();
    std::wstring dir;
    if (!NormalizeInstallDir(dirRaw, dir, err)) return kExitUninstallFailed;
    normDirOut = dir;

    const std::wstring manifestPath = dir + L"\\.netmusic-install.json";
    std::vector<unsigned char> manifestBytes;
    std::error_code ec;
    if (!fs::exists(fs::path(manifestPath), ec) || !ReadWholeFile(manifestPath, manifestBytes, err)) {
        err = L"未找到有效安装清单，为防误删已拒绝卸载";
        return kExitNoManifest;
    }
    std::vector<std::string> files;
    bool createdRoot = false;
    std::wstring merr;
    if (!ParseInstallManifest(manifestBytes, files, createdRoot, merr)) {
        err = L"安装清单无效，为防误删已拒绝卸载（" + merr + L"）";
        return kExitNoManifest;
    }

    // 先做全量路径安全校验：任何一条越界即整体拒绝
    std::vector<std::wstring> relNatives;
    relNatives.reserve(files.size());
    for (const auto& f : files) {
        std::wstring relW = Utf8ToWide(f);
        std::wstring why;
        if (relW.empty() || !IsSafeRelPath(relW, &why)) {
            err = L"安装清单包含非法路径，为防误删已拒绝卸载：" + relW;
            return kExitNoManifest;
        }
        std::wstring relNative = RelToNative(relW);
        std::wstring full = FullPathOf(dir + L"\\" + relNative);
        if (!IsUnderDirNoCase(dir, full)) {
            err = L"安装清单包含越界路径，为防误删已拒绝卸载：" + relW;
            return kExitNoManifest;
        }
        relNatives.push_back(relNative);
    }

    int failures = 0;
    std::wstring firstErr;
    auto noteFail = [&](const std::wstring& path, DWORD code) {
        ++failures;
        if (firstErr.empty()) firstErr = L"无法删除文件（可能正被占用）：" + path + L"（" + Win32ErrText(code) + L"）";
    };

    // 当前进程是否就在安装目录内（典型：运行 <InstallDir>\uninstall.exe）
    const std::wstring modulePath = ModulePath();
    const std::wstring moduleFull = FullPathOf(modulePath);
    const bool selfInside = !moduleFull.empty() && IsUnderDirNoCase(dir, moduleFull);

    const int total = (int)relNatives.size();
    for (int i = 0; i < total; ++i) {
        const std::wstring full = dir + L"\\" + relNatives[(size_t)i];
        // 正在运行的自身 exe 无法删除，交给 --finish-cleanup 子进程处理
        if (selfInside && EqualsNoCase(FullPathOf(full), moduleFull)) {
            if (progress) progress(L"正在删除文件…", relNatives[(size_t)i], 90 * (i + 1) / (total > 0 ? total : 1));
            continue;
        }
        if (!::DeleteFileW(full.c_str())) {
            const DWORD e = ::GetLastError();
            if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) noteFail(full, e);
        }
        if (progress) progress(L"正在删除文件…", relNatives[(size_t)i], 90 * (i + 1) / (total > 0 ? total : 1));
    }
    if (!::DeleteFileW(manifestPath.c_str())) {
        const DWORD e = ::GetLastError();
        if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) noteFail(manifestPath, e);
    }

    // 空目录清理（由深到浅，非递归）
    {
        std::vector<std::wstring> dirs;
        for (const auto& relNative : relNatives) {
            size_t pos = 0;
            while ((pos = relNative.find(L'\\', pos)) != std::wstring::npos) {
                dirs.push_back(relNative.substr(0, pos));
                ++pos;
            }
        }
        dirs.push_back(L"model");
        std::sort(dirs.begin(), dirs.end());
        dirs.erase(std::unique(dirs.begin(), dirs.end()), dirs.end());
        std::sort(dirs.begin(), dirs.end(), [](const std::wstring& a, const std::wstring& b) {
            size_t ca = (size_t)std::count(a.begin(), a.end(), L'\\');
            size_t cb = (size_t)std::count(b.begin(), b.end(), L'\\');
            if (ca != cb) return ca > cb;
            return a.size() > b.size();
        });
        for (const auto& d : dirs) ::RemoveDirectoryW((dir + L"\\" + d).c_str());
    }

    if (selfInside) {
        wchar_t tmpBase[MAX_PATH * 2] = {};
        DWORD tn = ::GetTempPathW((DWORD)(sizeof(tmpBase) / sizeof(tmpBase[0])), tmpBase);
        std::wstring tmpDir = (tn > 0) ? std::wstring(tmpBase, tn) : std::wstring(L".");
        while (!tmpDir.empty() && tmpDir.back() == L'\\') tmpDir.pop_back();
        const std::wstring tempExe = tmpDir + L"\\netmusic-uninstall-cleanup-" + std::to_wstring(::GetCurrentProcessId()) + L".exe";
        if (!::CopyFileW(moduleFull.c_str(), tempExe.c_str(), FALSE)) {
            err = L"无法创建卸载清理程序：" + tempExe + L"（" + Win32ErrText(::GetLastError()) + L"）";
            return kExitUninstallFailed;
        }
        if (onDone) onDone(true);
        std::wstring cmd;
        cmd.reserve(256 + tempExe.size() + moduleFull.size() + dir.size());
        cmd = L"\"" + tempExe + L"\" --finish-cleanup --wait-pid=" + std::to_wstring(::GetCurrentProcessId()) + L" --dir=\"" + dir +
              L"\"";
        if (!moduleFull.empty()) cmd += L" --also-remove=\"" + moduleFull + L"\"";
        if (createdRoot) cmd += L" --remove-root-if-empty=1";
        std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
        mutableCmd.push_back(L'\0');
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!::CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            err = L"无法启动卸载清理程序：" + Win32ErrText(::GetLastError());
            return kExitUninstallFailed;
        }
        ::CloseHandle(pi.hThread);
        ::CloseHandle(pi.hProcess);
        if (failures > 0) {
            err = firstErr;
            return kExitUninstallFailed;
        }
        if (progress) progress(L"卸载完成", L"", 100);
        return kExitOk;
    }

    // 不在安装目录内：同步清理
    if (createdRoot) ::RemoveDirectoryW(dir.c_str());
    if (onDone) onDone(false);
    if (failures > 0) {
        err = firstErr;
        return kExitUninstallFailed;
    }
    if (progress) progress(L"卸载完成", L"", 100);
    return kExitOk;
}

// --finish-cleanup：等待父进程退出 → 删除原 uninstall.exe → 清理空目录 → 自删（延迟/后台 cmd）
int RunFinishCleanup(const Options& opt) {
    std::wstring dir;
    if (!opt.dir.empty()) {
        std::wstring err;
        if (!NormalizeInstallDir(opt.dir, dir, err)) dir.clear();
    }
    if (opt.waitPid != 0) {
        HANDLE h = ::OpenProcess(SYNCHRONIZE, FALSE, (DWORD)opt.waitPid);
        if (h != nullptr) {
            ::WaitForSingleObject(h, 30000);
            ::CloseHandle(h);
        }
    }
    if (!opt.alsoRemove.empty()) {
        for (int i = 0; i < 30; ++i) {
            if (::GetFileAttributesW(opt.alsoRemove.c_str()) == INVALID_FILE_ATTRIBUTES) break;
            if (::DeleteFileW(opt.alsoRemove.c_str())) break;
            ::Sleep(100);
        }
    }
    if (!dir.empty()) {
        std::vector<std::wstring> dirs;
        std::error_code ec;
        fs::recursive_directory_iterator it(fs::path(dir), fs::directory_options::skip_permission_denied, ec);
        fs::recursive_directory_iterator end;
        if (!ec) {
            for (; it != end; it.increment(ec)) {
                if (ec) break;
                std::error_code e2;
                auto st = it->symlink_status(e2);
                if (e2) continue;
                if (st.type() == fs::file_type::directory) dirs.push_back(it->path().wstring());
                if (it.depth() > 32) it.disable_recursion_pending();
            }
        }
        std::sort(dirs.begin(), dirs.end(), [](const std::wstring& a, const std::wstring& b) { return a.size() > b.size(); });
        for (const auto& d : dirs) ::RemoveDirectoryW(d.c_str());
        ::RemoveDirectoryW((dir + L"\\model").c_str());
        if (opt.removeRootIfEmpty) ::RemoveDirectoryW(dir.c_str());
    }
    const std::wstring self = ModulePath();
    if (!self.empty()) {
        ::MoveFileExW(self.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        std::wstring cmd = L"cmd.exe /d /q /c ping -n 2 127.0.0.1 > nul & del /f /q \"" + self + L"\"";
        std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
        mutableCmd.push_back(L'\0');
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (::CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            ::CloseHandle(pi.hThread);
            ::CloseHandle(pi.hProcess);
        }
    }
    return kExitOk;
}

// ---------------------------------------------------------------------------
// --verify
// ---------------------------------------------------------------------------
int RunVerify(const Options& opt) {
    const std::wstring path = FullPathOf(opt.verifyPath).empty() ? opt.verifyPath : FullPathOf(opt.verifyPath);
    std::vector<unsigned char> bytes;
    std::wstring err;
    if (!ReadWholeFile(path, bytes, err)) {
        OutLine(L"verify=fail");
        OutLine(L"error=" + err);
        ErrLine(L"error=" + err);
        return kExitBadPayload;
    }
    PackageInfo info;
    if (!ParseAndVerifyPackage(bytes, info, err)) {
        OutLine(L"verify=fail");
        OutLine(L"error=" + err);
        ErrLine(L"error=" + err);
        return kExitBadPayload;
    }
    OutLine(L"verify=ok entries=" + std::to_wstring(info.entries.size()) + L" version=" + Utf8ToWide(info.version) + L" mode=" +
            Utf8ToWide(info.mode));
    return kExitOk;
}

// ---------------------------------------------------------------------------
// --pack
// ---------------------------------------------------------------------------
int RunPack(const Options& opt) {
    auto fail = [&](const std::wstring& msg) -> int {
        OutLine(L"pack=fail");
        OutLine(L"error=" + msg);
        ErrLine(L"error=" + msg);
        return kExitBadArgs;
    };

    std::wstring inputDirNorm;
    {
        std::wstring e;
        if (!NormalizeInstallDir(opt.inputDir, inputDirNorm, e)) return fail(L"--input-dir 无效：" + e);
    }
    if (!fs::is_directory(fs::path(inputDirNorm))) return fail(L"--input-dir 不是目录：" + inputDirNorm);

    std::vector<unsigned char> manifestRaw;
    {
        std::wstring e;
        if (!ReadWholeFile(opt.manifest, manifestRaw, e)) return fail(L"无法读取 manifest：" + e);
    }
    std::string manifestText(manifestRaw.begin(), manifestRaw.end());
    if (manifestText.size() >= 3 && (unsigned char)manifestText[0] == 0xEF && (unsigned char)manifestText[1] == 0xBB &&
        (unsigned char)manifestText[2] == 0xBF) {
        manifestText.erase(0, 3);
    }
    JsonValue root;
    std::wstring jerr;
    if (!ParseJsonText(manifestText, root, jerr)) return fail(L"manifest JSON 解析失败：" + jerr);
    if (root.type != JsonValue::Type::Object) return fail(L"manifest 根节点不是 JSON 对象");

    const JsonValue* vVersion = root.Find(L"version");
    if (vVersion == nullptr || vVersion->type != JsonValue::Type::String) return fail(L"manifest 缺少 version 字符串");
    std::string version;
    if (!WideToUtf8(vVersion->str, version) || !IsValidVersionString(version)) {
        return fail(L"manifest 的 version 必须为 major.minor.patch（纯数字，长度不超过 32）");
    }
    const JsonValue* vMode = root.Find(L"mode");
    if (vMode == nullptr || vMode->type != JsonValue::Type::String) return fail(L"manifest 缺少 mode 字符串");
    std::string mode;
    if (!WideToUtf8(vMode->str, mode) || !IsValidModeString(mode)) {
        return fail(L"manifest 的 mode 非法（仅允许 1..64 个 [A-Za-z0-9-] 字符）");
    }
    const JsonValue* vEntries = root.Find(L"entries");
    if (vEntries == nullptr || vEntries->type != JsonValue::Type::Array) return fail(L"manifest 缺少 entries 数组");
    if (vEntries->items.empty() || vEntries->items.size() > kMaxEntries) return fail(L"manifest 的 entries 数量非法（需为 1..4096）");

    std::vector<PackEntry> entries;
    entries.reserve(vEntries->items.size());
    for (size_t i = 0; i < vEntries->items.size(); ++i) {
        const JsonValue& item = vEntries->items[i];
        const std::wstring where = L"entries[" + std::to_wstring(i) + L"]";
        if (item.type != JsonValue::Type::Object) return fail(where + L" 不是对象");
        const JsonValue* p = item.Find(L"path");
        const JsonValue* s = item.Find(L"size");
        const JsonValue* h = item.Find(L"sha256");
        if (p == nullptr || p->type != JsonValue::Type::String) return fail(where + L" 缺少 path 字符串");
        if (s == nullptr) return fail(where + L" 缺少 size");
        if (h == nullptr || h->type != JsonValue::Type::String) return fail(where + L" 缺少 sha256 字符串");
        std::string rel;
        if (!WideToUtf8(p->str, rel) || rel.empty() || rel.size() > kMaxPathLen) return fail(where + L" 的 path 长度非法");
        std::wstring why;
        if (!IsSafeRelPath(p->str, &why)) return fail(where + L" 的 path 不安全：" + p->str + L"（" + why + L"）");
        uint64_t size = 0;
        if (!JsonToU64(*s, size)) return fail(where + L" 的 size 必须是非负整数");
        if (size > kMaxEntrySize) return fail(where + L" 的 size 超出 256 MiB 上限");
        std::string hex;
        if (!WideToUtf8(h->str, hex)) return fail(where + L" 的 sha256 非法");
        unsigned char want[32];
        if (!HexToBytes32(hex, want)) return fail(where + L" 的 sha256 必须为 64 位 hex");

        const std::wstring full = inputDirNorm + L"\\" + RelToNative(p->str);
        std::error_code ec;
        const std::wstring canonFull = fs::weakly_canonical(fs::path(full), ec).wstring();
        if (ec) return fail(L"无法解析文件路径：" + full);
        if (!IsUnderDirNoCase(inputDirNorm, canonFull)) return fail(where + L" 的路径越出 --input-dir：" + p->str);

        PackEntry pe;
        pe.relPath = rel;
        std::wstring e;
        if (!ReadWholeFile(full, pe.data, e)) return fail(where + L" " + e);
        if ((uint64_t)pe.data.size() != size) {
            return fail(where + L" 的大小与 manifest 不符（实际 " + std::to_wstring(pe.data.size()) + L"，声明 " + std::to_wstring(size) +
                        L"）：" + p->str);
        }
        unsigned char got[32];
        if (!Sha256::Hash(pe.data.data(), pe.data.size(), got)) return fail(L"SHA-256 计算失败");
        if (std::memcmp(got, want, 32) != 0) return fail(where + L" 的 SHA-256 与 manifest 不符：" + p->str);
        entries.push_back(std::move(pe));
    }

    // stub
    std::vector<unsigned char> stubBytes;
    {
        std::wstring stubPath;
        if (opt.stubSpecified) {
            stubPath = opt.stub;
        } else {
            stubPath = ModulePath();
        }
        std::wstring e;
        if (!ReadWholeFile(stubPath, stubBytes, e)) return fail(L"无法读取 stub：" + e);
        // 若未显式指定 --stub 且自身已带合法 overlay，则截取自身 stub 部分
        if (!opt.stubSpecified && stubBytes.size() >= kFooterSize) {
            const unsigned char* f = stubBytes.data() + (stubBytes.size() - kFooterSize);
            if (std::memcmp(f, kFooterMagic, 8) == 0) {
                uint64_t po = ReadLE64(f + 8);
                uint64_t ps = ReadLE64(f + 16);
                if (po >= 64 && ps >= 40 && po <= (uint64_t)(stubBytes.size() - kFooterSize) &&
                    ps == (uint64_t)(stubBytes.size() - kFooterSize) - po) {
                    stubBytes.resize((size_t)po);
                }
            }
        }
    }

    std::vector<unsigned char> outBytes;
    std::wstring berr;
    if (!BuildPackage(stubBytes, version, mode, std::move(entries), outBytes, berr)) return fail(berr);

    const std::wstring outFull = FullPathOf(opt.out).empty() ? opt.out : FullPathOf(opt.out);
    const std::wstring outParent = ParentDirOf(outFull);
    if (!outParent.empty() && !CreateDirTreeSimple(outParent)) return fail(L"无法创建输出目录：" + outParent);
    const std::wstring tmpPath = outFull + L".tmp";
    {
        std::wstring e;
        ::DeleteFileW(tmpPath.c_str());
        if (!WriteWholeFile(tmpPath, outBytes.data(), outBytes.size(), e)) return fail(e);
    }

    // 重新读取 .tmp 做完整自验
    {
        std::vector<unsigned char> recheck;
        std::wstring e;
        if (!ReadWholeFile(tmpPath, recheck, e)) {
            ::DeleteFileW(tmpPath.c_str());
            return fail(L"自验读取失败：" + e);
        }
        PackageInfo vinfo;
        if (!ParseAndVerifyPackage(recheck, vinfo, e)) {
            ::DeleteFileW(tmpPath.c_str());
            return fail(L"打包结果自验失败：" + e);
        }
        if (recheck.size() != outBytes.size() || std::memcmp(recheck.data(), outBytes.data(), outBytes.size()) != 0) {
            ::DeleteFileW(tmpPath.c_str());
            return fail(L"打包结果自验失败：写盘内容与内存内容不一致");
        }
    }
    if (!::MoveFileExW(tmpPath.c_str(), outFull.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD e = ::GetLastError();
        ::DeleteFileW(tmpPath.c_str());
        return fail(L"无法写入输出文件：" + outFull + L"（" + Win32ErrText(e) + L"）");
    }

    unsigned char outDigest[32];
    if (!Sha256::Hash(outBytes.data(), outBytes.size(), outDigest)) return fail(L"SHA-256 计算失败");
    size_t entryCount = 0;
    {
        PackageInfo pinfo;
        std::wstring e;
        if (ParsePackage(outBytes, pinfo, e)) entryCount = pinfo.entries.size();
    }
    OutLine(L"pack=ok");
    OutLine(L"out=" + outFull);
    OutLine(L"entries=" + std::to_wstring(entryCount));
    OutLine(L"bytes=" + std::to_wstring(outBytes.size()));
    OutLine(L"sha256=" + Utf8ToWide(HexLower(outDigest, 32)));
    OutLine(L"version=" + Utf8ToWide(version));
    OutLine(L"mode=" + Utf8ToWide(mode));
    return kExitOk;
}

// ---------------------------------------------------------------------------
// 交互式 GUI
// ---------------------------------------------------------------------------
enum : int {
    IDC_TITLE_TXT = 101,
    IDC_DESC_TXT = 102,
    IDC_WARN_TXT = 103,
    IDC_DIR_LABEL = 104,
    IDC_DIR_EDIT = 105,
    IDC_BROWSE_BTN = 106,
    IDC_PREVIEW_TXT = 107,
    IDC_STATUS_TXT = 108,
    IDC_DETAIL_TXT = 109,
    IDC_PROGRESS_BAR = 110,
    IDC_INSTALL_BTN = 111,
    IDC_UNINSTALL_BTN = 112,
    IDC_CANCEL_BTN = 113,
};

struct GuiState {
    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    HWND hTitle = nullptr;
    HWND hDesc = nullptr;
    HWND hWarn = nullptr;
    HWND hDirLabel = nullptr;
    HWND hDirEdit = nullptr;
    HWND hBrowse = nullptr;
    HWND hPreview = nullptr;
    HWND hStatus = nullptr;
    HWND hDetail = nullptr;
    HWND hProgress = nullptr;
    HWND hInstall = nullptr;
    HWND hUninstall = nullptr;
    HWND hCancel = nullptr;
    HFONT font = nullptr;
    HFONT fontTitle = nullptr;
    const std::vector<unsigned char>* selfBytes = nullptr;
    bool hasPayload = false;
    bool busy = false;
    int exitCode = 0;
    std::wstring lastStatus;
    std::wstring lastDetail;
    std::wstring lastPreview;
    int lastPercent = -1;
};

GuiState* g_gui = nullptr;

void PumpMessages() {
    MSG msg;
    while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) continue;
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
}

std::wstring GetControlText(HWND h) {
    if (h == nullptr) return std::wstring();
    int n = ::GetWindowTextLengthW(h);
    if (n <= 0) return std::wstring();
    std::wstring s((size_t)n + 1, L'\0');
    int got = ::GetWindowTextW(h, s.data(), n + 1);
    s.resize((size_t)(got > 0 ? got : 0));
    return s;
}

void GuiSetProgress(GuiState* st, const std::wstring& status, const std::wstring& detail, int pct) {
    if (st == nullptr || st->hwnd == nullptr) return;
    if (status != st->lastStatus) {
        st->lastStatus = status;
        ::SetWindowTextW(st->hStatus, status.c_str());
    }
    if (detail != st->lastDetail) {
        st->lastDetail = detail;
        ::SetWindowTextW(st->hDetail, detail.c_str());
    }
    if (pct != st->lastPercent) {
        st->lastPercent = pct;
        int v = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
        ::SendMessageW(st->hProgress, PBM_SETPOS, (WPARAM)v, 0);
    }
    ::UpdateWindow(st->hwnd);
    PumpMessages();
}

void UpdatePreview(GuiState* st) {
    if (st == nullptr || st->hwnd == nullptr) return;
    std::wstring disp = TrimWs(GetControlText(st->hDirEdit));
    while (disp.size() > 3 && (disp.back() == L'\\' || disp.back() == L'/')) disp.pop_back();
    if (disp.empty()) disp = DefaultInstallDir();
    const std::wstring text = L"插件： " + disp + L"\\Netmusic.vst3\r\n模型： " + disp + L"\\model";
    if (text != st->lastPreview) {
        st->lastPreview = text;
        ::SetWindowTextW(st->hPreview, text.c_str());
    }
}

void SetButtonsEnabled(GuiState* st, BOOL enable) {
    ::EnableWindow(st->hInstall, enable);
    ::EnableWindow(st->hUninstall, enable);
    ::EnableWindow(st->hCancel, enable);
    ::EnableWindow(st->hBrowse, enable);
    ::EnableWindow(st->hDirEdit, enable);
}

std::wstring BrowseForFolder(HWND owner) {
    std::wstring result;
    IFileOpenDialog* dlg = nullptr;
    HRESULT hr = ::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg));
    if (FAILED(hr) || dlg == nullptr) return result;
    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts))) {
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    }
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item != nullptr) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p != nullptr) {
                result = p;
                ::CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return result;
}

std::wstring InstallSuccessText(const InstallOutcome& oc) {
    std::wstring msg = L"安装完成。\n\n";
    msg += L"安装位置：" + oc.installDir + L"\n";
    msg += L"插件目录：" + oc.installDir + L"\\Netmusic.vst3\n";
    msg += L"模型目录：" + oc.installDir + L"\\model（模型已自动安装到该子目录）\n\n";
    msg += L"在 FL Studio 中使用：\n";
    msg += L"1. 打开 选项 → 管理插件 → 添加自定义 VST3 搜索路径：" + oc.installDir + L"\n";
    msg += L"2. 把该路径条目登记为 VST3 类型（注册表 plugclass 设为 7、selected=1），然后重新扫描插件\n";
    msg += L"3. 加载 Netmusic 后，把解析并下载好的音频从拖拽区拖进 FL Studio 轨道即可\n\n";
    msg += L"运行时数据（登录态、缓存、日志）位于 %LOCALAPPDATA%\\NetmusicVST，不会写入安装目录。\n";
    msg += L"详细说明见：" + oc.installDir + L"\\INSTALL.md";
    return msg;
}

void GuiDoInstall(GuiState* st) {
    const std::wstring dirText = TrimWs(GetControlText(st->hDirEdit));
    if (dirText.empty()) {
        ::MessageBoxW(st->hwnd, L"请先填写安装位置。", L"Netmusic 安装程序", MB_OK | MB_ICONWARNING);
        return;
    }
    if (!st->hasPayload || st->selfBytes == nullptr) {
        ::MessageBoxW(st->hwnd, L"这不是完整安装包（缺少内嵌载荷）。", L"Netmusic 安装程序", MB_OK | MB_ICONERROR);
        return;
    }
    st->busy = true;
    SetButtonsEnabled(st, FALSE);
    GuiSetProgress(st, L"正在安装…", L"", 0);
    std::wstring err;
    InstallOutcome oc;
    const int rc = InstallPackage(dirText, *st->selfBytes, *st->selfBytes,
                                  [st](const std::wstring& status, const std::wstring& detail, int pct) {
                                      GuiSetProgress(st, status, detail, pct);
                                  },
                                  err, oc);
    st->busy = false;
    SetButtonsEnabled(st, TRUE);
    if (rc == kExitOk) {
        GuiSetProgress(st, L"安装完成", L"", 100);
        ::MessageBoxW(st->hwnd, InstallSuccessText(oc).c_str(), L"Netmusic 安装程序", MB_OK | MB_ICONINFORMATION);
    } else {
        GuiSetProgress(st, L"安装失败", L"", 0);
        const std::wstring msg = L"安装失败：\n\n" + (err.empty() ? std::wstring(L"未知错误") : err);
        ::MessageBoxW(st->hwnd, msg.c_str(), L"Netmusic 安装程序", MB_OK | MB_ICONERROR);
    }
}

void GuiDoUninstall(GuiState* st) {
    const std::wstring dirText = TrimWs(GetControlText(st->hDirEdit));
    if (dirText.empty()) {
        ::MessageBoxW(st->hwnd, L"请先填写要卸载的安装位置。", L"Netmusic 安装程序", MB_OK | MB_ICONWARNING);
        return;
    }
    std::wstring norm;
    {
        std::wstring e;
        if (!NormalizeInstallDir(dirText, norm, e)) {
            ::MessageBoxW(st->hwnd, e.c_str(), L"Netmusic 安装程序", MB_OK | MB_ICONERROR);
            return;
        }
    }
    const std::wstring confirm = L"确定要卸载该目录中的 Netmusic 插件吗？\n\n" + norm +
                                 L"\n\n只删除安装清单中列出的文件，运行时数据目录 %LOCALAPPDATA%\\NetmusicVST 不会被删除。";
    if (::MessageBoxW(st->hwnd, confirm.c_str(), L"Netmusic 安装程序", MB_YESNO | MB_ICONQUESTION) != IDYES) return;

    st->busy = true;
    SetButtonsEnabled(st, FALSE);
    GuiSetProgress(st, L"正在卸载…", L"", 0);
    std::wstring err;
    std::wstring normOut;
    bool notified = false;
    const int rc = UninstallFromDir(
        dirText,
        [st](const std::wstring& status, const std::wstring& detail, int pct) { GuiSetProgress(st, status, detail, pct); },
        [st, &normOut, &notified](bool deferred) {
            notified = true;
            std::wstring msg = L"卸载完成。\n\n已从以下目录移除安装的插件文件：\n" + normOut;
            if (deferred) msg += L"\n\n正在清理残留的 uninstall.exe 与空目录，程序随后会自动关闭。";
            msg += L"\n\n运行时数据目录 %LOCALAPPDATA%\\NetmusicVST 未被删除，如需清理请手动删除。";
            ::MessageBoxW(st->hwnd, msg.c_str(), L"Netmusic 安装程序", MB_OK | MB_ICONINFORMATION);
        },
        normOut, err);
    st->busy = false;
    SetButtonsEnabled(st, TRUE);
    if (rc == kExitOk) {
        GuiSetProgress(st, L"卸载完成", L"", 100);
        const std::wstring moduleFull = FullPathOf(ModulePath());
        if (!normOut.empty() && !moduleFull.empty() && IsUnderDirNoCase(normOut, moduleFull)) {
            ::PostMessageW(st->hwnd, WM_CLOSE, 0, 0);
        }
        return;
    }
    GuiSetProgress(st, L"卸载失败", L"", 0);
    if (!notified) {
        const std::wstring msg = L"卸载失败：\n\n" + (err.empty() ? std::wstring(L"未知错误") : err);
        ::MessageBoxW(st->hwnd, msg.c_str(), L"Netmusic 安装程序", MB_OK | MB_ICONERROR);
    }
}

HWND MakeCtl(GuiState* st, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, HFONT f) {
    HWND c = ::CreateWindowExW(0, cls, text, style | WS_CHILD | WS_VISIBLE, x, y, w, h, st->hwnd, (HMENU)(INT_PTR)id, st->hInst, nullptr);
    if (c != nullptr && f != nullptr) ::SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    return c;
}

void CreateGuiControls(GuiState* st, const Options& opt, const std::wstring& versionText) {
    st->font = ::CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    st->fontTitle = ::CreateFontW(-18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");

    const std::wstring titleText = L"Netmusic " + versionText + L" 安装程序";
    st->hTitle = MakeCtl(st, L"STATIC", titleText.c_str(), SS_LEFT, 20, 14, 580, 30, IDC_TITLE_TXT, st->fontTitle);

    const wchar_t* desc =
        L"本安装程序会把 Netmusic 插件安装到 <安装目录>\\Netmusic.vst3，模型文件自动静默跟随安装到 <安装目录>\\model（无需单独选择）。\r\n"
        L"插件运行时数据（登录态、缓存、日志）位于 %LOCALAPPDATA%\\NetmusicVST，不会写入安装目录。\r\n"
        L"本程序未做代码签名，Windows SmartScreen 可能提示“未知发布者”，选择“更多信息 → 仍要运行”即可。";
    st->hDesc = MakeCtl(st, L"STATIC", desc, SS_LEFT, 20, 52, 580, 78, IDC_DESC_TXT, st->font);

    const wchar_t* warnText = L"警告：本安装包仅限非商业研究用途，包含受限模型权重（详见 INSTALL.md）。";
    st->hWarn = MakeCtl(st, L"STATIC", warnText, SS_LEFT, 20, 136, 580, 22, IDC_WARN_TXT, st->font);
    ::ShowWindow(st->hWarn, SW_HIDE);

    st->hDirLabel = MakeCtl(st, L"STATIC", L"安装位置：", SS_LEFT, 20, 168, 120, 20, IDC_DIR_LABEL, st->font);
    st->hDirEdit = MakeCtl(st, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 20, 192, 468, 26, IDC_DIR_EDIT, st->font);
    st->hBrowse = MakeCtl(st, L"BUTTON", L"浏览…", BS_PUSHBUTTON | WS_TABSTOP, 500, 191, 100, 28, IDC_BROWSE_BTN, st->font);

    st->hPreview = MakeCtl(st, L"STATIC", L"", SS_LEFT, 20, 232, 580, 40, IDC_PREVIEW_TXT, st->font);
    st->hStatus = MakeCtl(st, L"STATIC", L"就绪", SS_LEFT, 20, 282, 580, 20, IDC_STATUS_TXT, st->font);
    st->hDetail = MakeCtl(st, L"STATIC", L"", SS_LEFT | SS_PATHELLIPSIS, 20, 304, 580, 20, IDC_DETAIL_TXT, st->font);
    st->hProgress = MakeCtl(st, PROGRESS_CLASSW, L"", PBS_SMOOTH, 20, 330, 580, 16, IDC_PROGRESS_BAR, nullptr);
    ::SendMessageW(st->hProgress, PBM_SETRANGE32, 0, 100);
    ::SendMessageW(st->hProgress, PBM_SETPOS, 0, 0);

    st->hInstall = MakeCtl(st, L"BUTTON", L"安装", BS_DEFPUSHBUTTON | WS_TABSTOP, 20, 380, 120, 34, IDC_INSTALL_BTN, st->font);
    st->hUninstall = MakeCtl(st, L"BUTTON", L"卸载已安装版本", BS_PUSHBUTTON | WS_TABSTOP, 152, 380, 150, 34, IDC_UNINSTALL_BTN, st->font);
    st->hCancel = MakeCtl(st, L"BUTTON", L"取消/退出", BS_PUSHBUTTON | WS_TABSTOP, 480, 380, 120, 34, IDC_CANCEL_BTN, st->font);

    const std::wstring initialDir = opt.dirSpecified ? opt.dir : DefaultInstallDir();
    ::SetWindowTextW(st->hDirEdit, initialDir.c_str());
    UpdatePreview(st);
}

LRESULT CALLBACK SetupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    GuiState* st = reinterpret_cast<GuiState*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            st = static_cast<GuiState*>(cs->lpCreateParams);
            if (st != nullptr) {
                st->hwnd = hwnd;
                ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
                g_gui = st;
            }
            return ::DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        case WM_CREATE: {
            CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            const Options* opt = static_cast<const Options*>(cs->lpCreateParams);
            (void)opt;
            return 0;
        }
        case WM_TIMER: {
            if (wParam == 1 && st != nullptr && !st->busy) UpdatePreview(st);
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND ctl = reinterpret_cast<HWND>(lParam);
            ::SetBkMode(hdc, TRANSPARENT);
            if (g_gui != nullptr && ctl == g_gui->hWarn) ::SetTextColor(hdc, RGB(0xB0, 0x1C, 0x1C));
            return (LRESULT)::GetSysColorBrush(COLOR_BTNFACE);
        }
        case WM_COMMAND: {
            if (st == nullptr) return 0;
            const int id = LOWORD(wParam);
            if (id == IDC_BROWSE_BTN) {
                if (st->busy) return 0;
                const std::wstring picked = BrowseForFolder(st->hwnd);
                if (!picked.empty()) {
                    ::SetWindowTextW(st->hDirEdit, picked.c_str());
                    UpdatePreview(st);
                }
                return 0;
            }
            if (id == IDC_INSTALL_BTN) {
                if (!st->busy) GuiDoInstall(st);
                return 0;
            }
            if (id == IDC_UNINSTALL_BTN) {
                if (!st->busy) GuiDoUninstall(st);
                return 0;
            }
            if (id == IDC_CANCEL_BTN) {
                if (st->busy) return 0;
                ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            return 0;
        }
        case WM_CLOSE: {
            if (st != nullptr && st->busy) return 0;
            ::DestroyWindow(hwnd);
            return 0;
        }
        case WM_DESTROY: {
            ::KillTimer(hwnd, 1);
            if (st != nullptr) {
                if (st->font != nullptr) ::DeleteObject(st->font);
                if (st->fontTitle != nullptr) ::DeleteObject(st->fontTitle);
                st->font = nullptr;
                st->fontTitle = nullptr;
                st->hwnd = nullptr;
            }
            g_gui = nullptr;
            ::PostQuitMessage(0);
            return 0;
        }
        default: break;
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

int RunGui(HINSTANCE hInst, const Options& opt, const std::vector<unsigned char>& selfBytes, const PackageInfo& info, bool hasPayload) {
    ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ::SetProcessDPIAware();
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES;
    ::InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = SetupWndProc;
    wc.hInstance = hInst;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = ::LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"NetmusicSetupWindow";
    ::RegisterClassExW(&wc);

    GuiState st;
    st.hInst = hInst;
    st.selfBytes = &selfBytes;
    st.hasPayload = hasPayload;

    RECT rc{0, 0, 620, 440};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    ::AdjustWindowRectEx(&rc, style, FALSE, 0);
    const int winW = rc.right - rc.left;
    const int winH = rc.bottom - rc.top;
    const int screenW = ::GetSystemMetrics(SM_CXSCREEN);
    const int screenH = ::GetSystemMetrics(SM_CYSCREEN);
    const int posX = (screenW - winW) / 2;
    const int posY = (screenH - winH) / 2;
    const std::wstring versionText = hasPayload ? Utf8ToWide(info.version) : std::wstring(NETMUSIC_VERSION_STRING);
    const std::wstring caption = L"Netmusic " + versionText + L" 安装程序";

    HWND hwnd = ::CreateWindowExW(0, wc.lpszClassName, caption.c_str(), style, posX, posY, winW, winH, nullptr, nullptr, hInst, &st);
    if (hwnd == nullptr) {
        ::CoUninitialize();
        return kExitWriteFailed;
    }
    st.hwnd = hwnd;
    ::SetWindowTextW(hwnd, caption.c_str());
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)&st);
    g_gui = &st;
    CreateGuiControls(&st, opt, versionText);
    if (hasPayload && info.mode != "public") ::ShowWindow(st.hWarn, SW_SHOW);
    ::SetTimer(hwnd, 1, 200, nullptr);
    ::ShowWindow(hwnd, SW_SHOWDEFAULT);
    ::UpdateWindow(hwnd);
    ::SetForegroundWindow(hwnd);

    MSG msg;
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
    g_gui = nullptr;
    ::CoUninitialize();
    return st.exitCode;
}

// ---------------------------------------------------------------------------
// 自测
// ---------------------------------------------------------------------------
int g_assertCount = 0;
int g_assertFail = 0;

void CheckImpl(bool ok, int index, const char* expr) {
    if (!ok) {
        ++g_assertFail;
        ErrLine(L"自测断言失败 #" + std::to_wstring(index) + L": " + Utf8ToWide(std::string(expr)));
    }
}

#define CHECK(cond)                                 \
    do {                                            \
        ++g_assertCount;                            \
        CheckImpl(!!(cond), g_assertCount, #cond);  \
    } while (0)

struct TempRootGuard {
    std::wstring path;
    ~TempRootGuard() {
        if (!path.empty()) {
            std::error_code ec;
            fs::remove_all(fs::path(path), ec);
        }
    }
};

bool DirHasStagingResidue(const std::wstring& dir) {
    std::error_code ec;
    for (fs::directory_iterator it(fs::path(dir), ec), end; !ec && it != end; it.increment(ec)) {
        const std::wstring name = it->path().filename().wstring();
        if (name.rfind(L".netmusic-setup-", 0) == 0) return true;
    }
    return false;
}

bool DirIsEmpty(const std::wstring& dir) {
    std::error_code ec;
    return fs::is_empty(fs::path(dir), ec);
}

int RunSelfTest() {
    g_assertCount = 0;
    g_assertFail = 0;

    wchar_t tmpBuf[MAX_PATH * 2] = {};
    DWORD tn = ::GetTempPathW((DWORD)(sizeof(tmpBuf) / sizeof(tmpBuf[0])), tmpBuf);
    std::wstring root = (tn > 0) ? std::wstring(tmpBuf, tn) : std::wstring(L".");
    while (!root.empty() && root.back() == L'\\') root.pop_back();
    root += L"\\netmusic-setup-selftest-" + std::to_wstring(::GetCurrentProcessId()) + L"-" + std::to_wstring(::GetTickCount64());
    std::error_code ec;
    fs::create_directories(fs::path(root), ec);
    if (!fs::is_directory(fs::path(root), ec)) {
        ErrLine(L"自测失败：无法创建临时目录 " + root);
        return 1;
    }
    TempRootGuard rootGuard{root};

    // ---- 1. SHA-256 ----
    {
        unsigned char d[32];
        CHECK(Sha256::Hash("", 0, d));
        CHECK(HexLower(d, 32) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        CHECK(Sha256::Hash("abc", 3, d));
        CHECK(HexLower(d, 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        unsigned char d2[32];
        CHECK(HexToBytes32(HexLower(d, 32), d2));
        CHECK(std::memcmp(d, d2, 32) == 0);
        CHECK(!HexToBytes32(std::string(63, 'a'), d2));
        CHECK(!HexToBytes32("zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz", d2));
        // 增量与一次性结果一致
        Sha256 h;
        CHECK(h.Init());
        CHECK(h.Update("a", 1));
        CHECK(h.Update("bc", 2));
        unsigned char d3[32];
        CHECK(h.Final(d3));
        CHECK(std::memcmp(d3, d, 32) == 0);
    }

    // ---- 2. JSON ----
    {
        JsonValue v;
        std::wstring jerr;
        CHECK(ParseJsonText("{\"a\":[1,2,3],\"b\":\"x\\\"y\\\\z\\n\",\"c\":true,\"d\":null}", v, jerr));
        CHECK(v.type == JsonValue::Type::Object);
        CHECK(v.Find(L"a") != nullptr && v.Find(L"a")->type == JsonValue::Type::Array && v.Find(L"a")->items.size() == 3);
        CHECK(v.Find(L"b") != nullptr && v.Find(L"b")->str == L"x\"y\\z\n");
        CHECK(v.Find(L"c") != nullptr && v.Find(L"c")->type == JsonValue::Type::Bool && v.Find(L"c")->boolean);
        CHECK(v.Find(L"d") != nullptr && v.Find(L"d")->type == JsonValue::Type::Null);

        JsonValue v2;
        CHECK(ParseJsonText("{\"p\":\"中文 路径/模型.onnx\",\"n\":-12.5e3,\"t\":false}", v2, jerr));
        CHECK(v2.Find(L"p") != nullptr && v2.Find(L"p")->str == L"中文 路径/模型.onnx");
        CHECK(v2.Find(L"n") != nullptr && v2.Find(L"n")->type == JsonValue::Type::Number && v2.Find(L"n")->numberRaw == "-12.5e3");
        CHECK(v2.Find(L"t") != nullptr && !v2.Find(L"t")->boolean);

        JsonValue v3;
        CHECK(ParseJsonText("\"\\u4e2d\\u6587\"", v3, jerr) && v3.type == JsonValue::Type::String && v3.str == L"中文");
        JsonValue v4;
        CHECK(ParseJsonText("\"\\ud83d\\ude00\"", v4, jerr) && v4.str.size() == 2 && v4.str[0] == (wchar_t)0xD83D && v4.str[1] == (wchar_t)0xDE00);

        const std::string dump1 = JsonDump(v);
        JsonValue rt;
        CHECK(ParseJsonText(dump1, rt, jerr) && JsonDump(rt) == dump1);
        const std::string dump2 = JsonDump(v2);
        JsonValue rt2;
        CHECK(ParseJsonText(dump2, rt2, jerr) && JsonDump(rt2) == dump2);

        JsonValue bad;
        CHECK(!ParseJsonText("{\"a\":1} x", bad, jerr));
        CHECK(!ParseJsonText("\"abc", bad, jerr));
        CHECK(!ParseJsonText("\"\\u12\"", bad, jerr));
        CHECK(!ParseJsonText("{\"a\":1,\"a\":2}", bad, jerr));
        CHECK(!ParseJsonText("[1,2,]", bad, jerr));
        CHECK(!ParseJsonText("{\"a\":}", bad, jerr));
        uint64_t u64 = 0;
        JsonValue num;
        CHECK(ParseJsonText("12345", num, jerr) && JsonToU64(num, u64) && u64 == 12345);
        JsonValue neg;
        CHECK(ParseJsonText("-5", neg, jerr) && !JsonToU64(neg, u64));
    }

    // ---- 3. IsSafeRelPath ----
    {
        CHECK(IsSafeRelPath(L"model/keynet.onnx", nullptr));
        CHECK(IsSafeRelPath(L"Netmusic.vst3/Contents/x86_64-win/Netmusic.vst3", nullptr));
        CHECK(IsSafeRelPath(L"INSTALL.md", nullptr));
        CHECK(IsSafeRelPath(L"说明/使用.md", nullptr));
        CHECK(!IsSafeRelPath(L"", nullptr));
        CHECK(!IsSafeRelPath(L"/a", nullptr));
        CHECK(!IsSafeRelPath(L"a/", nullptr));
        CHECK(!IsSafeRelPath(L"a//b", nullptr));
        CHECK(!IsSafeRelPath(L"./a", nullptr));
        CHECK(!IsSafeRelPath(L"a/./b", nullptr));
        CHECK(!IsSafeRelPath(L"../a", nullptr));
        CHECK(!IsSafeRelPath(L"a/../b", nullptr));
        CHECK(!IsSafeRelPath(L"C:/a", nullptr));
        CHECK(!IsSafeRelPath(L"a\\b", nullptr));
        CHECK(!IsSafeRelPath(L"a./b", nullptr));
        CHECK(!IsSafeRelPath(L"a /b", nullptr));
        CHECK(!IsSafeRelPath(L"CON", nullptr));
        CHECK(!IsSafeRelPath(L"a/CON.txt", nullptr));
        CHECK(!IsSafeRelPath(L"com1.dll", nullptr));
        CHECK(!IsSafeRelPath(L"LPT9", nullptr));
        CHECK(!IsSafeRelPath(L"a/" L"\x01" L"b", nullptr));
        CHECK(!IsSafeRelPath(L"a/" L"\x7f" L"b", nullptr));
        CHECK(!IsSafeRelPath(L"a/./b/../c", nullptr));
        CHECK(IsSafeRelPath(L"a/COM0.txt", nullptr));
        CHECK(IsSafeRelPath(L"dir/con-x.txt", nullptr));
        CHECK(IsBlacklistedRelPath(L"config.json", nullptr));
        CHECK(IsBlacklistedRelPath(L"a/cache/x.bin", nullptr));
        CHECK(IsBlacklistedRelPath(L"logs/plugin.log", nullptr));
        CHECK(IsBlacklistedRelPath(L".runtime/config.json", nullptr));
        CHECK(IsBlacklistedRelPath(L"model/a.analysis.txt", nullptr));
        CHECK(!IsBlacklistedRelPath(L"model/keynet.onnx", nullptr));
    }

    // ---- 4. NormalizeInstallDir ----
    {
        std::wstring out;
        std::wstring nerr;
        CHECK(!NormalizeInstallDir(L"C:\\", out, nerr));
        CHECK(!NormalizeInstallDir(L"", out, nerr));
        CHECK(!NormalizeInstallDir(L"   ", out, nerr));
        wchar_t winDir[MAX_PATH] = {};
        ::GetWindowsDirectoryW(winDir, MAX_PATH);
        CHECK(!NormalizeInstallDir(winDir, out, nerr));
        CHECK(!NormalizeInstallDir(ParentDirOf(std::wstring(winDir)), out, nerr));  // Windows 目录的上级目录同样拒绝
        const std::wstring deep = root + L"\\a b\\中文 目录";
        CHECK(NormalizeInstallDir(deep + L"\\", out, nerr) && out == deep);
        CHECK(NormalizeInstallDir(deep, out, nerr) && out == deep);
        CHECK(NormalizeInstallDir(root + L"\\a b\\..\\c d", out, nerr) && out == root + L"\\c d");
        CHECK(NormalizeInstallDir(L"relative\\dir", out, nerr) && IsDriveRoot(ParentDirOf(out)) == false && out.size() > 5);
        CHECK(!NormalizeInstallDir(root + L"\\" + std::wstring(240, L'x'), out, nerr));
    }

    // ---- 5. ParseArgs ----
    {
        Options o;
        std::wstring aerr;
        CHECK(ParseArgs({L"/SILENT"}, o, aerr) && o.silent && !o.uninstall && !o.pack);
        CHECK(ParseArgs({L"/VERYSILENT"}, o, aerr) && o.silent);
        CHECK(ParseArgs({L"/dir=C:\\foo bar"}, o, aerr) && o.dirSpecified && o.dir == L"C:\\foo bar");
        CHECK(ParseArgs({L"/DIR", L"\"D:\\x y\""}, o, aerr) && o.dir == L"D:\\x y");
        CHECK(ParseArgs({L"--dir=E:\\a b\\c"}, o, aerr) && o.dir == L"E:\\a b\\c");
        CHECK(ParseArgs({L"--dir", L"E:\\q"}, o, aerr) && o.dir == L"E:\\q");
        CHECK(ParseArgs({L"/Uninstall", L"/SILENT"}, o, aerr) && o.uninstall && o.silent);
        CHECK(ParseArgs({L"/UNINSTALL", L"/DIR=C:\\x"}, o, aerr) && o.uninstall && o.dir == L"C:\\x");
        CHECK(ParseArgs({L"--self-test"}, o, aerr) && o.selfTest);
        CHECK(ParseArgs({L"--pack", L"--input-dir", L"in", L"--manifest", L"m.json", L"--out", L"o.exe", L"--stub", L"s.exe"}, o, aerr) &&
              o.pack && o.inputDir == L"in" && o.manifest == L"m.json" && o.out == L"o.exe" && o.stubSpecified && o.stub == L"s.exe");
        CHECK(ParseArgs({L"--verify", L"pkg.exe"}, o, aerr) && o.verify && o.verifyPath == L"pkg.exe");
        CHECK(ParseArgs({L"--finish-cleanup", L"--wait-pid=1234", L"--dir=C:\\x", L"--also-remove=C:\\x\\u.exe", L"--remove-root-if-empty=1"}, o, aerr) &&
              o.finishCleanup && o.waitPid == 1234 && o.dir == L"C:\\x" && o.alsoRemove == L"C:\\x\\u.exe" && o.removeRootIfEmpty);
        CHECK(!ParseArgs({L"--pack", L"--self-test"}, o, aerr));
        CHECK(!ParseArgs({L"--bogus"}, o, aerr));
        CHECK(!ParseArgs({L"/DIR"}, o, aerr));
        CHECK(!ParseArgs({L"--pack", L"--input-dir", L"in"}, o, aerr));
        CHECK(!ParseArgs({L"--verify"}, o, aerr));
        CHECK(!ParseArgs({L"stray"}, o, aerr));
        CHECK(HasSilentToken({L"/SILENT", L"--whatever"}));
        CHECK(!HasSilentToken({L"/DIR=C:\\x"}));
    }

    // ---- 6. 压缩 / 解压 ----
    {
        std::string text;
        for (int i = 0; i < 400; ++i) text += "Netmusic VST 安装器压缩往返测试行 Netmusic VST setup compression round trip\n";
        std::vector<unsigned char> original(text.begin(), text.end());
        std::vector<unsigned char> comp;
        std::vector<unsigned char> back;
        CHECK(XpressCompressBuf(original.data(), original.size(), comp));
        CHECK(!comp.empty() && comp.size() < original.size());
        CHECK(XpressDecompressBuf(comp.data(), comp.size(), original.size(), back));
        CHECK(back == original);

        std::vector<unsigned char> tampered = comp;
        tampered[tampered.size() / 2] ^= 0xFF;
        bool okTamper = XpressDecompressBuf(tampered.data(), tampered.size(), original.size(), back);
        CHECK(!okTamper || back != original);
        CHECK(!XpressDecompressBuf(comp.data(), comp.size() / 2, original.size(), back));
        CHECK(!XpressDecompressBuf(comp.data(), comp.size(), original.size() / 2, back));
        CHECK(!XpressDecompressBuf(comp.data(), comp.size(), original.size() + 16, back));

        std::vector<unsigned char> rnd(4096);
        uint32_t s = 0x1234567u;
        for (size_t i = 0; i < rnd.size(); ++i) {
            s = s * 1664525u + 1013904223u;
            rnd[i] = (unsigned char)((s >> 24) & 0xFF);
        }
        std::vector<unsigned char> rc;
        CHECK(XpressCompressBuf(rnd.data(), rnd.size(), rc));
        CHECK(XpressDecompressBuf(rc.data(), rc.size(), rnd.size(), back) && back == rnd);
        CHECK(!XpressCompressBuf(rnd.data(), 0, rc));
    }

    // ---- 7/8. 容器构造、解析与篡改 ----
    std::vector<unsigned char> stub(4096);
    stub[0] = 'M';
    stub[1] = 'Z';
    for (size_t i = 2; i < stub.size(); ++i) stub[i] = (unsigned char)((i * 7 + 3) & 0xFF);

    std::string repeated;
    for (int i = 0; i < 200; ++i) repeated += "重复压缩数据 / repeated payload line for xpress huff\n";

    auto MakeEntries = [&](bool withOld) {
        std::vector<PackEntry> es;
        auto add = [&](const char* rel, const std::vector<unsigned char>& data) {
            PackEntry pe;
            pe.relPath = rel;
            pe.data = data;
            es.push_back(std::move(pe));
        };
        {
            std::vector<unsigned char> d(3072);
            uint32_t s2 = 0xABCDEF01u;
            for (size_t i = 0; i < d.size(); ++i) {
                s2 = s2 * 1103515245u + 12345u;
                d[i] = (unsigned char)((s2 >> 16) & 0xFF);
            }
            add("model/a.onnx", d);
        }
        add("INSTALL.md", std::vector<unsigned char>(repeated.begin(), repeated.end()));
        add("Netmusic.vst3/Contents/x86_64-win/Netmusic.vst3", std::vector<unsigned char>(repeated.begin(), repeated.end()));
        {
            std::wstring cn = L"说明/使用.md";
            std::string cnU8;
            WideToUtf8(cn, cnU8);
            std::string body = "中文说明文件\n";
            add(cnU8.c_str(), std::vector<unsigned char>(body.begin(), body.end()));
        }
        add("empty.bin", std::vector<unsigned char>());
        add("one.bin", std::vector<unsigned char>{0x5A});
        if (withOld) add("old.txt", std::vector<unsigned char>{'o', 'l', 'd'});
        return es;
    };

    std::vector<unsigned char> pkgNew;
    std::vector<unsigned char> pkgOld;
    {
        std::wstring berr;
        CHECK(BuildPackage(stub, "0.1.0", "public", MakeEntries(false), pkgNew, berr));
        CHECK(!pkgNew.empty());
        CHECK(BuildPackage(stub, "0.1.0", "public", MakeEntries(true), pkgOld, berr));
        CHECK(!pkgOld.empty());
        std::vector<unsigned char> tmpOut;
        CHECK(!BuildPackage(stub, "1.2", "public", MakeEntries(false), tmpOut, berr));
        CHECK(!BuildPackage(stub, "0.1.0.0", "public", MakeEntries(false), tmpOut, berr));
        CHECK(!BuildPackage(std::vector<unsigned char>(16, 'x'), "0.1.0", "public", MakeEntries(false), tmpOut, berr));
        CHECK(!BuildPackage(stub, "abc", "public", MakeEntries(false), tmpOut, berr));
        CHECK(!BuildPackage(stub, "0.1.0", "bad mode!", MakeEntries(false), tmpOut, berr));
        CHECK(!BuildPackage(stub, "0.1.0", "public", std::vector<PackEntry>{}, tmpOut, berr));
    }
    std::vector<unsigned char> pkgNewRebuild;
    {
        std::wstring berr;
        BuildPackage(stub, "0.1.0", "public", MakeEntries(false), pkgNewRebuild, berr);
        // 打包确定性：同输入两次产物逐字节一致
        CHECK(pkgNewRebuild == pkgNew);
    }

    PackageInfo pinfo;
    {
        std::wstring perr;
        CHECK(ParseAndVerifyPackage(pkgNew, pinfo, perr));
        CHECK(pinfo.entries.size() == 6);
        CHECK(pinfo.version == "0.1.0");
        CHECK(pinfo.mode == "public");
        CHECK(pinfo.payloadOffset == stub.size());
        bool sorted = true;
        bool sawCompressed = false;
        bool sawStoredEmpty = false;
        bool sawStoredOne = false;
        uint64_t totalUncomp = 0;
        for (size_t i = 0; i < pinfo.entries.size(); ++i) {
            const EntryMeta& e = pinfo.entries[i];
            if (i > 0 && !(pinfo.entries[i - 1].relPath < e.relPath)) sorted = false;
            if (e.method == kMethodXpressHuff && e.compressedSize < e.uncompressedSize) sawCompressed = true;
            if (e.method == kMethodStored && e.uncompressedSize == 0) sawStoredEmpty = true;
            if (e.relPath == "one.bin" && e.method == kMethodStored && e.compressedSize == 1) sawStoredOne = true;
            totalUncomp += e.uncompressedSize;
            if (e.method != 0 && e.method != 4) sorted = false;
        }
        CHECK(sorted);
        CHECK(sawCompressed);
        CHECK(sawStoredEmpty);
        CHECK(sawStoredOne);
        CHECK(totalUncomp > 0 && totalUncomp < kMaxTotalSize);
        // 中文路径条目存在
        bool sawChinese = false;
        for (const auto& e : pinfo.entries) {
            if (e.relPathW == L"说明/使用.md") sawChinese = true;
        }
        CHECK(sawChinese);
        // 空文件条目内容为空
        std::vector<unsigned char> data;
        std::wstring eerr;
        for (size_t i = 0; i < pinfo.entries.size(); ++i) {
            if (pinfo.entries[i].relPath != "empty.bin") continue;
            CHECK(ExtractEntry(pkgNew, pinfo, i, data, eerr));
            CHECK(data.empty());
        }
    }
    {
        // 篡改测试
        std::wstring terr;
        PackageInfo ti;
        {
            std::vector<unsigned char> bad = pkgNew;
            const size_t off = (size_t)pinfo.payloadOffset + 20;
            if (off < bad.size()) bad[off] ^= 0x01;  // payload 区 1 字节
            CHECK(!ParsePackage(bad, ti, terr));
        }
        {
            std::vector<unsigned char> bad = pkgNew;
            if (bad.size() >= 32) bad[bad.size() - 32] ^= 0x80;  // footer contentSha256
            CHECK(!ParsePackage(bad, ti, terr));
        }
        {
            std::vector<unsigned char> bad = pkgOld;
            bad[100] ^= 0x01;  // stub 区 1 字节
            CHECK(!ParsePackage(bad, ti, terr));
        }
        {
            std::vector<unsigned char> bad = pkgOld;
            bad.resize(bad.size() - 10);  // 截断
            CHECK(!ParsePackage(bad, ti, terr));
        }
        {
            std::vector<unsigned char> bad = pkgOld;
            bad[bad.size() - 48] = (unsigned char)(bad[bad.size() - 48] ^ 0x02);  // payloadOffset 改位
            CHECK(!ParsePackage(bad, ti, terr));
        }
        {
            // 修改条目数据并重算 footer 哈希：容器解析通过、逐文件哈希拒绝
            std::vector<unsigned char> bad = pkgNew;
            size_t targetIdx = pinfo.entries.size();
            for (size_t i = 0; i < pinfo.entries.size(); ++i) {
                if (pinfo.entries[i].relPath == "one.bin") targetIdx = i;
            }
            CHECK(targetIdx < pinfo.entries.size());
            if (targetIdx < pinfo.entries.size()) {
                const size_t dataOff = (size_t)(pinfo.payloadOffset + pinfo.entries[targetIdx].dataOffset);
                bad[dataOff] ^= 0xFF;
                unsigned char cdigest[32];
                CHECK(Sha256::Hash(bad.data(), bad.size() - kFooterSize, cdigest));
                std::memcpy(bad.data() + (bad.size() - 32), cdigest, 32);
                CHECK(ParsePackage(bad, ti, terr));
                CHECK(!VerifyAllEntries(bad, ti, terr));
                CHECK(!terr.empty());
                // 落盘前拒绝：目标目录不产生任何改动
                const std::wstring noDir = root + L"\\never-created-dir";
                std::wstring ierr;
                InstallOutcome oc;
                std::vector<unsigned char> uninst{'M', 'Z', 'P', 'L', 'A', 'C', 'E'};
                CHECK(InstallPackage(noDir, bad, uninst, nullptr, ierr, oc) == kExitBadPayload);
                CHECK(!fs::exists(fs::path(noDir)));
            }
        }
        // 非法的格式版本 / 压缩方式在解析阶段被拒绝
        {
            std::vector<unsigned char> bad = pkgOld;
            const size_t fvOff = (size_t)pinfo.payloadOffset + 8;
            if (fvOff < bad.size()) bad[fvOff] = 9;
            unsigned char cdigest[32];
            CHECK(Sha256::Hash(bad.data(), bad.size() - kFooterSize, cdigest));
            std::memcpy(bad.data() + (bad.size() - 32), cdigest, 32);
            CHECK(!ParsePackage(bad, ti, terr));
        }
    }

    // ---- 9. 安装 / 卸载往返 ----
    const std::vector<unsigned char> uninstBytes{'M', 'Z', 'P', 'L', 'A', 'C', 'E', 'H', 'O', 'L', 'D', 'E', 'R'};
    unsigned char uninstDigest[32];
    CHECK(Sha256::Hash(uninstBytes.data(), uninstBytes.size(), uninstDigest));

    // 9.1 首次安装 + 用户额外文件 + 卸载
    {
        const std::wstring dir = root + L"\\自定义 安装 目录 甲";
        std::wstring err;
        InstallOutcome oc;
        CHECK(InstallPackage(dir, pkgOld, uninstBytes, nullptr, err, oc) == kExitOk);
        CHECK(oc.installDir == dir);
        CHECK(oc.modelDir == dir + L"\\model");
        CHECK(fs::exists(fs::path(dir + L"\\model\\a.onnx")));
        CHECK(fs::exists(fs::path(dir + L"\\Netmusic.vst3\\Contents\\x86_64-win\\Netmusic.vst3")));
        CHECK(fs::exists(fs::path(dir + L"\\INSTALL.md")));
        CHECK(fs::exists(fs::path(dir + L"\\uninstall.exe")));
        CHECK(fs::exists(fs::path(dir + L"\\说明\\使用.md")));
        CHECK(fs::exists(fs::path(dir + L"\\empty.bin")));
        CHECK(fs::exists(fs::path(dir + L"\\one.bin")));
        CHECK(fs::exists(fs::path(dir + L"\\old.txt")));
        CHECK(fs::exists(fs::path(dir + L"\\.netmusic-install.json")));
        CHECK(!DirHasStagingResidue(dir));

        // uninstall.exe 内容与哈希
        {
            std::vector<unsigned char> rb;
            std::wstring rerr;
            CHECK(ReadWholeFile(dir + L"\\uninstall.exe", rb, rerr));
            CHECK(rb == uninstBytes);
        }
        // 清单字段
        {
            std::vector<unsigned char> mb;
            std::wstring rerr;
            CHECK(ReadWholeFile(dir + L"\\.netmusic-install.json", mb, rerr));
            std::vector<std::string> files;
            bool createdRoot = false;
            std::wstring merr;
            CHECK(ParseInstallManifest(mb, files, createdRoot, merr));
            CHECK(createdRoot);
            CHECK(std::find(files.begin(), files.end(), std::string("uninstall.exe")) != files.end());
            CHECK(std::find(files.begin(), files.end(), std::string("INSTALL.md")) != files.end());
            CHECK(std::find(files.begin(), files.end(), std::string("model/a.onnx")) != files.end());
            CHECK(std::find(files.begin(), files.end(), std::string(".netmusic-install.json")) == files.end());
            CHECK(files.size() == 8);
            // 落盘内容哈希正确
            const std::string* unused = nullptr;
            (void)unused;
            JsonValue mj;
            std::wstring jerr;
            CHECK(ParseJsonText(std::string(mb.begin(), mb.end()), mj, jerr));
            const JsonValue* sha = mj.Find(L"fileSha256");
            CHECK(sha != nullptr && sha->type == JsonValue::Type::Object);
            if (sha != nullptr) {
                const JsonValue* u = sha->Find(L"uninstall.exe");
                CHECK(u != nullptr && u->type == JsonValue::Type::String && u->str == Utf8ToWide(HexLower(uninstDigest, 32)));
            }
            const JsonValue* instDirVal = mj.Find(L"installDir");
            CHECK(instDirVal != nullptr && instDirVal->str == dir);
            const JsonValue* verVal = mj.Find(L"version");
            CHECK(verVal != nullptr && verVal->str == L"0.1.0");
            const JsonValue* modeVal = mj.Find(L"mode");
            CHECK(modeVal != nullptr && modeVal->str == L"public");
        }

        // 覆盖安装升级：新包不含 old.txt
        {
            std::wstring uerr;
            InstallOutcome oc2;
            CHECK(InstallPackage(dir, pkgNew, uninstBytes, nullptr, uerr, oc2) == kExitOk);
            CHECK(oc2.upgraded);
            CHECK(!fs::exists(fs::path(dir + L"\\old.txt")));
            CHECK(fs::exists(fs::path(dir + L"\\INSTALL.md")));
            CHECK(!DirHasStagingResidue(dir));
            std::vector<unsigned char> mb;
            std::wstring rerr;
            CHECK(ReadWholeFile(dir + L"\\.netmusic-install.json", mb, rerr));
            std::vector<std::string> files;
            bool createdRoot = false;
            std::wstring merr;
            CHECK(ParseInstallManifest(mb, files, createdRoot, merr));
            CHECK(createdRoot);  // 继承首次的 createdRoot
        }

        // 放用户额外文件后卸载
        {
            std::wstring werr;
            CHECK(WriteWholeFile(dir + L"\\user-other.vst3", "USER", 4, werr));
            CHECK(WriteWholeFile(dir + L"\\model\\user-extra.txt", "USER", 4, werr));
        }
        std::wstring norm;
        std::wstring uerr;
        CHECK(UninstallFromDir(dir, nullptr, nullptr, norm, uerr) == kExitOk);
        CHECK(norm == dir);
        CHECK(!fs::exists(fs::path(dir + L"\\model\\a.onnx")));
        CHECK(!fs::exists(fs::path(dir + L"\\INSTALL.md")));
        CHECK(!fs::exists(fs::path(dir + L"\\uninstall.exe")));
        CHECK(!fs::exists(fs::path(dir + L"\\.netmusic-install.json")));
        CHECK(!fs::exists(fs::path(dir + L"\\Netmusic.vst3")));
        CHECK(fs::exists(fs::path(dir)));
        CHECK(fs::exists(fs::path(dir + L"\\user-other.vst3")));
        CHECK(fs::exists(fs::path(dir + L"\\model\\user-extra.txt")));
        CHECK(fs::exists(fs::path(dir + L"\\model")));
    }

    // 9.2 干净目录：卸载后整个目录被删除
    {
        const std::wstring dir = root + L"\\clean-install";
        std::wstring err;
        InstallOutcome oc;
        CHECK(InstallPackage(dir, pkgNew, uninstBytes, nullptr, err, oc) == kExitOk);
        std::wstring norm;
        std::wstring uerr;
        CHECK(UninstallFromDir(dir, nullptr, nullptr, norm, uerr) == kExitOk);
        CHECK(!fs::exists(fs::path(dir)));
    }

    // 9.3 预先存在的目录：createdRoot=false，卸载后目录保留且为空
    {
        const std::wstring dir = root + L"\\preexisting-install";
        std::error_code e2;
        fs::create_directories(fs::path(dir), e2);
        CHECK(fs::is_directory(fs::path(dir), e2));
        std::wstring err;
        InstallOutcome oc;
        CHECK(InstallPackage(dir, pkgNew, uninstBytes, nullptr, err, oc) == kExitOk);
        {
            std::vector<unsigned char> mb;
            std::wstring rerr;
            CHECK(ReadWholeFile(dir + L"\\.netmusic-install.json", mb, rerr));
            std::vector<std::string> files;
            bool createdRoot = true;
            std::wstring merr;
            CHECK(ParseInstallManifest(mb, files, createdRoot, merr));
            CHECK(!createdRoot);
        }
        std::wstring norm;
        std::wstring uerr;
        CHECK(UninstallFromDir(dir, nullptr, nullptr, norm, uerr) == kExitOk);
        CHECK(fs::exists(fs::path(dir)));
        CHECK(DirIsEmpty(dir));
    }

    // 9.4 无清单：返回 4，目录原样保留
    {
        const std::wstring dir = root + L"\\no-manifest";
        std::error_code e2;
        fs::create_directories(fs::path(dir), e2);
        std::wstring err;
        CHECK(WriteWholeFile(dir + L"\\keep.txt", "KEEP", 4, err));
        std::wstring norm;
        std::wstring uerr;
        CHECK(UninstallFromDir(dir, nullptr, nullptr, norm, uerr) == kExitNoManifest);
        CHECK(!uerr.empty());
        CHECK(fs::exists(fs::path(dir + L"\\keep.txt")));
        CHECK(fs::exists(fs::path(dir)));
        // 无效清单（路径越界）同样拒绝
        std::wstring badManifest = L"{\"version\":\"0.1.0\",\"mode\":\"public\",\"installDir\":\"x\",\"createdRoot\":true,\"files\":[\"../escape.txt\"],\"fileSha256\":{}}";
        CHECK(WriteWholeFile(dir + L"\\.netmusic-install.json", badManifest.data(), badManifest.size() * sizeof(wchar_t) / sizeof(wchar_t) * 1, err) ||
              true);
        std::string bm = "{\"version\":\"0.1.0\",\"mode\":\"public\",\"createdRoot\":true,\"files\":[\"../escape.txt\"],\"fileSha256\":{}}";
        CHECK(WriteWholeFile(dir + L"\\.netmusic-install.json", bm.data(), bm.size(), err));
        CHECK(UninstallFromDir(dir, nullptr, nullptr, norm, uerr) == kExitNoManifest);
        CHECK(fs::exists(fs::path(dir + L"\\keep.txt")));
    }

    // ---- 10. 结果 ----
    if (g_assertFail > 0) {
        OutLine(L"SETUP SELF-TEST FAILED (" + std::to_wstring(g_assertFail) + L"/" + std::to_wstring(g_assertCount) +
                L" assertions failed)");
        return 1;
    }
    OutLine(L"SETUP SELF-TEST OK (" + std::to_wstring(g_assertCount) + L" assertions)");
    return 0;
}

}  // namespace

// ---------------------------------------------------------------------------
// 入口
// ---------------------------------------------------------------------------
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    const std::vector<std::wstring> args = CommandLineArgs();
    Options opt;
    std::wstring err;
    if (!ParseArgs(args, opt, err)) {
        if (HasSilentToken(args)) {
            EnsureStdHandles();
            OutLine(L"error=" + err);
            ErrLine(L"error=" + err);
            return kExitBadArgs;
        }
        ::MessageBoxW(nullptr, err.c_str(), L"Netmusic 安装程序", MB_OK | MB_ICONERROR);
        return kExitBadArgs;
    }
    if (opt.selfTest) {
        EnsureStdHandles();
        return RunSelfTest();
    }
    if (opt.pack) {
        EnsureStdHandles();
        return RunPack(opt);
    }
    if (opt.verify) {
        EnsureStdHandles();
        return RunVerify(opt);
    }
    if (opt.finishCleanup) {
        return RunFinishCleanup(opt);
    }

    const std::wstring modulePath = ModulePath();
    const std::wstring moduleFull = FullPathOf(modulePath);
    const bool isUninstallExe = EqualsNoCase(FileStemOf(FileNameOf(modulePath)), L"uninstall");
    const bool uninstallMode = opt.uninstall || isUninstallExe;

    if (uninstallMode) {
        std::wstring targetDir;
        if (opt.dirSpecified) {
            targetDir = opt.dir;
        } else if (isUninstallExe) {
            targetDir = ParentDirOf(moduleFull.empty() ? modulePath : moduleFull);
        } else {
            targetDir = DefaultInstallDir();
        }
        if (opt.silent) {
            EnsureStdHandles();
            std::wstring norm;
            std::wstring uerr;
            const int rc = UninstallFromDir(targetDir, nullptr, nullptr, norm, uerr);
            if (rc == kExitOk) {
                OutLine(L"uninstall=ok");
                OutLine(L"dir=" + norm);
            } else {
                OutLine(L"uninstall=fail");
                OutLine(L"error=" + uerr);
                ErrLine(L"error=" + uerr);
            }
            return rc;
        }
        std::wstring norm = targetDir;
        {
            std::wstring nerr;
            std::wstring normalized;
            if (NormalizeInstallDir(targetDir, normalized, nerr)) norm = normalized;
        }
        const std::wstring confirm = L"确定要卸载该目录中的 Netmusic 插件吗？\n\n" + norm +
                                     L"\n\n只删除安装清单中列出的文件，运行时数据目录 %LOCALAPPDATA%\\NetmusicVST 不会被删除。";
        if (::MessageBoxW(nullptr, confirm.c_str(), L"Netmusic 安装程序", MB_YESNO | MB_ICONQUESTION) != IDYES) return kExitOk;
        std::wstring normOut;
        std::wstring uerr;
        const int rc = UninstallFromDir(
            targetDir, nullptr,
            [&normOut](bool deferred) {
                std::wstring msg = L"卸载完成。\n\n已从以下目录移除安装的插件文件：\n" + normOut;
                if (deferred) msg += L"\n\n正在清理残留的 uninstall.exe 与空目录。";
                msg += L"\n\n运行时数据目录 %LOCALAPPDATA%\\NetmusicVST 未被删除，如需清理请手动删除。";
                ::MessageBoxW(nullptr, msg.c_str(), L"Netmusic 安装程序", MB_OK | MB_ICONINFORMATION);
            },
            normOut, uerr);
        if (rc != kExitOk) {
            const std::wstring msg = L"卸载失败：\n\n" + (uerr.empty() ? std::wstring(L"未知错误") : uerr);
            ::MessageBoxW(nullptr, msg.c_str(), L"Netmusic 安装程序", MB_OK | MB_ICONERROR);
        }
        return rc;
    }

    // 安装
    std::vector<unsigned char> selfBytes;
    std::wstring rerr;
    if (!ReadWholeFile(modulePath, selfBytes, rerr)) {
        if (opt.silent) {
            EnsureStdHandles();
            OutLine(L"install=fail");
            OutLine(L"error=" + rerr);
            ErrLine(L"error=" + rerr);
        } else {
            ::MessageBoxW(nullptr, rerr.c_str(), L"Netmusic 安装程序", MB_OK | MB_ICONERROR);
        }
        return kExitBadArgs;
    }
    PackageInfo info;
    const bool hasPayload = ParsePackage(selfBytes, info, rerr);
    if (!hasPayload) {
        if (opt.silent) {
            EnsureStdHandles();
            OutLine(L"install=fail");
            OutLine(L"error=" + rerr);
            ErrLine(L"error=" + rerr);
        } else {
            ::MessageBoxW(nullptr, rerr.c_str(), L"Netmusic 安装程序", MB_OK | MB_ICONERROR);
        }
        return kExitBadPayload;
    }
    const std::wstring targetDir = opt.dirSpecified ? opt.dir : DefaultInstallDir();
    if (opt.silent) {
        EnsureStdHandles();
        std::wstring ierr;
        InstallOutcome oc;
        const int rc = InstallPackage(targetDir, selfBytes, selfBytes, nullptr, ierr, oc);
        if (rc == kExitOk) {
            OutLine(L"install=ok");
            OutLine(L"dir=" + oc.installDir);
            OutLine(L"modelDir=" + oc.modelDir);
            OutLine(L"version=" + Utf8ToWide(oc.version));
            OutLine(L"mode=" + Utf8ToWide(oc.mode));
        } else {
            OutLine(L"install=fail");
            OutLine(L"error=" + ierr);
            ErrLine(L"error=" + ierr);
        }
        return rc;
    }
    Options guiOpt = opt;
    guiOpt.dir = targetDir;
    guiOpt.dirSpecified = true;
    return RunGui(hInst, guiOpt, selfBytes, info, hasPayload);
}
