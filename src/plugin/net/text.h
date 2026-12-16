// Text helpers: UTF-8 <-> UTF-16 conversion, file name sanitising, cookie normalising.
#pragma once

#include <string>

namespace Netmusic::Text {

std::wstring ToWide (const std::string& utf8);
std::string ToUtf8 (const std::wstring& wide);

std::wstring Trim (const std::wstring& s);

// Makes a string safe to use as a Windows file name component (no path separators,
// no reserved characters, trimmed trailing dots/spaces, length capped).
std::wstring SanitizeFileName (const std::wstring& name, size_t maxChars = 120);

// Normalises user-pasted cookie text: accepts a full "MUSIC_U=...; __csrf=..." cookie
// string, a single "MUSIC_U=..." pair, or a bare token value. Returns the cookie without
// the leading "os=pc" marker (that is added by the request builder).
std::wstring NormalizeCookie (const std::wstring& input);

// Lowercase ASCII copy.
std::wstring ToLower (std::wstring s);

} // namespace Netmusic::Text
