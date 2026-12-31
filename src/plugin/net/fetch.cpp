#include "fetch.h"
#include "http.h"
#include "text.h"

#include <filesystem>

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

std::wstring QualityNote (const std::wstring& ext, int br, uint64_t size, bool requestedLossless, bool hasCookie,
                          bool& downgraded)
{
    downgraded = false;
    std::wstring kind;
    if (ext == L"flac")
        kind = L"无损 FLAC";
    else if (ext == L"mp3")
        kind = br >= 100000 ? L"320k MP3" : L"MP3";
    else
        kind = ext.empty () ? L"音频" : (Text::ToLower (ext) + L" 音频");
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

Result Run (const std::wstring& shareText, const Config& config, const Callbacks& cb)
{
    Result res;
    auto fail = [&res] (const wchar_t* kind, const std::wstring& msg) {
        res.ok = false;
        res.errorKind = kind;
        res.message = msg;
        return res;
    };

    if (cb.onStage)
        cb.onStage (L"parse");
    const Netease::ParseResult parsed = Netease::ParseShareText (shareText, cb.cancel);
    if (! parsed.ok)
        return Cancelled (cb) ? fail (L"cancel", L"已取消") : fail (L"parse", parsed.error);
    if (Cancelled (cb))
        return fail (L"cancel", L"已取消");

    if (cb.onStage)
        cb.onStage (L"detail");
    Netease::Track track;
    std::wstring err;
    if (! Netease::FetchTrack (parsed.songId, config, track, err, cb.cancel))
        return Cancelled (cb) ? fail (L"cancel", L"已取消") : fail (L"network", err);
    res.track = track;
    if (Cancelled (cb))
        return fail (L"cancel", L"已取消");

    if (cb.onStage)
        cb.onStage (L"url");
    const int br = QualityToBr (config.quality);
    Netease::UrlInfo urlInfo;
    if (! Netease::FetchUrl (parsed.songId, config, br, urlInfo, err, cb.cancel))
        return Cancelled (cb) ? fail (L"cancel", L"已取消") : fail (L"network", err);
    res.url = urlInfo;
    if (! urlInfo.hasUrl)
    {
        const bool hasCookie = ! config.cookie.empty ();
        if (urlInfo.code == -110)
        {
            return fail (L"vip", hasCookie ? L"该曲目需要黑胶 VIP 权益（code -110），当前登录态无法播放；请更换有效的 MUSIC_U Cookie。"
                                           : L"该曲目需要黑胶 VIP 登录态（code -110）。请在设置中粘贴包含 MUSIC_U 的 Cookie 后重试。");
        }
        if (urlInfo.code == 200 || urlInfo.code == 0)
            return fail (L"api", L"服务端未返回音频地址（可能无版权或已下架）");
        return fail (L"api", L"无法获取音频地址（code " + std::to_wstring (urlInfo.code) + L"）");
    }
    if (Cancelled (cb))
        return fail (L"cancel", L"已取消");

    const std::wstring ext = ExtFromType (urlInfo);
    res.url.type = ext;
    const bool requestedLossless = QualityKind (config.quality) == L"lossless";
    const bool hasCookie = ! config.cookie.empty ();

    const std::wstring artists = track.ArtistsText ();
    std::wstring baseName = artists.empty () ? track.title : (artists + L" - " + track.title);
    const std::wstring fileName = Text::SanitizeFileName (baseName) + L"." + ext;
    const std::filesystem::path dest =
        Runtime::CacheDir () / std::to_wstring (parsed.songId) / std::filesystem::path (fileName);

    res.filePath = dest.wstring ();
    res.qualityNote = QualityNote (ext, urlInfo.br, 0, requestedLossless, hasCookie, res.downgraded);

    std::error_code ec;
    const uint64_t existingSize = std::filesystem::exists (dest, ec) ? std::filesystem::file_size (dest, ec) : 0;
    if (existingSize > 0)
    {
        res.ok = true;
        res.cached = true;
        res.fileSize = existingSize;
        res.qualityNote = QualityNote (ext, urlInfo.br, existingSize, requestedLossless, hasCookie, res.downgraded);
        res.message = res.downgraded ? res.qualityNote : (L"已命中缓存 · " + res.qualityNote);
        return res;
    }

    if (cb.onStage)
        cb.onStage (L"download");
    const std::wstring headers = L"User-Agent: " + Http::UserAgent () + L"\r\nAccept: */*\r\nReferer: https://music.163.com/\r\n";
    const Http::DownloadResult dl = Http::Download (urlInfo.url, headers, dest.wstring (), urlInfo.md5, cb.onProgress,
                                                    cb.cancel);
    if (dl.cancelled || Cancelled (cb))
        return fail (L"cancel", L"已取消");
    if (! dl.ok)
        return fail (L"download", dl.error.empty () ? L"下载失败" : dl.error);

    res.ok = true;
    res.fileSize = dl.bytes;
    res.qualityNote = QualityNote (ext, urlInfo.br, dl.bytes, requestedLossless, hasCookie, res.downgraded);
    res.message = res.downgraded ? res.qualityNote : (L"已下载 · " + res.qualityNote);
    return res;
}

} // namespace Netmusic::Fetch
