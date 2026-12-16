#include "weapi.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>

#include <cstring>
#include <vector>

namespace Netmusic::Weapi {

namespace {

// Netease weapi constants (see 1.js _ENCRYPT()).
constexpr const char* kModulusHex =
    "00e0b509f6259df8642dbc35662901477df22677ec152b5ff68ace615bb7b725152b3ab17a87"
    "6aea8a5aa76d2e417629ec4ee341f56135fccf695280104e0312ecbda92557c93870114af6c9"
    "d05c4f7f0c3685b7a46bee255932575cce10b424d813cfe4875d3e82047b97ddef52741d546"
    "b8e289dc6935b3ece0462db0a22b8e7";
constexpr const char* kNonce = "0CoJUm6Qyw8W8jud";
constexpr uint32_t kPubKeyExp = 65537; // 0x010001
constexpr size_t kModulusBytes = 128;  // 1024-bit RSA

//--- small fixed-size bignum (little-endian 32-bit limbs) -------------------
constexpr int kLimbs = 68; // 2176 bits: enough for 1024x1024 -> 2048 bit products
constexpr int kBits = kLimbs * 32;

struct Big
{
    uint32_t d[kLimbs];
};

void Zero (Big& a)
{
    std::memset (a.d, 0, sizeof a.d);
}

void FromBytesBE (Big& a, const uint8_t* p, size_t len)
{
    Zero (a);
    const size_t maxBytes = static_cast<size_t> (kBits / 8);
    if (len > maxBytes)
    {
        p += (len - maxBytes);
        len = maxBytes;
    }
    for (size_t i = 0; i < len; ++i)
    {
        const uint32_t byte = p[len - 1 - i];
        a.d[i / 4] |= byte << (8 * (i % 4));
    }
}

int Cmp (const Big& a, const Big& b)
{
    for (int i = kLimbs - 1; i >= 0; --i)
        if (a.d[i] != b.d[i])
            return a.d[i] < b.d[i] ? -1 : 1;
    return 0;
}

void SubInPlace (Big& a, const Big& b)
{
    uint64_t borrow = 0;
    for (int i = 0; i < kLimbs; ++i)
    {
        const uint64_t av = a.d[i];
        const uint64_t bv = static_cast<uint64_t> (b.d[i]) + borrow;
        if (av >= bv)
        {
            a.d[i] = static_cast<uint32_t> (av - bv);
            borrow = 0;
        }
        else
        {
            a.d[i] = static_cast<uint32_t> (av + (1ull << 32) - bv);
            borrow = 1;
        }
    }
}

void Shl1 (Big& a)
{
    uint32_t carry = 0;
    for (int i = 0; i < kLimbs; ++i)
    {
        const uint32_t next = a.d[i] >> 31;
        a.d[i] = (a.d[i] << 1) | carry;
        carry = next;
    }
}

bool GetBit (const Big& a, int bit)
{
    return ((a.d[bit / 32] >> (bit % 32)) & 1u) != 0;
}

void Mul (const Big& a, const Big& b, Big& r)
{
    Zero (r);
    for (int i = 0; i < kLimbs; ++i)
    {
        if (a.d[i] == 0)
            continue;
        uint64_t carry = 0;
        for (int j = 0; j + i < kLimbs; ++j)
        {
            const uint64_t cur =
                static_cast<uint64_t> (r.d[i + j]) + static_cast<uint64_t> (a.d[i]) * b.d[j] + carry;
            r.d[i + j] = static_cast<uint32_t> (cur);
            carry = cur >> 32;
        }
    }
}

void Mod (const Big& a, const Big& m, Big& r)
{
    Zero (r);
    for (int bit = kBits - 1; bit >= 0; --bit)
    {
        Shl1 (r);
        if (GetBit (a, bit))
            r.d[0] |= 1u;
        if (Cmp (r, m) >= 0)
            SubInPlace (r, m);
    }
}

void ModPow (const Big& base, uint32_t exp, const Big& m, Big& out)
{
    Big b;
    Mod (base, m, b);
    Big r;
    Zero (r);
    r.d[0] = 1;
    uint32_t e = exp;
    while (e != 0)
    {
        if (e & 1u)
        {
            Big t;
            Mul (r, b, t);
            Mod (t, m, r);
        }
        e >>= 1;
        if (e != 0)
        {
            Big t;
            Mul (b, b, t);
            Mod (t, m, b);
        }
    }
    out = r;
}

void FromHexBE (const char* hex, Big& a)
{
    Zero (a);
    const size_t len = std::strlen (hex);
    const size_t maxNibbles = static_cast<size_t> (kBits / 4);
    const char* p = len > maxNibbles ? hex + (len - maxNibbles) : hex;
    const size_t n = len > maxNibbles ? maxNibbles : len;
    for (size_t i = 0; i < n; ++i)
    {
        const char c = p[n - 1 - i];
        int v = -1;
        if (c >= '0' && c <= '9')
            v = c - '0';
        else if (c >= 'a' && c <= 'f')
            v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')
            v = c - 'A' + 10;
        if (v < 0)
            continue;
        const int bitPos = static_cast<int> (i) * 4;
        a.d[bitPos / 32] |= static_cast<uint32_t> (v) << (bitPos % 32);
    }
}
//--- AES-128-CBC -----------------------------------------------------------
bool AesCbcEncrypt (const uint8_t* key, const uint8_t* iv, const uint8_t* data, size_t len, std::string& out)
{
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;
    bool ok = false;
    do
    {
        if (BCryptOpenAlgorithmProvider (&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0)
            break;
        if (BCryptSetProperty (hAlg, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR> (const_cast<wchar_t*> (BCRYPT_CHAIN_MODE_CBC)),
                               sizeof (BCRYPT_CHAIN_MODE_CBC), 0) < 0)
            break;
        if (BCryptGenerateSymmetricKey (hAlg, &hKey, nullptr, 0, const_cast<PUCHAR> (key), 16, 0) < 0)
            break;

        uint8_t ivCopy[16];
        std::memcpy (ivCopy, iv, 16);
        ULONG outLen = 0;
        if (BCryptEncrypt (hKey, const_cast<PUCHAR> (data), static_cast<ULONG> (len), nullptr, ivCopy, 16, nullptr,
                           0, &outLen, BCRYPT_BLOCK_PADDING) < 0)
            break;
        out.assign (outLen, '\0');
        std::memcpy (ivCopy, iv, 16);
        ULONG written = 0;
        if (BCryptEncrypt (hKey, const_cast<PUCHAR> (data), static_cast<ULONG> (len), nullptr, ivCopy, 16,
                           reinterpret_cast<PUCHAR> (out.data ()), outLen, &written, BCRYPT_BLOCK_PADDING) < 0)
            break;
        out.resize (written);
        ok = true;
    } while (false);

    if (hKey)
        BCryptDestroyKey (hKey);
    if (hAlg)
        BCryptCloseAlgorithmProvider (hAlg, 0);
    return ok;
}

std::string Base64 (const std::string& bytes)
{
    DWORD chars = 0;
    if (! CryptBinaryToStringA (reinterpret_cast<const BYTE*> (bytes.data ()), static_cast<DWORD> (bytes.size ()),
                                CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &chars))
        return {};
    std::string out (chars, '\0');
    if (! CryptBinaryToStringA (reinterpret_cast<const BYTE*> (bytes.data ()), static_cast<DWORD> (bytes.size ()),
                                CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, out.data (), &chars))
        return {};
    out.resize (chars);
    while (! out.empty () && out.back () == '\0')
        out.pop_back ();
    return out;
}

std::string RandomSecret ()
{
    uint8_t buf[8] = {};
    if (BCryptGenRandom (nullptr, buf, sizeof buf, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
    {
        // Extremely unlikely fallback; still 16 hex chars.
        for (size_t i = 0; i < sizeof buf; ++i)
            buf[i] = static_cast<uint8_t> (GetTickCount () >> (i * 3));
    }
    static const char* hexDigits = "0123456789abcdef";
    std::string out;
    out.reserve (16);
    for (const uint8_t b : buf)
    {
        out.push_back (hexDigits[(b >> 4) & 0xF]);
        out.push_back (hexDigits[b & 0xF]);
    }
    return out;
}

} // namespace

std::string AesCbcBase64 (const std::string& plainUtf8, const std::string& key16)
{
    if (key16.size () != 16)
        return {};
    static const uint8_t kIv[16] = {'0', '1', '0', '2', '0', '3', '0', '4', '0', '5', '0', '6', '0', '7', '0', '8'};
    std::string encrypted;
    if (! AesCbcEncrypt (reinterpret_cast<const uint8_t*> (key16.data ()), kIv,
                         reinterpret_cast<const uint8_t*> (plainUtf8.data ()), plainUtf8.size (), encrypted))
        return {};
    return Base64 (encrypted);
}

std::string RsaEncryptSecret (const std::string& secret)
{
    Big m;
    FromHexBE (kModulusHex, m);

    // jsbn's encryptedString pads the char codes at the high end and then reverses,
    // so the plaintext integer is the secret bytes in reverse order.
    std::string rev (secret.rbegin (), secret.rend ());
    Big base;
    FromBytesBE (base, reinterpret_cast<const uint8_t*> (rev.data ()), rev.size ());

    Big out;
    ModPow (base, kPubKeyExp, m, out);

    std::string hex (256, '0');
    const char* digits = "0123456789abcdef";
    for (int i = 0; i < 256; ++i)
    {
        const int nib = 255 - i;
        const int bitPos = nib * 4;
        const uint32_t v = (out.d[bitPos / 32] >> (bitPos % 32)) & 0xFu;
        hex[static_cast<size_t> (i)] = digits[v];
    }
    return hex;
}

std::string EncodeURIComponent (const std::string& s)
{
    static const char* hexDigits = "0123456789ABCDEF";
    std::string out;
    out.reserve (s.size () * 2);
    for (const unsigned char c : s)
    {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                                c == '-' || c == '_' || c == '.' || c == '!' || c == '~' || c == '*' || c == '\'' ||
                                c == '(' || c == ')';
        if (unreserved)
        {
            out.push_back (static_cast<char> (c));
        }
        else
        {
            out.push_back ('%');
            out.push_back (hexDigits[c >> 4]);
            out.push_back (hexDigits[c & 0xF]);
        }
    }
    return out;
}

std::string EncryptRequest (const std::string& jsonBodyUtf8)
{
    const std::string secret = RandomSecret ();
    const std::string inner = AesCbcBase64 (jsonBodyUtf8, kNonce);
    const std::string params = AesCbcBase64 (inner, secret);
    const std::string encSecKey = RsaEncryptSecret (secret);
    return "params=" + EncodeURIComponent (params) + "&encSecKey=" + EncodeURIComponent (encSecKey);
}

} // namespace Netmusic::Weapi
