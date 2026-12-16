#include "text.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cwctype>

namespace Netmusic::Text {

std::wstring ToWide (const std::string& utf8)
{
    if (utf8.empty ())
        return {};
    const int n = MultiByteToWideChar (CP_UTF8, 0, utf8.data (), static_cast<int> (utf8.size ()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring out (static_cast<size_t> (n), L'\0');
    MultiByteToWideChar (CP_UTF8, 0, utf8.data (), static_cast<int> (utf8.size ()), out.data (), n);
    return out;
}

std::string ToUtf8 (const std::wstring& wide)
{
    if (wide.empty ())
        return {};
    const int n = WideCharToMultiByte (CP_UTF8, 0, wide.data (), static_cast<int> (wide.size ()), nullptr, 0,
                                       nullptr, nullptr);
    if (n <= 0)
        return {};
    std::string out (static_cast<size_t> (n), '\0');
    WideCharToMultiByte (CP_UTF8, 0, wide.data (), static_cast<int> (wide.size ()), out.data (), n, nullptr,
                         nullptr);
    return out;
}

std::wstring Trim (const std::wstring& s)
{
    size_t begin = 0;
    size_t end = s.size ();
    auto isSpace = [] (wchar_t c) {
        return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x3000 || c == 0xFEFF || c == 0x00A0;
    };
    while (begin < end && isSpace (s[begin]))
        ++begin;
    while (end > begin && isSpace (s[end - 1]))
        --end;
    return s.substr (begin, end - begin);
}

std::wstring SanitizeFileName (const std::wstring& name, size_t maxChars)
{
    std::wstring out;
    out.reserve (name.size ());
    for (const wchar_t c : name)
    {
        if (c < 0x20 || c == 0x7F)
            continue;
        switch (c)
        {
            case L'<':
            case L'>':
            case L':':
            case L'"':
            case L'/':
            case L'\\':
            case L'|':
            case L'?':
            case L'*':
                out.push_back (L'_');
                break;
            default:
                out.push_back (c);
        }
    }
    // Windows strips trailing dots/spaces from file names.
    while (! out.empty () && (out.back () == L'.' || out.back () == L' '))
        out.pop_back ();
    // Collapse repeated spaces produced by missing metadata.
    while (! out.empty () && out.front () == L' ')
        out.erase (out.begin ());
    if (out.size () > maxChars)
        out.resize (maxChars);
    while (! out.empty () && (out.back () == L'.' || out.back () == L' '))
        out.pop_back ();
    if (out.empty ())
        out = L"audio";
    return out;
}

std::wstring NormalizeCookie (const std::wstring& input)
{
    std::wstring s = Trim (input);
    if (s.empty ())
        return {};
    // Strip an optional "Cookie:" header prefix pasted from dev tools.
    if (s.size () > 7)
    {
        std::wstring head = ToLower (s.substr (0, 7));
        if (head == L"cookie:")
            s = Trim (s.substr (7));
    }
    // Reject line breaks copied along with the cookie.
    for (auto& c : s)
        if (c == L'\r' || c == L'\n')
            c = L' ';
    s = Trim (s);
    if (s.empty ())
        return {};
    if (s.find (L'=') != std::wstring::npos)
        return s;
    // A bare token value: treat as MUSIC_U.
    return L"MUSIC_U=" + s;
}

std::wstring ToLower (std::wstring s)
{
    for (auto& c : s)
        if (c >= L'A' && c <= L'Z')
            c = static_cast<wchar_t> (c - L'A' + L'a');
    return s;
}

} // namespace Netmusic::Text
