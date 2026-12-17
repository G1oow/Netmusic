#include "qrcode.h"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace Netmusic::QrCode {

namespace {

struct BlockGroup
{
    int count;
    int dataCodewords;
};

struct VersionSpec
{
    int version;
    int eccPerBlock;
    int groupCount;
    BlockGroup groups[2];
};

// Error-correction level M. Data codewords = byte capacity + 2 (4-bit mode + 8-bit length).
constexpr VersionSpec kVersions[] = {
    {5, 24, 1, {{2, 43}, {0, 0}}},
    {6, 16, 1, {{4, 27}, {0, 0}}},
    {7, 18, 1, {{4, 31}, {0, 0}}},
    {8, 22, 2, {{2, 38}, {2, 39}}},
};
constexpr int kEccFormatBitsM = 0; // Format-info indicator for ECC level M
constexpr int kMaxPayload = 152;   // Version 8-M byte capacity

int TotalCodewords (const VersionSpec& spec)
{
    int n = 0;
    for (int i = 0; i < spec.groupCount; ++i)
        n += spec.groups[i].count * (spec.groups[i].dataCodewords + spec.eccPerBlock);
    return n;
}

int DataCodewords (const VersionSpec& spec)
{
    int n = 0;
    for (int i = 0; i < spec.groupCount; ++i)
        n += spec.groups[i].count * spec.groups[i].dataCodewords;
    return n;
}

// GF(256) multiply modulo the QR primitive polynomial x^8 + x^4 + x^3 + x^2 + 1 (0x11D).
int GfMul (int x, int y)
{
    int z = 0;
    for (int i = 7; i >= 0; --i)
    {
        z = (z << 1) ^ ((z >> 7) * 0x11D);
        z ^= ((y >> i) & 1) * x;
    }
    return z & 0xFF;
}

// Reed-Solomon generator polynomial coefficients for `degree` ECC codewords.
std::vector<int> ReedSolomonDivisor (int degree)
{
    std::vector<int> result (static_cast<size_t> (degree), 0);
    result.back () = 1;
    int root = 1;
    for (int i = 0; i < degree; ++i)
    {
        for (int j = 0; j < degree; ++j)
        {
            result[static_cast<size_t> (j)] = GfMul (result[static_cast<size_t> (j)], root);
            if (j + 1 < degree)
                result[static_cast<size_t> (j)] ^= result[static_cast<size_t> (j + 1)];
        }
        root = GfMul (root, 0x02);
    }
    return result;
}

std::vector<int> ReedSolomonRemainder (const std::vector<int>& divisor, const std::vector<int>& data)
{
    const size_t degree = divisor.size ();
    std::vector<int> result (degree, 0);
    for (const int b : data)
    {
        const int factor = b ^ result[0];
        result.erase (result.begin ());
        result.push_back (0);
        for (size_t i = 0; i < degree; ++i)
            result[i] ^= GfMul (divisor[i], factor);
    }
    return result;
}

} // namespace

bool Encode (const std::string& utf8, Matrix& out)
{
    out = Matrix ();
    if (utf8.size () > static_cast<size_t> (kMaxPayload))
        return false;

    const VersionSpec* spec = nullptr;
    for (const VersionSpec& candidate : kVersions)
    {
        if (static_cast<int> (utf8.size ()) + 2 <= DataCodewords (candidate))
        {
            spec = &candidate;
            break;
        }
    }
    if (! spec)
        return false;

    const int version = spec->version;
    const int size = 17 + version * 4;
    const int dataCapacity = DataCodewords (*spec);
    const int totalCodewords = TotalCodewords (*spec);

    // --- Data segment: mode 0100, 8-bit length (versions 1-9), payload bytes, terminator, padding.
    std::vector<uint8_t> bits;
    bits.reserve (static_cast<size_t> (dataCapacity) * 8);
    auto appendBits = [&bits] (uint32_t value, int len) {
        for (int i = len - 1; i >= 0; --i)
            bits.push_back (static_cast<uint8_t> ((value >> i) & 1u));
    };
    appendBits (0x4, 4);
    appendBits (static_cast<uint32_t> (utf8.size ()), 8);
    for (const unsigned char c : utf8)
        appendBits (c, 8);
    const size_t capacityBits = static_cast<size_t> (dataCapacity) * 8;
    const size_t terminator = std::min<size_t> (4, capacityBits - bits.size ());
    for (size_t i = 0; i < terminator; ++i)
        bits.push_back (0);
    while (bits.size () % 8 != 0)
        bits.push_back (0);
    std::vector<int> data;
    data.reserve (static_cast<size_t> (dataCapacity));
    for (size_t i = 0; i < bits.size (); i += 8)
    {
        int v = 0;
        for (int j = 0; j < 8; ++j)
            v = (v << 1) | bits[i + static_cast<size_t> (j)];
        data.push_back (v);
    }
    for (int pad = 0xEC; static_cast<int> (data.size ()) < dataCapacity; pad ^= 0xEC ^ 0x11)
        data.push_back (pad);

    // --- Split into blocks, append ECC, interleave data then ECC codewords.
    std::vector<std::vector<int>> dataBlocks;
    std::vector<std::vector<int>> eccBlocks;
    {
        const std::vector<int> divisor = ReedSolomonDivisor (spec->eccPerBlock);
        size_t offset = 0;
        for (int g = 0; g < spec->groupCount; ++g)
        {
            for (int b = 0; b < spec->groups[g].count; ++b)
            {
                const int n = spec->groups[g].dataCodewords;
                std::vector<int> block (static_cast<size_t> (n), 0);
                for (int i = 0; i < n; ++i)
                    block[static_cast<size_t> (i)] = data[offset + static_cast<size_t> (i)];
                offset += static_cast<size_t> (n);
                dataBlocks.push_back (block);
                eccBlocks.push_back (ReedSolomonRemainder (divisor, block));
            }
        }
    }
    std::vector<uint8_t> codewords;
    codewords.reserve (static_cast<size_t> (totalCodewords));
    size_t maxData = 0;
    for (const auto& b : dataBlocks)
        maxData = std::max (maxData, b.size ());
    for (size_t i = 0; i < maxData; ++i)
        for (const auto& b : dataBlocks)
            if (i < b.size ())
                codewords.push_back (static_cast<uint8_t> (b[i]));
    for (size_t i = 0; i < static_cast<size_t> (spec->eccPerBlock); ++i)
        for (const auto& b : eccBlocks)
            codewords.push_back (static_cast<uint8_t> (b[i]));
    if (static_cast<int> (codewords.size ()) != totalCodewords)
        return false;

    // --- Function patterns.
    std::vector<uint8_t> modules (static_cast<size_t> (size) * size, 0);
    std::vector<uint8_t> function (static_cast<size_t> (size) * size, 0);
    auto setModule = [&] (int x, int y, bool dark) {
        modules[static_cast<size_t> (y) * size + x] = dark ? 1 : 0;
    };
    auto setFunction = [&] (int x, int y, bool dark) {
        if (x < 0 || y < 0 || x >= size || y >= size)
            return;
        setModule (x, y, dark);
        function[static_cast<size_t> (y) * size + x] = 1;
    };

    for (int i = 0; i < size; ++i)
    {
        setFunction (6, i, i % 2 == 0); // vertical timing
        setFunction (i, 6, i % 2 == 0); // horizontal timing
    }
    const int finderCenters[3][2] = {{3, 3}, {size - 4, 3}, {3, size - 4}};
    for (const auto& fc : finderCenters)
    {
        for (int dy = -4; dy <= 4; ++dy)
        {
            for (int dx = -4; dx <= 4; ++dx)
            {
                const int dist = std::max (std::abs (dx), std::abs (dy));
                setFunction (fc[0] + dx, fc[1] + dy, dist != 2 && dist != 4);
            }
        }
    }
    static const int kAlign5[] = {6, 30};
    static const int kAlign6[] = {6, 34};
    static const int kAlign7[] = {6, 22, 38};
    static const int kAlign8[] = {6, 24, 42};
    const int* alignCenters = kAlign8;
    int alignCount = 3;
    if (version == 5)
    {
        alignCenters = kAlign5;
        alignCount = 2;
    }
    else if (version == 6)
    {
        alignCenters = kAlign6;
        alignCount = 2;
    }
    else if (version == 7)
    {
        alignCenters = kAlign7;
    }
    for (int i = 0; i < alignCount; ++i)
    {
        for (int j = 0; j < alignCount; ++j)
        {
            if ((i == 0 && j == 0) || (i == 0 && j == alignCount - 1) || (i == alignCount - 1 && j == 0))
                continue; // finder corners
            const int cx = alignCenters[i];
            const int cy = alignCenters[j];
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx)
                    setFunction (cx + dx, cy + dy, std::max (std::abs (dx), std::abs (dy)) != 1);
        }
    }

    // Format information (15-bit BCH, XOR 0x5412) + dark module.
    auto drawFormat = [&] (int mask) {
        const int dataBits = (kEccFormatBitsM << 3) | mask;
        int rem = dataBits;
        for (int i = 0; i < 10; ++i)
            rem = (rem << 1) ^ ((rem >> 9) * 0x537);
        const int fmtBits = (dataBits << 10 | rem) ^ 0x5412;
        auto getBit = [fmtBits] (int i) { return ((fmtBits >> i) & 1) != 0; };
        for (int i = 0; i <= 5; ++i)
            setFunction (8, i, getBit (i));
        setFunction (8, 7, getBit (6));
        setFunction (8, 8, getBit (7));
        setFunction (7, 8, getBit (8));
        for (int i = 9; i < 15; ++i)
            setFunction (14 - i, 8, getBit (i));
        for (int i = 0; i < 8; ++i)
            setFunction (size - 1 - i, 8, getBit (i));
        for (int i = 8; i < 15; ++i)
            setFunction (8, size - 15 + i, getBit (i));
        setFunction (8, size - 8, true);
    };
    drawFormat (0);
    // Version information (versions >= 7): 18-bit BCH, two copies.
    if (version >= 7)
    {
        int rem = version;
        for (int i = 0; i < 12; ++i)
            rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
        const int verBits = version << 12 | rem;
        for (int i = 0; i < 18; ++i)
        {
            const bool dark = ((verBits >> i) & 1) != 0;
            const int a = size - 11 + i % 3;
            const int b = i / 3;
            setFunction (b, a, dark);
            setFunction (a, b, dark);
        }
    }

    // --- Data placement: two-column zigzag from right to left, skipping the timing column.
    {
        size_t bitIndex = 0;
        const size_t totalBits = codewords.size () * 8;
        for (int right = size - 1; right >= 1; right -= 2)
        {
            if (right == 6)
                right = 5;
            for (int vert = 0; vert < size; ++vert)
            {
                for (int j = 0; j < 2; ++j)
                {
                    const int x = right - j;
                    const bool upward = ((right + 1) & 2) == 0;
                    const int y = upward ? size - 1 - vert : vert;
                    if (function[static_cast<size_t> (y) * size + x] != 0)
                        continue;
                    bool dark = false;
                    if (bitIndex < totalBits)
                    {
                        dark = ((codewords[bitIndex >> 3] >> (7 - (bitIndex & 7))) & 1) != 0;
                        ++bitIndex;
                    }
                    setModule (x, y, dark);
                }
            }
        }
    }

    // --- Mask selection using the four penalty rules (N1..N4).
    auto maskApplies = [] (int mask, int x, int y) {
        switch (mask)
        {
        case 0: return (x + y) % 2 == 0;
        case 1: return y % 2 == 0;
        case 2: return x % 3 == 0;
        case 3: return (x + y) % 3 == 0;
        case 4: return (x / 3 + y / 2) % 2 == 0;
        case 5: return (x * y) % 2 + (x * y) % 3 == 0;
        case 6: return ((x * y) % 2 + (x * y) % 3) % 2 == 0;
        default: return ((x + y) % 2 + (x * y) % 3) % 2 == 0;
        }
    };
    auto applyMask = [&] (int mask) {
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
                if (function[static_cast<size_t> (y) * size + x] == 0 && maskApplies (mask, x, y))
                    modules[static_cast<size_t> (y) * size + x] ^= 1;
    };
    auto penalty = [&] () {
        constexpr int kN1 = 3, kN2 = 3, kN3 = 40, kN4 = 10;
        int result = 0;
        std::vector<uint8_t> line (static_cast<size_t> (size), 0);
        auto scoreLine = [&] () {
            bool runColor = false;
            int runLen = 0;
            std::array<int, 7> hist {};
            auto addHistory = [&] (int len) {
                if (hist[0] == 0)
                    len += size; // light border before the first run
                for (int i = 6; i >= 1; --i)
                    hist[static_cast<size_t> (i)] = hist[static_cast<size_t> (i - 1)];
                hist[0] = len;
            };
            auto countPatterns = [&] () {
                const int n = hist[1];
                const bool core = n > 0 && hist[2] == n && hist[3] == n * 3 && hist[4] == n && hist[5] == n;
                return (core && hist[0] >= n * 4 && hist[6] >= n ? 1 : 0) +
                       (core && hist[6] >= n * 4 && hist[0] >= n ? 1 : 0);
            };
            for (int i = 0; i < size; ++i)
            {
                const bool dark = line[static_cast<size_t> (i)] != 0;
                if (dark == runColor)
                {
                    ++runLen;
                    if (runLen == 5)
                        result += kN1;
                    else if (runLen > 5)
                        ++result;
                }
                else
                {
                    addHistory (runLen);
                    if (! runColor)
                        result += countPatterns () * kN3;
                    runColor = dark;
                    runLen = 1;
                }
            }
            if (runColor)
            {
                addHistory (runLen);
                runLen = 0;
            }
            runLen += size; // light border after the final run
            addHistory (runLen);
            result += countPatterns () * kN3;
        };
        for (int y = 0; y < size; ++y)
        {
            for (int x = 0; x < size; ++x)
                line[static_cast<size_t> (x)] = modules[static_cast<size_t> (y) * size + x];
            scoreLine ();
        }
        for (int x = 0; x < size; ++x)
        {
            for (int y = 0; y < size; ++y)
                line[static_cast<size_t> (y)] = modules[static_cast<size_t> (y) * size + x];
            scoreLine ();
        }
        for (int y = 0; y < size - 1; ++y)
        {
            for (int x = 0; x < size - 1; ++x)
            {
                const uint8_t c = modules[static_cast<size_t> (y) * size + x];
                if (c == modules[static_cast<size_t> (y) * size + x + 1] &&
                    c == modules[static_cast<size_t> (y + 1) * size + x] &&
                    c == modules[static_cast<size_t> (y + 1) * size + x + 1])
                    result += kN2;
            }
        }
        int darkCount = 0;
        for (const uint8_t m : modules)
            darkCount += m != 0 ? 1 : 0;
        const int total = size * size;
        const int k = (std::abs (darkCount * 20 - total * 10) + total - 1) / total - 1;
        result += std::max (0, k) * kN4;
        return result;
    };

    int bestMask = 0;
    int bestPenalty = -1;
    for (int mask = 0; mask < 8; ++mask)
    {
        applyMask (mask);
        drawFormat (mask);
        const int score = penalty ();
        if (bestPenalty < 0 || score < bestPenalty)
        {
            bestPenalty = score;
            bestMask = mask;
        }
        applyMask (mask); // undo
    }
    applyMask (bestMask);
    drawFormat (bestMask);

    out.version = version;
    out.size = size;
    out.modules = std::move (modules);
    return true;
}

} // namespace Netmusic::QrCode
