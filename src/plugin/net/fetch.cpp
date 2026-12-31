#include "fetch.h"
#include "http.h"
#include "text.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace Netmusic::Fetch {

namespace {

bool Cancelled (const Callbacks& cb)
{
    return cb.cancel && cb.cancel->Cancelled ();
}

std::wstring ExtFromType (const Netease::UrlInfo& url)
{
    std::wstring type = Text::ToLower (Text::Trim (url.type));
    if (type == L"flac" || type == L"mp3" || type == L"m4a" || type == L"aac" || type == L"ogg" || type == L"wav")
        return type;
    const std::wstring lowUrl = Text::ToLower (url.url);
    auto endsWith = [] (const std::wstring& s, const wchar_t* suffix) {
        const std::wstring suf (suffix);
        return s.size () >= suf.size () && s.compare (s.size () - suf.size (), suf.size (), suf) == 0;
    };
    if (endsWith (lowUrl, L".flac"))
        return L"flac";
    if (endsWith (lowUrl, L".m4a") || endsWith (lowUrl, L".mp4"))
        return L"m4a";
    return L"mp3";
}

std::wstring FormatSize (uint64_t bytes)
{
    wchar_t buf[64];
    if (bytes >= (1ull << 20))
        swprintf (buf, 64, L"%.1f MB", static_cast<double> (bytes) / (1024.0 * 1024.0));
    else if (bytes >= 1024)
        swprintf (buf, 64, L"%.0f KB", static_cast<double> (bytes) / 1024.0);
    else
        swprintf (buf, 64, L"%llu B", static_cast<unsigned long long> (bytes));
    return buf;
}

std::wstring LowerTrim (const std::wstring& s)
{
    return Text::ToLower (Text::Trim (s));
}

bool IsDigits (const std::wstring& s)
{
    if (s.empty ())
        return false;
    for (wchar_t c : s)
        if (c < L'0' || c > L'9')
            return false;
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

std::wstring QualityNote (const std::wstring& ext, int br, uint64_t size, bool requestedLossless, bool hasCookie,
                          bool& downgraded)
{
    downgraded = false;
    const std::wstring kind = QualityLabel (ext, br);
    if (requestedLossless && ext != L"flac")
    {
        downgraded = true;
        std::wstring note = L"已获取 " + kind;
        note += hasCookie ? L"（服务端未下发无损）" : L"（未设置登录态，无损需黑胶 VIP）";
        if (size > 0)
            note += L" · " + FormatSize (size);
        return note;
    }
    std::wstring note = kind;
    if (size > 0)
        note += L" · " + FormatSize (size);
    return note;
}

// Companion cache metadata written next to every cached audio file (<audio file>.meta.txt).
// A cache entry without complete metadata is never trusted: the pre-T07 untagged cache files
// therefore cannot be mistaken for a different quality tier.
struct CacheMeta
{
    bool valid = false;
    std::wstring ext;
    std::wstring quality;
    int br = 0;
    uint64_t size = 0;
    std::wstring md5;
};

std::filesystem::path MetaPathFor (const std::filesystem::path& audioPath)
{
    return std::filesystem::path (audioPath.wstring () + L".meta.txt");
}

CacheMeta ReadMeta (const std::filesystem::path& metaPath)
{
    CacheMeta meta;
    std::ifstream in (metaPath, std::ios::binary);
    if (! in)
        return meta;
    std::string line;
    int version = 0;
    bool hasVersion = false;
    bool hasExt = false;
    bool hasBr = false;
    bool hasQuality = false;
    bool hasSize = false;
    bool hasMd5 = false;
    while (std::getline (in, line))
    {
        if (! line.empty () && line.back () == '\r')
            line.pop_back ();
        const size_t eq = line.find ('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = line.substr (0, eq);
        const std::string value = line.substr (eq + 1);
        if (key == "version")
        {
            const std::wstring w = Text::ToWide (value);
            hasVersion = IsDigits (w);
            version = hasVersion ? std::atoi (value.c_str ()) : 0;
        }
        else if (key == "ext")
        {
            meta.ext = LowerTrim (Text::ToWide (value));
            hasExt = ! meta.ext.empty ();
        }
        else if (key == "quality")
        {
            meta.quality = Text::Trim (Text::ToWide (value));
            hasQuality = ! meta.quality.empty ();
        }
        else if (key == "br")
        {
            const std::wstring w = Text::Trim (Text::ToWide (value));
            hasBr = IsDigits (w);
            meta.br = hasBr ? std::atoi (value.c_str ()) : 0;
        }
        else if (key == "size")
        {
            const std::wstring w = Text::Trim (Text::ToWide (value));
            hasSize = IsDigits (w);
            meta.size = hasSize ? std::strtoull (value.c_str (), nullptr, 10) : 0;
        }
        else if (key == "md5")
        {
            meta.md5 = LowerTrim (Text::ToWide (value));
            hasMd5 = IsMd5Hex (meta.md5);
        }
    }
    meta.valid = hasVersion && version == 1 && hasExt && hasBr && hasQuality && hasSize && meta.size > 0 && hasMd5;
    return meta;
}

bool WriteMeta (const std::filesystem::path& metaPath, const CacheMeta& meta)
{
    if (! meta.valid)
        return false;
    const std::filesystem::path tmp (metaPath.wstring () + L".tmp");
    {
        std::ofstream out (tmp, std::ios::binary | std::ios::trunc);
        if (! out)
            return false;
        out << "version=1\n";
        out << "ext=" << Text::ToUtf8 (meta.ext) << "\n";
        out << "quality=" << Text::ToUtf8 (meta.quality) << "\n";
        out << "br=" << meta.br << "\n";
        out << "size=" << meta.size << "\n";
        out << "md5=" << Text::ToUtf8 (meta.md5) << "\n";
        out.flush ();
        if (! out)
        {
            out.close ();
            std::error_code ec;
            std::filesystem::remove (tmp, ec);
            return false;
        }
    }
    std::error_code ec;
    // Stale metadata must never survive a failed write (a missing sidecar is a cache miss, not a
    // false hit).
    std::filesystem::remove (metaPath, ec);
    ec.clear ();
    std::filesystem::rename (tmp, metaPath, ec);
    if (ec)
    {
        std::filesystem::remove (tmp, ec);
        return false;
    }
    return true;
}

bool WriteAudioMeta (const std::filesystem::path& audioPath, const std::wstring& ext, const std::wstring& tag, int br,
                     uint64_t size, const std::wstring& md5)
{
    CacheMeta meta;
    meta.ext = LowerTrim (ext);
    meta.quality = tag;
    meta.br = br;
    meta.size = size;
    meta.md5 = LowerTrim (md5);
    meta.valid = ! meta.ext.empty () && ! meta.quality.empty () && meta.size > 0 && IsMd5Hex (meta.md5);
    return WriteMeta (MetaPathFor (audioPath), meta);
}

// A cache entry is only trusted when the audio file is non-empty, the companion metadata is
// complete, the quality tier matches the delivered stream, the recorded size matches the real
// file (and the server-declared size when non-zero), the recorded MD5 matches the file content,
// and - when the server declares one - the server MD5 matches the recorded one.
bool CacheEntryValid (const std::filesystem::path& audioPath, const CacheMeta& meta, const std::wstring& wantTag,
                      const std::wstring& ext, const Netease::UrlInfo& url, uint64_t actualSize)
{
    if (actualSize == 0 || ! meta.valid)
        return false;
    if (meta.ext != ext || meta.quality != wantTag)
        return false;
    if (meta.size != actualSize)
        return false;
    if (url.size > 0 && static_cast<uint64_t> (url.size) != actualSize)
        return false;
    if (! LowerTrim (url.md5).empty () && LowerTrim (url.md5) != meta.md5)
        return false;
    const std::wstring actualMd5 = Http::Md5File (audioPath.wstring ());
    return ! actualMd5.empty () && actualMd5 == meta.md5;
}

// One-time safe adoption of a pre-T07 untagged FLAC cache: only when the server declares both
// size and MD5 and the legacy file matches them exactly. Untagged MP3 caches are never adopted
// (a 128k file must not masquerade as 320k); old files are otherwise left to ClearCache.
bool ClaimLegacyFlac (const std::filesystem::path& legacyPath, const std::filesystem::path& destPath,
                      const std::wstring& ext, const std::wstring& tag, const Netease::UrlInfo& url,
                      uint64_t& claimedSize)
{
    const std::wstring serverMd5 = LowerTrim (url.md5);
    if (url.size <= 0 || serverMd5.empty ())
        return false;
    std::error_code ec;
    if (! std::filesystem::is_regular_file (legacyPath, ec))
        return false;
    const uint64_t legacySize = std::filesystem::file_size (legacyPath, ec);
    if (ec || legacySize != static_cast<uint64_t> (url.size))
        return false;
    const std::wstring actualMd5 = Http::Md5File (legacyPath.wstring ());
    if (actualMd5.empty () || actualMd5 != serverMd5)
        return false;
    if (! WriteAudioMeta (destPath, ext, tag, url.br, legacySize, actualMd5))
        return false;
    std::filesystem::remove (destPath, ec); // an invalid tagged file must not block the rename
    ec.clear ();
    std::filesystem::rename (legacyPath, destPath, ec);
    if (ec)
    {
        std::error_code rmEc;
        std::filesystem::remove (MetaPathFor (destPath), rmEc);
        return false;
    }
    claimedSize = legacySize;
    return true;
}

} // namespace

int QualityToBr (const std::wstring& quality)
{
    const std::wstring q = QualityKind (quality);
    if (q == L"exhigh")
        return 320000;
    if (q == L"standard")
        return 128000;
    return 999000;
}

std::wstring QualityKind (const std::wstring& quality)
{
    const std::wstring q = Text::ToLower (Text::Trim (quality));
    if (q == L"exhigh" || q == L"standard" || q == L"lossless")
        return q;
    return L"lossless";
}

std::wstring QualityTag (const std::wstring& ext, int br)
{
    const std::wstring e = LowerTrim (ext);
    if (e == L"flac")
        return L"lossless";
    if (e == L"mp3")
    {
        if (br >= 300000)
            return L"320k";
        if (br == 128000)
            return L"128k";
        if (br > 0)
            return std::to_wstring ((br + 500) / 1000) + L"k";
        return L"mp3";
    }
    std::wstring tag = e.empty () ? std::wstring (L"audio") : e;
    if (br > 0)
        tag += L"-" + std::to_wstring ((br + 500) / 1000) + L"k";
    return tag;
}

std::wstring QualityLabel (const std::wstring& ext, int br)
{
    const std::wstring e = LowerTrim (ext);
    if (e == L"flac")
        return L"无损 FLAC";
    if (e == L"mp3")
    {
        if (br >= 300000)
            return L"320k MP3";
        if (br == 128000)
            return L"128k MP3";
        if (br > 0)
            return std::to_wstring ((br + 500) / 1000) + L"k MP3";
        return L"MP3";
    }
    return e.empty () ? std::wstring (L"音频") : (e + L" 音频");
}

Result Run (const std::wstring& shareText, const Config& config, const Callbacks& cb)
{
    Result res;
    auto fail = [&res] (const std::wstring& kind, const std::wstring& category, const std::wstring& detail,
                        const std::wstring& msg) {
        res.ok = false;
        res.errorKind = kind;
        res.errorCategory = category;
        res.errorDetail = detail;
        res.message = msg;
        return res;
    };

    if (cb.onStage)
        cb.onStage (L"parse");
    const Netease::ParseResult parsed = Netease::ParseShareText (shareText, cb.cancel);
    if (! parsed.ok)
    {
        if (Cancelled (cb) || parsed.reason == L"cancel")
            return fail (L"cancel", L"cancel", L"stage=parse", L"已取消");
        return fail (L"parse", L"parse", parsed.reason, parsed.error);
    }
    if (Cancelled (cb))
        return fail (L"cancel", L"cancel", L"stage=parse", L"已取消");

    if (cb.onStage)
        cb.onStage (L"detail");
    Netease::Track track;
    std::wstring err;
    Netease::ApiDiagnostic diag;
    if (! Netease::FetchTrack (parsed.songId, config, track, err, cb.cancel, &diag))
    {
        if (Cancelled (cb))
            return fail (L"cancel", L"cancel", L"stage=detail", L"已取消");
        return fail (L"network", diag.category.empty () ? std::wstring (L"network") : diag.category, diag.detail, err);
    }
    res.track = track;
    if (Cancelled (cb))
        return fail (L"cancel", L"cancel", L"stage=detail", L"已取消");

    if (cb.onStage)
        cb.onStage (L"url");
    const int br = QualityToBr (config.quality);
    Netease::UrlInfo urlInfo;
    diag = Netease::ApiDiagnostic ();
    if (! Netease::FetchUrl (parsed.songId, config, br, urlInfo, err, cb.cancel, &diag))
    {
        if (Cancelled (cb))
            return fail (L"cancel", L"cancel", L"stage=url", L"已取消");
        return fail (L"network", diag.category.empty () ? std::wstring (L"network") : diag.category, diag.detail, err);
    }
    res.url = urlInfo;
    if (Cancelled (cb))
        return fail (L"cancel", L"cancel", L"stage=url", L"已取消");

    const bool hasCookie = ! config.cookie.empty ();

    // Root-level business rejection (e.g. -462 risk control): surface the readable reason.
    if (urlInfo.rootCode != 200 && urlInfo.rootCode != 0)
    {
        std::wstring text = Netease::ApiErrorText (urlInfo.rootCode, urlInfo.message);
        if (text.empty ())
            text = L"无法获取音频地址（code " + std::to_wstring (urlInfo.rootCode) + L"）";
        else if (urlInfo.rootCode != -462)
            text = L"无法获取音频地址（code " + std::to_wstring (urlInfo.rootCode) + L"）：" + text;
        return fail (L"api", L"api-code", L"code=" + std::to_wstring (urlInfo.rootCode), text);
    }
    // Non-empty freeTrialInfo: the account may only play a preview clip. Never cache it, never
    // report a completed resolve and never activate the drop zone.
    if (urlInfo.freeTrial)
    {
        return fail (L"vip", L"vip-trial", L"freeTrial",
                     hasCookie ? L"当前登录态仅可播放试听片段（VIP 试听受限），需要黑胶 VIP 登录态才能获取完整曲目；请在设置中更换包含黑胶 VIP 权益的 MUSIC_U Cookie 后重试。"
                               : L"该曲目仅提供试听片段，需要黑胶 VIP 登录态才能获取完整曲目；请在设置中粘贴包含黑胶 VIP 权益的 MUSIC_U Cookie 后重试。");
    }
    if (! urlInfo.hasUrl)
    {
        if (urlInfo.code == -110)
        {
            return fail (L"vip", L"vip-110", L"code=-110",
                         hasCookie ? L"该曲目需要黑胶 VIP 权益（code -110），当前登录态无法播放；请更换有效的 MUSIC_U Cookie。"
                                   : L"该曲目需要黑胶 VIP 登录态（code -110）。请在设置中粘贴包含 MUSIC_U 的 Cookie 后重试。");
        }
        if (urlInfo.code == 200 || urlInfo.code == 0)
            return fail (L"api", L"api-empty", L"code=200", L"服务端未返回音频地址（可能无版权或已下架）");
        std::wstring text = Netease::ApiErrorText (urlInfo.code, urlInfo.message);
        if (text.empty ())
            text = L"无法获取音频地址（code " + std::to_wstring (urlInfo.code) + L"）";
        else if (urlInfo.code != -462)
            text = L"无法获取音频地址（code " + std::to_wstring (urlInfo.code) + L"）：" + text;
        return fail (L"api", L"api-code", L"code=" + std::to_wstring (urlInfo.code), text);
    }

    const std::wstring ext = ExtFromType (urlInfo);
    res.url.type = ext;
    const bool requestedLossless = QualityKind (config.quality) == L"lossless";
    const std::wstring tag = QualityTag (ext, urlInfo.br);
    res.qualityTag = tag;

    const std::wstring artists = track.ArtistsText ();
    std::wstring baseName = artists.empty () ? track.title : (artists + L" - " + track.title);
    std::wstring safeBase = Text::SanitizeFileName (baseName);
    if (safeBase.empty ())
        safeBase = L"audio";
    const std::filesystem::path songDir = Runtime::CacheDir () / std::to_wstring (parsed.songId);
    const std::filesystem::path dest = songDir / (safeBase + L" [" + tag + L"]." + ext);
    const std::filesystem::path metaPath = MetaPathFor (dest);

    res.filePath = dest.wstring ();
    res.qualityNote = QualityNote (ext, urlInfo.br, 0, requestedLossless, hasCookie, res.downgraded);

    std::error_code ec;
    const bool destExists = std::filesystem::is_regular_file (dest, ec);
    const uint64_t existingSize = destExists ? std::filesystem::file_size (dest, ec) : 0;
    if (! ec && destExists)
    {
        const CacheMeta meta = ReadMeta (metaPath);
        if (CacheEntryValid (dest, meta, tag, ext, urlInfo, existingSize))
        {
            res.ok = true;
            res.cached = true;
            res.fileSize = existingSize;
            res.qualityNote = QualityNote (ext, urlInfo.br, existingSize, requestedLossless, hasCookie, res.downgraded);
            res.message = res.downgraded ? res.qualityNote : (L"已命中缓存 · " + res.qualityNote);
            return res;
        }
    }

    if (ext == L"flac")
    {
        const std::filesystem::path legacy = songDir / (safeBase + L".flac");
        uint64_t claimedSize = 0;
        if (ClaimLegacyFlac (legacy, dest, ext, tag, urlInfo, claimedSize))
        {
            res.ok = true;
            res.cached = true;
            res.fileSize = claimedSize;
            res.qualityNote = QualityNote (ext, urlInfo.br, claimedSize, requestedLossless, hasCookie, res.downgraded);
            res.message = res.downgraded ? res.qualityNote : (L"已命中缓存 · " + res.qualityNote);
            return res;
        }
    }

    if (cb.onStage)
        cb.onStage (L"download");
    const std::wstring headers = L"User-Agent: " + Http::UserAgent () + L"\r\nAccept: */*\r\nReferer: https://music.163.com/\r\n";
    const uint64_t expectedSize = urlInfo.size > 0 ? static_cast<uint64_t> (urlInfo.size) : 0;
    const Http::DownloadResult dl = Http::Download (urlInfo.url, headers, dest.wstring (), urlInfo.md5, cb.onProgress,
                                                    cb.cancel, expectedSize);
    if (dl.cancelled || Cancelled (cb))
        return fail (L"cancel", L"cancel", L"stage=download", L"已取消");
    if (! dl.ok)
    {
        return fail (L"download", dl.errorCategory.empty () ? std::wstring (L"download") : dl.errorCategory,
                     dl.errorDetail, dl.error.empty () ? std::wstring (L"下载失败") : dl.error);
    }
    if (! WriteAudioMeta (dest, ext, tag, urlInfo.br, dl.bytes, dl.md5))
    {
        // Audio without trusted metadata must not linger as a cache entry.
        std::error_code rmEc;
        std::filesystem::remove (dest, rmEc);
        return fail (L"download", L"io", L"meta-write", L"写入缓存元数据失败，请检查磁盘空间或权限后重试");
    }

    res.ok = true;
    res.fileSize = dl.bytes;
    res.qualityNote = QualityNote (ext, urlInfo.br, dl.bytes, requestedLossless, hasCookie, res.downgraded);
    res.message = res.downgraded ? res.qualityNote : (L"已下载 · " + res.qualityNote);
    return res;
}

} // namespace Netmusic::Fetch
