#include "runtime.h"
#include "json.h"
#include "text.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cwctype>
#include <cwchar>
#include <fstream>
#include <functional>
#include <sstream>

namespace Netmusic {

namespace {

void ModuleMarker () {}

// Guards every read-modify-write of config.json across plugin instances (and host processes in
// the same user session) so two instances never clobber each other's fields. The mutex name is
// derived from the active config path so isolated data directories never contend with each other.
std::wstring ConfigMutexName ()
{
    std::wstring key = Runtime::ConfigPath ().lexically_normal ().wstring ();
    for (auto& c : key)
        c = static_cast<wchar_t> (std::towlower (c));
    const size_t h = std::hash<std::wstring> {} (key);
    wchar_t buf[64];
    std::swprintf (buf, sizeof buf / sizeof buf[0], L"Local\\NetmusicVST.Config.%08llx",
                   static_cast<unsigned long long> (h));
    return buf;
}

struct ConfigMutex
{
    HANDLE handle = nullptr;
    bool held = false;

    explicit ConfigMutex (DWORD timeoutMs)
    {
        handle = CreateMutexW (nullptr, FALSE, ConfigMutexName ().c_str ());
        if (! handle)
            return;
        const DWORD w = WaitForSingleObject (handle, timeoutMs);
        held = (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED);
    }
    ~ConfigMutex ()
    {
        if (held && handle)
            ReleaseMutex (handle);
        if (handle)
            CloseHandle (handle);
    }
    ConfigMutex (const ConfigMutex&) = delete;
    ConfigMutex& operator= (const ConfigMutex&) = delete;
};

std::wstring ReadEnv (const wchar_t* name)
{
    wchar_t buf[4096];
    const DWORD n = GetEnvironmentVariableW (name, buf, static_cast<DWORD> (sizeof buf / sizeof buf[0]));
    if (n == 0 || n >= sizeof buf / sizeof buf[0])
        return {};
    return std::wstring (buf, n);
}

Path ComputeLocalAppDataDir ()
{
    PWSTR p = nullptr;
    Path result;
    if (SUCCEEDED (SHGetKnownFolderPath (FOLDERID_LocalAppData, 0, nullptr, &p)) && p)
        result = Path (p) / L"NetmusicVST";
    if (p)
        CoTaskMemFree (p);
    if (result.empty ())
        result = Path (L".") / L"NetmusicVST";
    return result;
}

enum class ReadStatus { Missing, Ok, Error };

// Distinguishes "no config yet / zero bytes" from "the file exists but could not be read"
// (permissions, share lock, I/O error): the latter must never be treated as an empty config that
// a later save would write over.
ReadStatus ReadAll (const Path& p, std::string& out)
{
    out.clear ();
    std::error_code ec;
    const std::filesystem::file_status st = std::filesystem::status (p, ec);
    if (ec)
    {
        if (ec == std::errc::no_such_file_or_directory)
            return ReadStatus::Missing;
        return ReadStatus::Error;
    }
    if (! std::filesystem::exists (st))
        return ReadStatus::Missing;
    std::ifstream in (p, std::ios::binary);
    if (! in)
        return ReadStatus::Error;
    std::ostringstream ss;
    ss << in.rdbuf ();
    if (in.bad ())
        return ReadStatus::Error;
    out = ss.str ();
    return ReadStatus::Ok;
}

std::string ReadAllBestEffort (const Path& p)
{
    std::string out;
    ReadAll (p, out);
    return out;
}

// Writes |data| to a sibling temp file whose name is unique per process and call (pid + sequence),
// then atomically replaces |p|. A fixed "<file>.tmp" name races between instances (truncate /
// MoveFileEx conflicts), so every writer gets its own temp file and cleans it up on failure.
bool WriteAllAtomic (const Path& p, const std::string& data)
{
    std::error_code ec;
    if (p.has_parent_path ())
        std::filesystem::create_directories (p.parent_path (), ec);
    static std::atomic<unsigned long long> sequence {0};
    const unsigned long long seq = ++sequence;
    Path tmp = p;
    tmp += L".tmp." + std::to_wstring (GetCurrentProcessId ()) + L"." + std::to_wstring (seq);
    {
        std::ofstream out (tmp, std::ios::binary | std::ios::trunc);
        if (! out)
            return false;
        out.write (data.data (), static_cast<std::streamsize> (data.size ()));
        out.flush ();
        if (! out)
        {
            out.close ();
            std::error_code rec;
            std::filesystem::remove (tmp, rec);
            return false;
        }
    }
    for (int attempt = 0; attempt < 5; ++attempt)
    {
        if (MoveFileExW (tmp.c_str (), p.c_str (), MOVEFILE_REPLACE_EXISTING))
            return true;
        const DWORD err = GetLastError ();
        if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED)
            break;
        Sleep (10);
    }
    std::error_code rec;
    std::filesystem::remove (tmp, rec);
    return false;
}

void ReadFieldsFromObject (const Json::Value& root, Config& cfg)
{
    if (const auto* v = root.find ("cookie"))
        cfg.cookie = Text::NormalizeCookie (Text::ToWide (v->str ()));
    if (const auto* v = root.find ("quality"))
    {
        const std::wstring q = Text::ToLower (Text::Trim (Text::ToWide (v->str ())));
        if (q == L"lossless" || q == L"exhigh" || q == L"standard")
            cfg.quality = q;
    }
    if (const auto* v = root.find ("font"))
        cfg.font = Text::Trim (Text::ToWide (v->str ()));
    if (const auto* v = root.find ("zoom"))
    {
        const int z = static_cast<int> (v->integer (100));
        if (z >= kZoomMin && z <= kZoomMax)
            cfg.zoom = z;
    }
}

// True when the byte after a JSON string/value ends it as a valid object member (`,` / `}` / EOF).
// Guards against treating a following key's opening quote as this string's closing quote.
bool IsValueBoundary (const std::string& raw, size_t after)
{
    size_t i = after;
    while (i < raw.size () && (raw[i] == ' ' || raw[i] == '\t' || raw[i] == '\r' || raw[i] == '\n'))
        ++i;
    return i >= raw.size () || raw[i] == ',' || raw[i] == '}';
}

// Locates the JSON literal that follows "key": in |raw| (used only to salvage what is still
// readable from a damaged config.json).
bool FindFieldLiteral (const std::string& raw, const char* key, std::string& literal)
{
    const std::string needle = std::string ("\"") + key + "\"";
    size_t pos = raw.find (needle);
    while (pos != std::string::npos)
    {
        size_t i = pos + needle.size ();
        while (i < raw.size () && (raw[i] == ' ' || raw[i] == '\t' || raw[i] == '\r' || raw[i] == '\n'))
            ++i;
        if (i < raw.size () && raw[i] == ':')
        {
            ++i;
            while (i < raw.size () && (raw[i] == ' ' || raw[i] == '\t' || raw[i] == '\r' || raw[i] == '\n'))
                ++i;
            if (i < raw.size () && raw[i] == '"')
            {
                bool escaped = false;
                for (size_t j = i + 1; j < raw.size (); ++j)
                {
                    const char c = raw[j];
                    if (escaped)
                    {
                        escaped = false;
                        continue;
                    }
                    if (c == '\\')
                    {
                        escaped = true;
                        continue;
                    }
                    if (static_cast<unsigned char> (c) < 0x20)
                        break; // raw control character: not a valid JSON string
                    if (c == '"')
                    {
                        // A closing quote not followed by a member separator belongs to another
                        // token (e.g. the next key); do not accept it as this value's end.
                        if (IsValueBoundary (raw, j + 1))
                        {
                            literal = raw.substr (i, j - i + 1);
                            return true;
                        }
                        break;
                    }
                }
            }
            else if (i < raw.size () && (raw[i] == '-' || raw[i] == '+' ||
                                         std::isdigit (static_cast<unsigned char> (raw[i]))))
            {
                size_t j = i;
                while (j < raw.size () && (std::isdigit (static_cast<unsigned char> (raw[j])) || raw[j] == '-' ||
                                           raw[j] == '+' || raw[j] == '.' || raw[j] == 'e' || raw[j] == 'E'))
                    ++j;
                if (IsValueBoundary (raw, j))
                {
                    literal = raw.substr (i, j - i);
                    return true;
                }
            }
        }
        pos = raw.find (needle, pos + needle.size ());
    }
    return false;
}

// Validates one salvaged JSON literal by wrapping it in a tiny object and running the real parser.
const Json::Value* ParseLiteralField (const std::string& literal, Json::Value& holder)
{
    if (! Json::Parse ("{\"v\":" + literal + "}", holder))
        return nullptr;
    const Json::Value* v = holder.find ("v");
    return v;
}

// Best-effort recovery of readable fields from a damaged config.json (e.g. truncated tail).
unsigned SalvageFields (const std::string& raw, Config& out)
{
    unsigned got = 0;
    std::string literal;
    Json::Value holder;

    if (FindFieldLiteral (raw, "cookie", literal))
    {
        if (const Json::Value* v = ParseLiteralField (literal, holder); v && v->isString ())
        {
            out.cookie = Text::NormalizeCookie (Text::ToWide (v->str ()));
            got |= kCfgCookie;
        }
    }
    if (FindFieldLiteral (raw, "quality", literal))
    {
        if (const Json::Value* v = ParseLiteralField (literal, holder); v && v->isString ())
        {
            const std::wstring q = Text::ToLower (Text::Trim (Text::ToWide (v->str ())));
            if (q == L"lossless" || q == L"exhigh" || q == L"standard")
            {
                out.quality = q;
                got |= kCfgQuality;
            }
        }
    }
    if (FindFieldLiteral (raw, "font", literal))
    {
        if (const Json::Value* v = ParseLiteralField (literal, holder); v && v->isString ())
        {
            out.font = Text::Trim (Text::ToWide (v->str ()));
            got |= kCfgFont;
        }
    }
    if (FindFieldLiteral (raw, "zoom", literal))
    {
        if (const Json::Value* v = ParseLiteralField (literal, holder); v && v->isNumber ())
        {
            const int z = static_cast<int> (v->integer (100));
            if (z >= kZoomMin && z <= kZoomMax)
            {
                out.zoom = z;
                got |= kCfgZoom;
            }
        }
    }
    return got;
}

bool LooksLikeLoginCookie (const std::string& raw)
{
    std::string lower = raw;
    for (char& c : lower)
        c = static_cast<char> (std::tolower (static_cast<unsigned char> (c)));
    return lower.find ("music_u=") != std::string::npos;
}

// True when |cookie| carries a non-empty MUSIC_U value (the only credential that actually logs in).
bool HasUsableLoginCookie (const std::wstring& cookie)
{
    const std::wstring lower = Text::ToLower (cookie);
    const size_t pos = lower.find (L"music_u=");
    if (pos == std::wstring::npos)
        return false;
    const size_t end = lower.find (L';', pos);
    const std::wstring value =
        lower.substr (pos + 8, end == std::wstring::npos ? std::wstring::npos : end - pos - 8);
    return ! Text::Trim (value).empty ();
}

// Copies the damaged config.json to a timestamped sibling (config.json.corrupt-<stamp>[-n]).
// Idempotent: an existing backup with identical bytes is reused so Load+Save do not pile up
// duplicate copies. Returns the backup file name, or empty on failure with |error| set.
std::wstring BackupCorruptConfig (const Path& path, const std::string& raw, std::wstring* error)
{
    const Path dir = path.parent_path ();
    const std::wstring stem = path.filename ().wstring ();
    const std::wstring prefix = stem + L".corrupt-";
    std::error_code ec;
    for (std::filesystem::directory_iterator it (dir, ec), end; ! ec && it != end; it.increment (ec))
    {
        std::error_code fec;
        if (! it->is_regular_file (fec) || fec)
            continue;
        const std::wstring name = it->path ().filename ().wstring ();
        if (name.rfind (prefix, 0) != 0)
            continue;
        if (ReadAllBestEffort (it->path ()) == raw)
            return name;
    }
    SYSTEMTIME st {};
    GetLocalTime (&st);
    wchar_t stamp[32];
    std::swprintf (stamp, sizeof stamp / sizeof stamp[0], L"%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth,
                   st.wDay, st.wHour, st.wMinute, st.wSecond);
    for (int seq = 0; seq < 1000; ++seq)
    {
        std::wstring name = prefix + stamp;
        if (seq > 0)
            name += L"-" + std::to_wstring (seq);
        const Path dest = dir / name;
        std::error_code eec;
        if (std::filesystem::exists (dest, eec) && ! eec)
            continue;
        std::ofstream out (dest, std::ios::binary | std::ios::trunc);
        if (! out)
        {
            if (error)
                *error = L"备份损坏的配置文件失败：" + dest.wstring ();
            return {};
        }
        out.write (raw.data (), static_cast<std::streamsize> (raw.size ()));
        out.flush ();
        if (! out)
        {
            out.close ();
            std::error_code rec;
            std::filesystem::remove (dest, rec);
            if (error)
                *error = L"备份损坏的配置文件失败：" + dest.wstring ();
            return {};
        }
        return name;
    }
    if (error)
        *error = L"备份损坏的配置文件失败（备份文件名冲突）";
    return {};
}

std::string SerializeConfig (const Config& cfg)
{
    std::string body = "{\n";
    body += "  \"cookie\": " + Json::Quote (Text::ToUtf8 (cfg.cookie)) + ",\n";
    body += "  \"quality\": " + Json::Quote (Text::ToUtf8 (cfg.quality)) + ",\n";
    body += "  \"font\": " + Json::Quote (Text::ToUtf8 (cfg.font)) + ",\n";
    body += "  \"zoom\": " + std::to_string (cfg.zoom) + "\n";
    body += "}\n";
    return body;
}

} // namespace

namespace Runtime {

Path ModuleDir ()
{
    HMODULE h = nullptr;
    if (! GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCWSTR> (&ModuleMarker), &h) ||
        ! h)
        return {};
    wchar_t buf[4096];
    const DWORD n = GetModuleFileNameW (h, buf, static_cast<DWORD> (sizeof buf / sizeof buf[0]));
    if (n == 0)
        return {};
    return Path (std::wstring (buf, n)).parent_path ();
}

Path LocalAppDataDir ()
{
    return ComputeLocalAppDataDir ();
}

Path RepoRootForModuleDir (const Path& moduleDir)
{
    if (moduleDir.empty ())
        return {};
    Path dir = moduleDir.lexically_normal ();
    // Only the repo's own standard build output (<root>/dist/Netmusic.vst3/...) counts as a
    // development build. Installed/extracted copies may sit under any parent directory that
    // happens to contain an AGENTS.md — those must still use %LOCALAPPDATA%\NetmusicVST.
    for (int depth = 0; depth < 12 && ! dir.empty (); ++depth)
    {
        std::error_code ec;
        if (std::filesystem::exists (dir / L"AGENTS.md", ec) && ! ec)
        {
            const Path rel = moduleDir.lexically_normal ().lexically_relative (dir);
            std::wstring key = rel.wstring ();
            for (auto& c : key)
            {
                c = static_cast<wchar_t> (std::towlower (c));
                if (c == L'\\')
                    c = L'/';
            }
            constexpr wchar_t kBundlePrefix[] = L"dist/netmusic.vst3/";
            const size_t prefixLen = (sizeof kBundlePrefix / sizeof kBundlePrefix[0]) - 1;
            if (key.size () > prefixLen && key.compare (0, prefixLen, kBundlePrefix) == 0)
                return dir;
        }
        const Path parent = dir.parent_path ();
        if (parent == dir)
            break;
        dir = parent;
    }
    return {};
}

Path RepoRoot ()
{
    return RepoRootForModuleDir (ModuleDir ());
}

bool IsFallback ()
{
    return RepoRoot ().empty ();
}

Path DefaultDataDirForModuleDir (const Path& moduleDir)
{
    const Path root = RepoRootForModuleDir (moduleDir);
    if (! root.empty ())
        return root / L".runtime";
    return LocalAppDataDir ();
}

Path DefaultDataDir ()
{
    return DefaultDataDirForModuleDir (ModuleDir ());
}

Path DataDir ()
{
    // Test seam (T01): NETMUSIC_DATA_DIR redirects runtime data to an isolated directory.
    const std::wstring overrideDir = ReadEnv (L"NETMUSIC_DATA_DIR");
    if (! overrideDir.empty ())
        return Path (overrideDir);
    return DefaultDataDir ();
}

bool DataDirWritable ()
{
    const Path dir = DataDir ();
    if (dir.empty ())
        return false;
    std::error_code ec;
    std::filesystem::create_directories (dir, ec);
    if (ec)
        return false;
    const Path probe = dir / (L".netmusic-write-test-" + std::to_wstring (GetCurrentProcessId ()) + L".tmp");
    {
        std::ofstream out (probe, std::ios::binary | std::ios::trunc);
        if (! out)
            return false;
        out.put ('x');
        if (! out)
        {
            out.close ();
            std::error_code rmEc;
            std::filesystem::remove (probe, rmEc);
            return false;
        }
    }
    const bool removed = std::filesystem::remove (probe, ec);
    return removed && ! ec;
}

Path CacheDir ()
{
    return DataDir () / L"cache";
}

Path ConfigPath ()
{
    return DataDir () / L"config.json";
}

std::wstring EnvString (const wchar_t* name)
{
    return ReadEnv (name);
}

bool TestMode ()
{
    return ReadEnv (L"NETMUSIC_EDITOR_TEST") == L"1";
}

namespace {

// Case-insensitive, separator-normalized key for comparing the cache path with its data dir.
std::wstring PathKeyForCompare (const Path& p)
{
    std::wstring s = p.lexically_normal ().wstring ();
    while (s.size () > 1 && (s.back () == L'\\' || s.back () == L'/'))
        s.pop_back ();
    for (auto& c : s)
        c = static_cast<wchar_t> (std::towlower (c));
    return s;
}

} // namespace

CacheClearResult ClearCache ()
{
    CacheClearResult res;
    const Path dataDir = DataDir ();
    const Path cache = dataDir / L"cache";
    // Only ever delete <DataDir>/cache. Paths are compared after normalization and
    // case-folding so a trailing separator in NETMUSIC_DATA_DIR does not break the guard.
    if (dataDir.empty () || cache.filename () != Path (L"cache") ||
        PathKeyForCompare (cache.parent_path ()) != PathKeyForCompare (dataDir))
    {
        res.error = L"缓存目录路径异常，未执行清理：" + cache.wstring ();
        return res;
    }
    std::error_code ec;
    const bool exists = std::filesystem::exists (cache, ec);
    if (ec)
    {
        res.error = L"检查缓存目录失败：" + cache.wstring ();
        return res;
    }
    if (! exists)
    {
        res.ok = true;
        res.removedFiles = 0;
        return res;
    }
    int removed = 0;
    for (std::filesystem::recursive_directory_iterator it (cache, ec), end; ! ec && it != end; it.increment (ec))
        if (it->is_regular_file (ec))
            ++removed;
    if (ec)
    {
        res.error = L"枚举缓存文件失败：" + cache.wstring ();
        return res;
    }
    std::error_code rmEc;
    const uintmax_t deleted = std::filesystem::remove_all (cache, rmEc);
    if (rmEc)
    {
        res.removedFiles = static_cast<int> (deleted);
        res.error = L"删除缓存失败：" + cache.wstring ();
        return res;
    }
    std::error_code checkEc;
    if (std::filesystem::exists (cache, checkEc) || checkEc)
    {
        res.removedFiles = static_cast<int> (deleted);
        res.error = L"缓存目录未能完全删除：" + cache.wstring ();
        return res;
    }
    res.ok = true;
    res.removedFiles = removed;
    return res;
}

} // namespace Runtime

Config Config::Load ()
{
    const Path path = Runtime::ConfigPath ();
    std::string first;
    const ReadStatus firstStatus = ReadAll (path, first);
    if (firstStatus == ReadStatus::Error)
    {
        // The file exists but cannot be read: never pretend it is empty (a later save would then
        // replace the only copy of a possibly logged-in config).
        Config cfg;
        cfg.corrupt = true;
        cfg.loadNote = L"读取配置文件 config.json 失败（无权限或被占用），已回退默认设置且未改动原文件：" + path.wstring ();
        return cfg;
    }
    if (firstStatus == ReadStatus::Missing || first.empty ())
        return Config (); // missing or zero-byte config: defaults, not "corrupt"
    {
        Json::Value root;
        if (Json::Parse (first, root) && root.isObject ())
        {
            Config cfg;
            ReadFieldsFromObject (root, cfg);
            return cfg;
        }
    }
    // Non-empty but not a valid JSON object: never hand back a silent default that a later save
    // would write over the only copy of a (possibly logged-in) config. Back it up under the same
    // inter-process mutex writers use, then fall back to defaults with a readable warning.
    ConfigMutex mutex (5000);
    std::string raw = first;
    if (mutex.held)
    {
        const ReadStatus reStatus = ReadAll (path, raw);
        if (reStatus == ReadStatus::Missing)
            return Config (); // removed meanwhile
        if (reStatus == ReadStatus::Ok && ! raw.empty ())
        {
            Json::Value root;
            if (Json::Parse (raw, root) && root.isObject ())
            {
                Config repaired;
                ReadFieldsFromObject (root, repaired);
                return repaired; // another instance repaired/rewrote it meanwhile
            }
        }
    }
    Config cfg;
    cfg.corrupt = true;
    if (! mutex.held)
    {
        cfg.loadNote = L"配置文件 config.json 已损坏，但等待配置锁超时，未能备份；已回退默认设置，请检查：" +
                       path.wstring ();
        return cfg;
    }
    const std::wstring backup = raw.empty () ? std::wstring () : BackupCorruptConfig (path, raw, nullptr);
    cfg.corruptBackup = backup;
    if (! backup.empty ())
        cfg.loadNote = L"配置文件 config.json 已损坏，原文件已备份为 " + backup + L"，已回退默认设置。";
    else
        cfg.loadNote = L"配置文件 config.json 已损坏且备份失败，已回退默认设置，请手动检查：" + path.wstring ();
    return cfg;
}

bool Config::SaveFields (unsigned fields, std::wstring* error, Config* merged) const
{
    auto fail = [error] (const std::wstring& msg) {
        if (error)
            *error = msg;
        return false;
    };
    const Path path = Runtime::ConfigPath ();
    std::error_code ec;
    if (path.has_parent_path ())
        std::filesystem::create_directories (path.parent_path (), ec);

    ConfigMutex mutex (10000);
    if (! mutex.held)
        return fail (L"等待配置写入锁超时，未保存：" + path.wstring ());

    std::string raw;
    const ReadStatus readStatus = ReadAll (path, raw);
    if (readStatus == ReadStatus::Error)
        return fail (L"读取配置文件失败（无权限或被占用），未写入：" + path.wstring ());
    Config base;
    if (readStatus == ReadStatus::Ok && ! raw.empty ())
    {
        Json::Value root;
        if (Json::Parse (raw, root) && root.isObject ())
        {
            ReadFieldsFromObject (root, base);
        }
        else
        {
            std::wstring bkError;
            const std::wstring backup = BackupCorruptConfig (path, raw, &bkError);
            if (backup.empty ())
                return fail (bkError.empty () ? L"配置文件损坏且备份失败，未写入：" + path.wstring ()
                                              : bkError + L"，未写入：" + path.wstring ());
            const unsigned salvaged = SalvageFields (raw, base);
            const bool salvagedLogin = (salvaged & kCfgCookie) != 0 && HasUsableLoginCookie (base.cookie);
            const bool loginLost = ! salvagedLogin && LooksLikeLoginCookie (raw);
            const bool writingNewLogin = (fields & kCfgCookie) != 0 && HasUsableLoginCookie (cookie);
            if (loginLost && ! writingNewLogin)
                return fail (L"配置文件损坏（已备份为 " + backup + L"），原登录态无法安全恢复，为避免空登录态覆盖已取消保存。");
        }
    }

    Config out = base;
    if (fields & kCfgCookie)
        out.cookie = Text::NormalizeCookie (cookie);
    if (fields & kCfgQuality)
        out.quality = quality;
    if (fields & kCfgFont)
        out.font = font;
    if (fields & kCfgZoom)
        out.zoom = zoom;
    out.corrupt = false;
    out.loadNote.clear ();
    out.corruptBackup.clear ();

    if (! WriteAllAtomic (path, SerializeConfig (out)))
        return fail (L"写入配置文件失败：" + path.wstring ());
    if (merged)
        *merged = out;
    return true;
}

} // namespace Netmusic
