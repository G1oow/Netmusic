// Minimal QR Code (Model 2) encoder used for the NetEase QR login image.
// Byte mode, error-correction level M, versions 5-8 (up to 152 bytes payload).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Netmusic::QrCode {

struct Matrix
{
    int version = 0;             // QR version (5..8), 0 when empty
    int size = 0;                // modules per side (17 + 4 * version)
    std::vector<uint8_t> modules; // row-major, size*size, 1 = dark, 0 = light

    bool empty () const { return size <= 0 || modules.size () != static_cast<size_t> (size) * size; }
    bool at (int x, int y) const
    {
        return x >= 0 && y >= 0 && x < size && y < size && modules[static_cast<size_t> (y) * size + x] != 0;
    }
};

// Encodes utf8 bytes; fails when the payload exceeds the version-8/M capacity (152 bytes).
bool Encode (const std::string& utf8, Matrix& out);

} // namespace Netmusic::QrCode
