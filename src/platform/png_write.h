#pragma once

// Minimal PNG writer for automated screenshots (uncompressed deflate blocks).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace king::platform
{

inline bool WritePng(const std::string& path, const uint8_t* rgba, int width, int height)
{
    auto put32 = [](std::vector<uint8_t>& v, uint32_t x) {
        for (int shift = 24; shift >= 0; shift -= 8)
            v.push_back(static_cast<uint8_t>(x >> shift));
    };

    // Filter byte 0 followed by opaque RGB for each row.
    std::vector<uint8_t> raw;
    for (int y = 0; y < height; ++y)
    {
        raw.push_back(0);
        for (int x = 0; x < width; ++x)
        {
            const uint8_t* p = rgba + (static_cast<size_t>(y) * width + x) * 4;
            raw.insert(raw.end(), p, p + 3);
        }
    }

    std::vector<uint8_t> zlib{ 0x78, 0x01 };
    for (size_t at = 0; at < raw.size();)
    {
        const size_t n = std::min<size_t>(65535, raw.size() - at);
        zlib.push_back(at + n == raw.size() ? 1 : 0);
        zlib.push_back(n & 0xFF);
        zlib.push_back(static_cast<uint8_t>(n >> 8));
        zlib.push_back(~n & 0xFF);
        zlib.push_back(static_cast<uint8_t>(~n >> 8));
        zlib.insert(zlib.end(), raw.begin() + at, raw.begin() + at + n);
        at += n;
    }
    uint32_t a = 1, b = 0;
    for (uint8_t byte : raw)
    {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    put32(zlib, (b << 16) | a);

    std::vector<uint8_t> file{ 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        put32(file, static_cast<uint32_t>(data.size()));
        const size_t start = file.size();
        file.insert(file.end(), type, type + 4);
        file.insert(file.end(), data.begin(), data.end());
        uint32_t crc = 0xFFFFFFFFu;
        for (size_t i = start; i < file.size(); ++i)
        {
            crc ^= file[i];
            for (int k = 0; k < 8; ++k)
                crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
        put32(file, ~crc);
    };
    std::vector<uint8_t> header;
    put32(header, static_cast<uint32_t>(width));
    put32(header, static_cast<uint32_t>(height));
    header.insert(header.end(), { 8, 2, 0, 0, 0 });
    chunk("IHDR", header);
    chunk("IDAT", zlib);
    chunk("IEND", {});

    FILE* out = std::fopen(path.c_str(), "wb");
    if (!out)
        return false;
    const bool ok = std::fwrite(file.data(), 1, file.size(), out) == file.size();
    return std::fclose(out) == 0 && ok;
}

} // namespace king::platform
