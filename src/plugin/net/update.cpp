#include "update.h"

#include "json.h"
#include "netmusic_version.h"
#include "runtime.h"
#include "text.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>

#include <cwchar>
#include <filesystem>
#include <vector>

namespace Netmusic::Update {

namespace {

constexpr const wchar_t* kProductionApi = L"https://api.github.com/repos/G1oow/Netmusic/releases/latest";
constexpr const wchar_t* kReleasePathSuffix = L"/repos/G1oow/Netmusic/releases/latest";
constexpr size_t kApiBodyLimit = 8u * 1024u * 1024u;
constexpr size_t kShaBodyLimit = 64u * 1024u;
constexpr int kConnectTimeoutMs = 10000;
constexpr int kReceiveTimeoutMs = 20000;

bool IsLoopbackHost (const std::wstring& host)
{
    return host == L"127.0.0.1" || host == L"localhost" || host == L"::1";
}

// http:// loopback base URL only: no userinfo, no query/fragment (a base is joined with a path).
bool IsLoopbackHttpBase (const std::wstring& url)
{
    Http::UrlParts u;
    if (! Http::ParseUrl (url, u))
        return false;
    if (u.scheme != L"http")
        return false;
    if (! u.query.empty () || ! u.fragment.empty ())
        return false;
    return IsLoopbackHost (u.host);
}

Http::RedirectPolicy UpdateRedirectPolicy (bool testLoopbackActive)
{
    Http::RedirectPolicy p;
    p.maxRedirects = 5;
    p.forbidHttpsDowngrade = true;
    p.requireHttps = ! testLoopbackActive;
    p.loopbackHttpOnly = testLoopbackActive;
    return p;
}

std::wstring HexLower (const unsigned char* bytes, size_t len)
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

std::wstring ShaError (const wchar_t* stage, NTSTATUS status)
{
    wchar_t buf[96];
    std::swprintf (buf, sizeof buf / sizeof buf[0], L"%ls（0x%08lX）", stage,
                   static_cast<unsigned long> (status));
    return buf;
}

struct BcryptAlg
{
    BCRYPT_ALG_HANDLE h = nullptr;
    ~BcryptAlg ()
    {
        if (h)
            BCryptCloseAlgorithmProvider (h, 0);
    }
};

struct BcryptHash
{
    BCRYPT_HASH_HANDLE h = nullptr;
    ~BcryptHash ()
    {
        if (h)
            BCryptDestroyHash (h);
    }
};

bool OpenSha256 (BcryptAlg& alg, BcryptHash& hash, std::vector<UCHAR>& objectBuffer, std::wstring& error)
{
    NTSTATUS st = BCryptOpenAlgorithmProvider (&alg.h, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (st < 0)
    {
        error = ShaError (L"SHA-256 算法初始化失败", st);
        return false;
    }
    DWORD objectLen = 0;
    DWORD hashLen = 0;
    DWORD cb = 0;
    st = BCryptGetProperty (alg.h, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR> (&objectLen),
                            sizeof (objectLen), &cb, 0);
    if (st < 0 || objectLen == 0)
    {
        error = ShaError (L"读取 SHA-256 参数失败", st);
        return false;
    }
    st = BCryptGetProperty (alg.h, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR> (&hashLen), sizeof (hashLen), &cb, 0);
    if (st < 0 || hashLen != 32)
    {
        error = ShaError (L"读取 SHA-256 摘要长度失败", st);
        return false;
    }
    objectBuffer.assign (objectLen, 0);
    st = BCryptCreateHash (alg.h, &hash.h, objectBuffer.data (), objectLen, nullptr, 0, 0);
    if (st < 0)
    {
        error = ShaError (L"创建 SHA-256 哈希对象失败", st);
        return false;
    }
    return true;
}

// Creates the directory tree with CreateDirectoryW (each prefix). UNC roots fall back to
// std::filesystem::create_directories.
bool CreateDirectoryTree (const std::wstring& dir, std::wstring& error)
{
    if (dir.empty ())
    {
        error = L"更新目录为空";
        return false;
    }
    if (dir.size () >= 2 && (dir[0] == L'\\' || dir[0] == L'/') && (dir[1] == L'\\' || dir[1] == L'/'))
    {
        std::error_code ec;
        std::filesystem::create_directories (dir, ec);
        if (ec)
        {
            error = L"无法创建更新目录：" + dir;
            return false;
        }
        return true;
    }
    std::wstring cur;
    size_t i = 0;
    if (dir.size () >= 2 && dir[1] == L':')
    {
        cur = dir.substr (0, 2);
        i = 2;
    }
    while (i <= dir.size ())
    {
        if (i == dir.size () || dir[i] == L'\\' || dir[i] == L'/')
        {
            if (! cur.empty () && cur.back () != L':' && cur.back () != L'\\' && cur.back () != L'/')
            {
                if (! CreateDirectoryW (cur.c_str (), nullptr) && GetLastError () != ERROR_ALREADY_EXISTS)
                {
                    const DWORD e = GetLastError ();
                    error = L"无法创建更新目录（错误码 " + std::to_wstring (e) + L"）：" + cur;
                    return false;
                }
            }
            if (i < dir.size () && ! cur.empty () && cur.back () != L'\\' && cur.back () != L'/')
                cur += L'\\';
        }
        else
        {
            cur += dir[i];
        }
        ++i;
    }
    const DWORD attr = GetFileAttributesW (dir.c_str ());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0)
    {
        error = L"无法创建更新目录：" + dir;
        return false;
    }
    return true;
}

bool ReadRegString (HKEY key, const wchar_t* name, std::wstring& out)
{
    out.clear ();
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW (key, name, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS)
        return false;
    if (type != REG_SZ || bytes < sizeof (wchar_t) || bytes > 64u * 1024u)
        return false;
    std::wstring buf (bytes / sizeof (wchar_t), L'\0');
    if (RegQueryValueExW (key, name, nullptr, &type, reinterpret_cast<LPBYTE> (buf.data ()), &bytes) !=
        ERROR_SUCCESS)
        return false;
    if (type != REG_SZ)
        return false;
    buf.resize (bytes / sizeof (wchar_t));
    while (! buf.empty () && buf.back () == L'\0')
        buf.pop_back ();
    out = buf;
    return true;
}

bool ReadRegDword (HKEY key, const wchar_t* name, DWORD& out)
{
    DWORD type = 0;
    DWORD bytes = sizeof (DWORD);
    DWORD value = 0;
    if (RegQueryValueExW (key, name, nullptr, &type, reinterpret_cast<LPBYTE> (&value), &bytes) != ERROR_SUCCESS)
        return false;
    if (type != REG_DWORD)
        return false;
    out = value;
    return true;
}

// Normalises an InstallLocation value: '/' -> '\', trailing separators removed, drive root kept.
std::wstring NormalizeInstallDir (const std::wstring& in)
{
    std::wstring s = Text::Trim (in);
    for (auto& c : s)
        if (c == L'/')
            c = L'\\';
    while (s.size () > 1 && s.back () == L'\\')
        s.pop_back ();
    if (s.size () == 2 && s[1] == L':')
        s += L'\\';
    return s;
}

} // namespace

// --- version helpers ------------------------------------------------------------------------

bool ParseStrictVersion (const std::wstring& text, Version& out)
{
    out = Version ();
    if (text.empty () || text.size () > 32)
        return false;
    int parts[3] = {0, 0, 0};
    int index = 0;
    int value = 0;
    bool digits = false;
    for (size_t i = 0; i <= text.size (); ++i)
    {
        if (i == text.size () || text[i] == L'.')
        {
            if (! digits || index >= 3)
                return false;
            parts[index++] = value;
            value = 0;
            digits = false;
            continue;
        }
        const wchar_t c = text[i];
        if (c < L'0' || c > L'9')
            return false;
        digits = true;
        value = value * 10 + static_cast<int> (c - L'0');
        if (value > 100000000)
            return false;
    }
    if (index != 3)
        return false;
    out.major = parts[0];
    out.minor = parts[1];
    out.patch = parts[2];
    return true;
}

bool ParseTagVersion (const std::wstring& tag, Version& out)
{
    out = Version ();
    std::wstring t = Text::Trim (tag);
    if (! t.empty () && (t[0] == L'v' || t[0] == L'V'))
        t.erase (t.begin ());
    return ParseStrictVersion (t, out);
}

int CompareVersions (const Version& a, const Version& b)
{
    if (a.major != b.major)
        return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor)
        return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch)
        return a.patch < b.patch ? -1 : 1;
    return 0;
}

std::wstring FormatVersion (const Version& v)
{
    return std::to_wstring (v.major) + L"." + std::to_wstring (v.minor) + L"." + std::to_wstring (v.patch);
}

std::wstring CurrentVersion ()
{
    return Text::ToWide (NETMUSIC_VERSION_UTF8);
}

std::wstring ProductionApiUrl ()
{
    return kProductionApi;
}

bool ApiOverrideActive ()
{
    if (! Runtime::TestMode ())
        return false;
    const std::wstring raw = Text::Trim (Runtime::EnvString (kUpdateApiBaseEnv));
    return ! raw.empty () && IsLoopbackHttpBase (raw);
}

std::wstring EffectiveApiUrl ()
{
    if (ApiOverrideActive ())
    {
        std::wstring base = Text::Trim (Runtime::EnvString (kUpdateApiBaseEnv));
        while (! base.empty () && base.back () == L'/')
            base.pop_back ();
        return base + kReleasePathSuffix;
    }
    return kProductionApi;
}

bool IsAllowedAssetUrl (const std::wstring& url, bool testLoopbackActive, std::wstring& error)
{
    error.clear ();
    Http::UrlParts u;
    if (! Http::ParseUrl (url, u))
    {
        error = L"下载地址无法解析";
        return false;
    }
    if (u.scheme == L"https")
        return true;
    if (u.scheme == L"http")
    {
        if (! testLoopbackActive)
        {
            error = L"下载地址必须使用 HTTPS";
            return false;
        }
        if (IsLoopbackHost (u.host))
            return true;
        error = L"测试模式只允许回环 HTTP 下载地址";
        return false;
    }
    error = L"下载地址协议不受支持";
    return false;
}

bool ParseSha256File (const std::string& content, const std::wstring& expectedSetupName,
                      std::wstring& outHexLower, std::wstring& error)
{
    outHexLower.clear ();
    error.clear ();
    std::string s = content;
    if (s.size () >= 3 && static_cast<unsigned char> (s[0]) == 0xEF &&
        static_cast<unsigned char> (s[1]) == 0xBB && static_cast<unsigned char> (s[2]) == 0xBF)
        s.erase (0, 3);
    // First non-empty line is the hash line; further lines are ignored.
    std::wstring line;
    bool haveLine = false;
    size_t pos = 0;
    while (pos <= s.size ())
    {
        size_t nl = s.find ('\n', pos);
        if (nl == std::string::npos)
            nl = s.size ();
        std::string raw = s.substr (pos, nl - pos);
        if (! raw.empty () && raw.back () == '\r')
            raw.pop_back ();
        const std::wstring w = Text::Trim (Text::ToWide (raw));
        if (! w.empty ())
        {
            line = w;
            haveLine = true;
            break;
        }
        if (nl == s.size ())
            break;
        pos = nl + 1;
    }
    if (! haveLine)
    {
        error = L".sha256 文件为空";
        return false;
    }
    std::vector<std::wstring> tokens;
    size_t i = 0;
    while (i < line.size ())
    {
        while (i < line.size () && (line[i] == L' ' || line[i] == L'\t'))
            ++i;
        if (i >= line.size ())
            break;
        size_t j = i;
        while (j < line.size () && line[j] != L' ' && line[j] != L'\t')
            ++j;
        tokens.push_back (line.substr (i, j - i));
        i = j;
    }
    if (tokens.empty ())
    {
        error = L".sha256 文件为空";
        return false;
    }
    const std::wstring& hash = tokens[0];
    if (hash.size () != 64)
    {
        error = L".sha256 哈希长度不是 64 位十六进制";
        return false;
    }
    for (const wchar_t c : hash)
    {
        const bool hex = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
        if (! hex)
        {
            error = L".sha256 哈希包含非十六进制字符";
            return false;
        }
    }
    if (tokens.size () < 2)
    {
        error = L".sha256 缺少安装包文件名";
        return false;
    }
    std::wstring name = tokens[1];
    if (! name.empty () && name[0] == L'*')
        name.erase (name.begin ());
    if (name != expectedSetupName)
    {
        error = L".sha256 文件名不匹配：期望 " + expectedSetupName + L"，实际 " + name;
        return false;
    }
    outHexLower = Text::ToLower (hash);
    return true;
}

std::wstring Sha256Hex (const void* data, size_t len, std::wstring* error)
{
    BcryptAlg alg;
    BcryptHash hash;
    std::vector<UCHAR> objectBuffer;
    std::wstring localError;
    if (! OpenSha256 (alg, hash, objectBuffer, localError))
    {
        if (error)
            *error = localError;
        return {};
    }
    const auto* p = static_cast<const unsigned char*> (data);
    size_t left = data ? len : 0;
    while (left > 0)
    {
        const size_t step = left > (1u << 20) ? (1u << 20) : left;
        const NTSTATUS st = BCryptHashData (hash.h, const_cast<PUCHAR> (reinterpret_cast<const UCHAR*> (p)),
                                            static_cast<ULONG> (step), 0);
        if (st < 0)
        {
            if (error)
                *error = ShaError (L"SHA-256 计算失败", st);
            return {};
        }
        p += step;
        left -= step;
    }
    unsigned char digest[32] = {};
    const NTSTATUS st = BCryptFinishHash (hash.h, digest, sizeof digest, 0);
    if (st < 0)
    {
        if (error)
            *error = ShaError (L"SHA-256 收尾失败", st);
        return {};
    }
    return HexLower (digest, sizeof digest);
}

bool Sha256FileHex (const std::wstring& path, std::wstring& outHexLower, std::wstring& error)
{
    outHexLower.clear ();
    error.clear ();
    HANDLE file = CreateFileW (path.c_str (), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        error = L"无法打开文件（错误码 " + std::to_wstring (GetLastError ()) + L"）：" + path;
        return false;
    }
    struct CloseGuard
    {
        HANDLE h;
        ~CloseGuard ()
        {
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle (h);
        }
    } guard {file};
    BcryptAlg alg;
    BcryptHash hash;
    std::vector<UCHAR> objectBuffer;
    if (! OpenSha256 (alg, hash, objectBuffer, error))
        return false;
    std::vector<char> chunk (65536);
    while (true)
    {
        DWORD read = 0;
        if (! ReadFile (file, chunk.data (), static_cast<DWORD> (chunk.size ()), &read, nullptr))
        {
            error = L"读取文件失败（错误码 " + std::to_wstring (GetLastError ()) + L"）：" + path;
            return false;
        }
        if (read == 0)
            break;
        const NTSTATUS st = BCryptHashData (hash.h, reinterpret_cast<PUCHAR> (chunk.data ()), read, 0);
        if (st < 0)
        {
            error = ShaError (L"SHA-256 计算失败", st);
            return false;
        }
    }
    unsigned char digest[32] = {};
    const NTSTATUS st = BCryptFinishHash (hash.h, digest, sizeof digest, 0);
    if (st < 0)
    {
        error = ShaError (L"SHA-256 收尾失败", st);
        return false;
    }
    outHexLower = HexLower (digest, sizeof digest);
    return true;
}

// --- release metadata -----------------------------------------------------------------------

CheckResult ParseLatestReleaseJson (const std::string& body, const std::wstring& currentVersion)
{
    CheckResult res;
    res.currentVersion = currentVersion;
    res.outcome = CheckOutcome::Error;
    Json::Value root;
    if (! Json::Parse (body, root) || ! root.isObject ())
    {
        res.error = L"更新接口返回了无法解析的 JSON";
        return res;
    }
    if (const Json::Value* msg = root.find ("message"))
    {
        const std::wstring text = Text::Trim (Text::ToWide (msg->str ()));
        if (! text.empty ())
        {
            res.error = L"更新接口返回错误：" + text;
            return res;
        }
    }
    auto isTrue = [] (const Json::Value* v) {
        return v && v->type == Json::Type::Bool && v->boolean;
    };
    if (isTrue (root.find ("draft")))
    {
        res.error = L"最新发行版仍为草稿（draft），暂不可更新";
        return res;
    }
    if (isTrue (root.find ("prerelease")))
    {
        res.error = L"最新发行版为预发布版（prerelease），已拒绝更新";
        return res;
    }
    const Json::Value* tag = root.find ("tag_name");
    if (! tag || ! tag->isString () || Text::Trim (Text::ToWide (tag->str ())).empty ())
    {
        res.error = L"更新接口缺少版本标签（tag_name）";
        return res;
    }
    res.release.tagName = Text::Trim (Text::ToWide (tag->str ()));
    Version latest;
    if (! ParseTagVersion (res.release.tagName, latest))
    {
        res.error = L"版本标签格式无效（要求 X.Y.Z）：" + res.release.tagName;
        return res;
    }
    res.release.version = FormatVersion (latest);
    Version current;
    if (! ParseStrictVersion (currentVersion, current))
    {
        res.error = L"当前版本号格式无效：" + currentVersion;
        return res;
    }
    const int cmp = CompareVersions (latest, current);
    if (cmp <= 0)
    {
        res.outcome = cmp == 0 ? CheckOutcome::UpToDate : CheckOutcome::Ahead;
        return res;
    }
    res.release.setupName = L"Netmusic-" + res.release.version + L"-win-x64-setup.exe";
    const Json::Value* assets = root.find ("assets");
    if (! assets || ! assets->isArray ())
    {
        res.error = L"更新接口缺少资产列表（assets）";
        return res;
    }
    bool haveExe = false;
    bool haveSha = false;
    for (const Json::Value& a : assets->array)
    {
        if (! a.isObject ())
            continue;
        const Json::Value* nameV = a.find ("name");
        if (! nameV || ! nameV->isString ())
            continue;
        const std::wstring name = Text::ToWide (nameV->str ());
        const bool isExe = name == res.release.setupName;
        const bool isSha = name == res.release.setupName + L".sha256";
        if (! isExe && ! isSha)
            continue;
        const Json::Value* urlV = a.find ("browser_download_url");
        const std::wstring url =
            (urlV && urlV->isString ()) ? Text::Trim (Text::ToWide (urlV->str ())) : std::wstring ();
        if (url.empty ())
        {
            res.error = L"发行资产缺少下载地址：" + name;
            return res;
        }
        Http::UrlParts parts;
        if (! Http::ParseUrl (url, parts))
        {
            res.error = L"发行资产下载地址无效：" + name;
            return res;
        }
        uint64_t size = 0;
        if (const Json::Value* sizeV = a.find ("size"))
        {
            if (! sizeV->isNumber () || sizeV->number < 0)
            {
                res.error = L"发行资产大小无效：" + name;
                return res;
            }
            size = static_cast<uint64_t> (sizeV->number);
        }
        if (isExe)
        {
            res.release.exeUrl = url;
            res.release.exeSize = size;
            haveExe = true;
        }
        else
        {
            res.release.shaUrl = url;
            haveSha = true;
        }
    }
    if (! haveExe)
    {
        res.error = L"未找到安装包资产：" + res.release.setupName;
        return res;
    }
    if (! haveSha)
    {
        res.error = L"未找到校验文件资产：" + res.release.setupName + L".sha256";
        return res;
    }
    res.outcome = CheckOutcome::NewerAvailable;
    return res;
}

CheckResult CheckLatest (const std::wstring& currentVersion, const Http::CancelToken* cancel)
{
    CheckResult res;
    res.currentVersion = currentVersion;
    const bool loopbackOverride = ApiOverrideActive ();
    const std::wstring url = EffectiveApiUrl ();
    const std::wstring headers = L"User-Agent: Netmusic-VST/" + currentVersion +
                                 L"\r\nAccept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
    const Http::Result r = Http::GetWithPolicyLimit (url, headers, kApiBodyLimit,
                                                     UpdateRedirectPolicy (loopbackOverride), cancel,
                                                     kReceiveTimeoutMs, kConnectTimeoutMs);
    if (r.cancelled)
    {
        res.cancelled = true;
        res.error = L"已取消";
        return res;
    }
    if (r.status != 200)
    {
        if (r.status == 403 || r.status == 429)
            res.error = L"GitHub 接口限流，请稍后重试";
        else if (r.status == 404)
            res.error = L"未找到正式发行版（Release）";
        else if (r.status > 0)
            res.error = L"检查更新失败：GitHub 接口返回 HTTP " + std::to_wstring (r.status);
        else
            res.error = r.error.empty () ? L"检查更新失败：网络错误" : r.error;
        return res;
    }
    if (! r.ok)
    {
        res.error = r.error.empty () ? L"检查更新失败：网络错误" : r.error;
        return res;
    }
    res = ParseLatestReleaseJson (r.body, currentVersion);
    if (res.outcome == CheckOutcome::NewerAvailable)
    {
        std::wstring urlError;
        if (! IsAllowedAssetUrl (res.release.exeUrl, loopbackOverride, urlError))
        {
            res.outcome = CheckOutcome::Error;
            res.error = L"安装包" + urlError;
            return res;
        }
        if (! IsAllowedAssetUrl (res.release.shaUrl, loopbackOverride, urlError))
        {
            res.outcome = CheckOutcome::Error;
            res.error = L"校验文件" + urlError;
            return res;
        }
    }
    return res;
}

// --- download & verification ----------------------------------------------------------------

DownloadResult DownloadRelease (const ReleaseInfo& release, const std::wstring& dataDir,
                                const Http::CancelToken* cancel,
                                const std::function<void (uint64_t got, uint64_t total)>& progress)
{
    DownloadResult res;
    res.version = release.version;
    res.setupName = release.setupName;
    auto cancelled = [cancel] () { return cancel && cancel->Cancelled (); };
    auto fail = [&res] (const std::wstring& error) {
        res.error = error;
        return res;
    };
    if (cancelled ())
    {
        res.cancelled = true;
        return fail (L"已取消");
    }
    if (release.setupName.empty () || release.version.empty () || release.exeUrl.empty () || release.shaUrl.empty ())
        return fail (L"更新信息不完整，无法下载");
    if (release.setupName.find (L'/') != std::wstring::npos || release.setupName.find (L'\\') != std::wstring::npos ||
        release.setupName.find (L"..") != std::wstring::npos)
        return fail (L"安装包文件名非法：" + release.setupName);
    const bool loopbackOverride = ApiOverrideActive ();
    std::wstring urlError;
    if (! IsAllowedAssetUrl (release.shaUrl, loopbackOverride, urlError))
        return fail (L"校验文件" + urlError);
    if (! IsAllowedAssetUrl (release.exeUrl, loopbackOverride, urlError))
        return fail (L"安装包" + urlError);
    const std::wstring updatesDir = dataDir.empty () ? std::wstring () : (dataDir + L"\\updates");
    std::wstring dirError;
    if (! CreateDirectoryTree (updatesDir, dirError))
        return fail (dirError);
    const Http::RedirectPolicy policy = UpdateRedirectPolicy (loopbackOverride);
    const std::wstring headers = L"User-Agent: Netmusic-VST/" + CurrentVersion () + L"\r\nAccept: application/octet-stream\r\n";

    // 1) Checksum document (<= 64 KiB).
    const Http::Result sha = Http::GetWithPolicyLimit (release.shaUrl, headers, kShaBodyLimit, policy, cancel,
                                                       kReceiveTimeoutMs, kConnectTimeoutMs);
    if (sha.cancelled || cancelled ())
    {
        res.cancelled = true;
        return fail (L"已取消");
    }
    if (sha.status != 200)
    {
        if (sha.status > 0)
            return fail (L"下载校验文件失败：HTTP " + std::to_wstring (sha.status));
        return fail (sha.error.empty () ? L"下载校验文件失败：网络错误" : sha.error);
    }
    if (! sha.ok)
        return fail (sha.error.empty () ? L"下载校验文件失败：网络错误" : sha.error);
    std::wstring expectedHex;
    std::wstring parseError;
    if (! ParseSha256File (sha.body, release.setupName, expectedHex, parseError))
        return fail (parseError);
    res.expectedSha256 = expectedHex;

    // 2) Stream the installer into <setupName>.part.
    const std::wstring finalPath = updatesDir + L"\\" + release.setupName;
    const std::wstring partPath = finalPath + L".part";
    DeleteFileW (partPath.c_str ());
    HANDLE file = CreateFileW (partPath.c_str (), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        const DWORD e = GetLastError ();
        return fail (L"无法写入更新目录（错误码 " + std::to_wstring (e) + L"）：" + updatesDir);
    }
    std::wstring writeError;
    ULONGLONG lastProgressTick = 0;
    bool progressStarted = false;
    const size_t maxBytes = release.exeSize > 0
                                ? static_cast<size_t> (release.exeSize)
                                : static_cast<size_t> (512ull * 1024ull * 1024ull);
    const Http::StreamResult stream = Http::GetStream (
        release.exeUrl, headers, maxBytes, policy,
        [&] (const char* data, size_t len, uint64_t got, uint64_t total) -> bool {
            if (cancelled ())
                return false;
            DWORD written = 0;
            if (! WriteFile (file, data, static_cast<DWORD> (len), &written, nullptr) || written != len)
            {
                writeError = L"写入安装包失败（错误码 " + std::to_wstring (GetLastError ()) + L"）";
                return false;
            }
            if (progress)
            {
                const ULONGLONG now = GetTickCount64 ();
                if (! progressStarted || now - lastProgressTick >= 100)
                {
                    progressStarted = true;
                    lastProgressTick = now;
                    progress (got, total != 0 ? total : release.exeSize);
                }
            }
            return true;
        },
        cancel, kReceiveTimeoutMs, kConnectTimeoutMs);
    CloseHandle (file);
    file = INVALID_HANDLE_VALUE;
    auto failPart = [&] (const std::wstring& error) {
        DeleteFileW (partPath.c_str ());
        res.error = error;
        return res;
    };
    if (stream.cancelled || cancelled ())
    {
        res.cancelled = true;
        return failPart (L"已取消");
    }
    if (! writeError.empty ())
        return failPart (writeError);
    if (stream.status != 200)
    {
        if (stream.status > 0)
            return failPart (L"下载安装包失败：HTTP " + std::to_wstring (stream.status));
        return failPart (stream.error.empty () ? L"下载安装包失败：网络错误" : stream.error);
    }
    if (! stream.ok)
    {
        if (release.exeSize > 0 && stream.error.find (L"大小上限") != std::wstring::npos)
            return failPart (L"下载大小不符：响应超过声明的 " + std::to_wstring (release.exeSize) +
                             L" 字节（可能文件不完整或被篡改）");
        return failPart (stream.error.empty () ? L"下载安装包失败：网络错误" : stream.error);
    }

    // 3) Verify size, MZ header and SHA-256 before the atomic replace.
    const uint64_t actualBytes = stream.bytes;
    if (actualBytes < 1024)
        return failPart (L"下载的安装包过小（" + std::to_wstring (actualBytes) + L" 字节）");
    if (release.exeSize > 0 && actualBytes != release.exeSize)
        return failPart (L"下载大小不符：期望 " + std::to_wstring (release.exeSize) + L"，实际 " +
                         std::to_wstring (actualBytes) + L" 字节");
    {
        HANDLE rf = CreateFileW (partPath.c_str (), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (rf == INVALID_HANDLE_VALUE)
            return failPart (L"无法读取已下载的安装包");
        unsigned char magic[2] = {0, 0};
        DWORD got = 0;
        const BOOL readOk = ReadFile (rf, magic, 2, &got, nullptr);
        CloseHandle (rf);
        if (! readOk || got != 2 || magic[0] != 'M' || magic[1] != 'Z')
            return failPart (L"下载的文件不是有效的 Windows 可执行文件（缺少 MZ 头）");
    }
    std::wstring actualHex;
    std::wstring hashError;
    if (! Sha256FileHex (partPath, actualHex, hashError))
        return failPart (hashError);
    if (actualHex != expectedHex)
        return failPart (L"SHA-256 校验失败：安装包哈希与 .sha256 不一致");
    if (! MoveFileExW (partPath.c_str (), finalPath.c_str (), MOVEFILE_REPLACE_EXISTING))
    {
        const DWORD e = GetLastError ();
        return failPart (L"替换安装包文件失败（错误码 " + std::to_wstring (e) + L"）");
    }
    if (progress)
        progress (actualBytes, actualBytes);
    res.ok = true;
    res.setupPath = finalPath;
    res.bytes = actualBytes;
    return res;
}

VerifyResult VerifyDownloadedPackage (const std::wstring& setupPath, const std::wstring& expectedSha256)
{
    VerifyResult res;
    const std::wstring expected = Text::ToLower (Text::Trim (expectedSha256));
    bool validExpected = expected.size () == 64;
    for (size_t i = 0; validExpected && i < expected.size (); ++i)
        validExpected = (expected[i] >= L'0' && expected[i] <= L'9') || (expected[i] >= L'a' && expected[i] <= L'f');
    if (! validExpected)
    {
        res.error = L"已记录的 SHA-256 无效，无法校验安装包";
        return res;
    }
    std::wstring actual;
    std::wstring error;
    if (! Sha256FileHex (setupPath, actual, error))
    {
        res.error = error;
        return res;
    }
    res.actualSha256 = actual;
    if (actual != expected)
    {
        res.error = L"安装包 SHA-256 与已验证哈希不一致，已拒绝启动安装器";
        return res;
    }
    res.ok = true;
    return res;
}

// --- installer launch -----------------------------------------------------------------------

InstallLocation ReadInstallLocation ()
{
    struct Candidate
    {
        HKEY hive;
        const wchar_t* subKey;
        const wchar_t* label;
    };
    const Candidate candidates[] = {
        {HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Netmusic.VST3.G1oow",
         L"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Netmusic.VST3.G1oow"},
        {HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Netmusic.VST3.G1oow",
         L"HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Netmusic.VST3.G1oow"},
        {HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Netmusic.VST3.G1oow_is1",
         L"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Netmusic.VST3.G1oow_is1"},
        {HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Netmusic.VST3.G1oow_is1",
         L"HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Netmusic.VST3.G1oow_is1"},
    };
    for (const auto& c : candidates)
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW (c.hive, c.subKey, 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS || ! key)
            continue;
        std::wstring location;
        const bool hasLocation = ReadRegString (key, L"InstallLocation", location);
        DWORD mode = 0;
        const bool hasMode = ReadRegDword (key, L"InstallMode", mode);
        RegCloseKey (key);
        if (! hasLocation)
            continue;
        const std::wstring dir = NormalizeInstallDir (location);
        if (dir.empty ())
            continue;
        InstallLocation out;
        out.found = true;
        out.installDir = dir;
        out.allUsers = (hasMode && mode == 1) || c.hive == HKEY_LOCAL_MACHINE;
        out.keyPath = c.label;
        return out;
    }
    return InstallLocation ();
}

std::wstring BuildInstallerParams (const InstallLocation& loc, unsigned long pid)
{
    const bool allUsers = loc.found && loc.allUsers;
    const std::wstring dir = loc.found ? NormalizeInstallDir (loc.installDir) : std::wstring ();
    if (! dir.empty ())
    {
        for (const wchar_t c : dir)
        {
            if (c == L'"' || c < 0x20 || c == 0x7F)
                return {};
        }
        // The directory is embedded inside /DIR="..." with '"' and control characters rejected.
    }
    std::wstring params = allUsers ? L"/ALLUSERS" : L"/CURRENTUSER";
    if (! dir.empty ())
        params += L" /DIR=\"" + dir + L"\"";
    params += L" /WAIT_PID=" + std::to_wstring (pid);
    return params;
}

LaunchResult LaunchInstaller (const std::wstring& setupExePath, const InstallLocation& loc, unsigned long pid)
{
    LaunchResult res;
    if (setupExePath.empty ())
    {
        res.error = L"安装包路径为空";
        return res;
    }
    res.params = BuildInstallerParams (loc, pid);
    if (res.params.empty ())
    {
        res.error = L"安装目录包含非法字符，无法构造安装参数";
        return res;
    }
    const HINSTANCE h =
        ShellExecuteW (nullptr, L"open", setupExePath.c_str (), res.params.c_str (), nullptr, SW_SHOWNORMAL);
    const INT_PTR code = reinterpret_cast<INT_PTR> (h);
    if (code <= 32)
    {
        std::wstring reason;
        if (code == 0 || code == 5 || code == 1223)
            reason = L"权限被拒绝或操作被取消";
        else if (code == 2 || code == 3)
            reason = L"找不到安装包文件";
        else if (code == 26 || code == 27 || code == 31 || code == 32)
            reason = L"无法打开安装包文件";
        else
            reason = L"系统无法启动该安装包";
        res.error = L"启动安装器失败：" + reason + L"（错误码 " + std::to_wstring (code) + L"）";
        return res;
    }
    res.ok = true;
    return res;
}

} // namespace Netmusic::Update
