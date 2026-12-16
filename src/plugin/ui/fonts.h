// Font family enumeration for the in-plugin font selector.
#pragma once

#include <string>
#include <vector>

namespace Netmusic::Fonts {

// Sorted, de-duplicated list of installed font family names (EnumFontFamiliesExW).
std::vector<std::wstring> List ();

} // namespace Netmusic::Fonts
