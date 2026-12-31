#include "runtime.h"
#include "json.h"
#include "text.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include <fstream>
#include <sstream>

namespace Netmusic {

namespace {

void ModuleMarker () {}

std::wstring ReadEnv (const wchar_t* name)
{
    wchar_t buf[4096];
    const DWORD n = GetEnvironmentVariableW (name, buf, static_cast<DWORD> (sizeof buf / sizeof buf[0]));
    if (n == 0 || n >= sizeof buf / sizeof buf[0])
        return {};
    return std::wstring (buf, n);
}

Path LocalAppDataDir ()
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

std::string ReadAll (const Path& p)
{
    std::ifstream in (p, std::ios::binary);
    if (! in)
        return {};
    std::ostringstream ss;
    ss << in.rdbuf ();
    return ss.str ();
}

bool WriteAllAtomic (const Path& p, const std::string& data)
{
    std::error_code ec;
    if (p.has_parent_path ())
        std::filesystem::create_directories (p.parent_path (), ec);
    Path tmp = p;
    tmp += L".tmp";
    {
        std::ofstream out (tmp, std::ios::binary | std::ios::trunc);
        if (! out)
            return false;
        out.write (data.data (), static_cast<std::streamsize> (data.size ()));
        if (! out)
            return false;
    }
    return MoveFileExW (tmp.c_str (), p.c_str (), MOVEFILE_REPLACE_EXISTING) != 0;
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

Path RepoRoot ()
{
    Path dir = ModuleDir ();
    for (int depth = 0; depth < 8 && ! dir.empty (); ++depth)
    {
        std::error_code ec;
        if (std::filesystem::exists (dir / L"AGENTS.md", ec))
            return dir;
        const Path parent = dir.parent_path ();
        if (parent == dir)
            break;
        dir = parent;
    }
    return {};
}

bool IsFallback ()
{
    return RepoRoot ().empty ();
}

Path DataDir ()
{
    // Test seam (T01): NETMUSIC_DATA_DIR redirects runtime data to an isolated directory.
    const std::wstring overrideDir = ReadEnv (L"NETMUSIC_DATA_DIR");
    if (! overrideDir.empty ())
        return Path (overrideDir);
    const Path root = RepoRoot ();
    if (! root.empty ())
        return root / L".runtime";
    return LocalAppDataDir ();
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

int ClearCache ()
{
    const Path cache = CacheDir ();
    std::error_code ec;
    if (! std::filesystem::exists (cache, ec))
        return 0;
    int removed = 0;
    for (std::filesystem::recursive_directory_iterator it (cache, ec), end; ! ec && it != end; it.increment (ec))
        if (it->is_regular_file (ec))
            ++removed;
    std::filesystem::remove_all (cache, ec);
    return removed;
}

} // namespace Runtime

Config Config::Load ()
{
    Config cfg;
    const std::string raw = ReadAll (Runtime::ConfigPath ());
    if (raw.empty ())
        return cfg;
    Json::Value root;
    if (! Json::Parse (raw, root) || ! root.isObject ())
        return cfg;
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
    return cfg;
}

bool Config::Save (std::wstring* error) const
{
    std::string body = "{\n";
    body += "  \"cookie\": " + Json::Quote (Text::ToUtf8 (cookie)) + ",\n";
    body += "  \"quality\": " + Json::Quote (Text::ToUtf8 (quality)) + ",\n";
    body += "  \"font\": " + Json::Quote (Text::ToUtf8 (font)) + ",\n";
    body += "  \"zoom\": " + std::to_string (zoom) + "\n";
    body += "}\n";
    if (! WriteAllAtomic (Runtime::ConfigPath (), body))
    {
        if (error)
            *error = L"写入配置文件失败：" + Runtime::ConfigPath ().wstring ();
        return false;
    }
    return true;
}

} // namespace Netmusic
