// Netease Cloud Music WEAPI request encryption (AES-128-CBC twice + raw RSA modpow).
#pragma once

#include <string>

namespace Netmusic::Weapi {

// Builds the x-www-form-urlencoded body "params=...&encSecKey=..." for a JSON payload.
std::string EncryptRequest (const std::string& jsonBodyUtf8);

// Exposed for tests: AES-128-CBC (PKCS#7) -> base64 with key = 16 ASCII bytes.
std::string AesCbcBase64 (const std::string& plainUtf8, const std::string& key16);

// Exposed for tests: raw RSA (no padding) over the reversed 16-char secret, hex, 256 chars.
std::string RsaEncryptSecret (const std::string& secret);

// URL-encode like JavaScript encodeURIComponent.
std::string EncodeURIComponent (const std::string& s);

} // namespace Netmusic::Weapi
