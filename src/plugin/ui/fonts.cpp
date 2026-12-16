#include "fonts.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>

namespace Netmusic::Fonts {

namespace {

int CALLBACK EnumFontProc (const LOGFONTW* lf, const TEXTMETRICW* /*tm*/, DWORD /*fontType*/, LPARAM lParam)
{
    auto* names = reinterpret_cast<std::vector<std::wstring>*> (lParam);
    if (! lf || ! names)
        return 1;
    const wchar_t* face = lf->lfFaceName;
    if (! face || ! face[0] || face[0] == L'@') // '@' = vertical CJK variants
        return 1;
    names->emplace_back (face);
    return 1;
}

} // namespace

std::vector<std::wstring> List ()
{
    std::vector<std::wstring> names;
    HDC dc = CreateCompatibleDC (nullptr);
    if (! dc)
        return names;
    LOGFONTW lf {};
    lf.lfCharSet = DEFAULT_CHARSET;
    EnumFontFamiliesExW (dc, &lf, &EnumFontProc, reinterpret_cast<LPARAM> (&names), 0);
    DeleteDC (dc);

    std::sort (names.begin (), names.end ());
    names.erase (std::unique (names.begin (), names.end ()), names.end ());
    return names;
}

} // namespace Netmusic::Fonts
