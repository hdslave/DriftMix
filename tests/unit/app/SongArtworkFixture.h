// Small synthetic tags for browser and player tests. No media library needed.
#pragma once

#include <zlib.h>
#include <catch_amalgamated.hpp>
#include <cstdint>
#include <string>

namespace testart
{
inline std::string word(std::uint32_t v, unsigned bits = 8)
{
    std::string s(4, '\0');
    for (int i = 3; i >= 0; --i)
    {
        s[static_cast<std::size_t>(i)] = static_cast<char>(v & ((1u << bits) - 1));
        v >>= bits;
    }
    return s;
}

inline std::string pngRows(unsigned w, unsigned h, const std::string& rows, bool alpha = false)
{
    auto chunk = [](std::string type, const std::string& data) {
        type += data;
        return word(static_cast<std::uint32_t>(data.size())) + type +
               word(static_cast<std::uint32_t>(crc32(0, reinterpret_cast<const Bytef*>(type.data()),
                                                     static_cast<uInt>(type.size()))));
    };
    uLongf n = compressBound(static_cast<uLong>(rows.size()));
    std::string compressed(n, '\0');
    REQUIRE(compress(reinterpret_cast<Bytef*>(compressed.data()), &n, reinterpret_cast<const Bytef*>(rows.data()),
                     static_cast<uLong>(rows.size())) == Z_OK);
    compressed.resize(n);
    const auto header = word(w) + word(h) + std::string(alpha ? "\10\6\0\0\0" : "\10\2\0\0\0", 5);
    return "\x89PNG\r\n\x1a\n" + chunk("IHDR", header) + chunk("IDAT", compressed) + chunk("IEND", "");
}

inline std::string png(int index)
{
    std::string rows;
    constexpr unsigned colors[] = {0x5fe7ff, 0xff7140, 0xffce51, 0xd087ff};
    for (int y = 0; y < 64; ++y)
    {
        rows += '\0';
        for (int x = 0; x < 64; ++x)
        {
            const int d = (x - 32) * (x - 32) + (y - 32) * (y - 32);
            const bool ring = d < 625 && d > 400;
            const bool bars = ((x + index * y) / 6) % 2 == 0;
            const auto pixel = ring ? 0xf9f9f9u : bars ? colors[index] : 0x17263du;
            rows += word(pixel).substr(1);
        }
    }
    return pngRows(64, 64, rows);
}

inline std::string id3(int index, bool modern, bool withKey = true)
{
    auto frame = [modern](const std::string& name, const std::string& data) {
        return name + word(static_cast<std::uint32_t>(data.size()), modern ? 7 : 8) + std::string(2, 0) + data;
    };
    constexpr const char* titles[] = {"Atlas", "Cascade", "Northern Lights", "Circuit"};
    constexpr const char* artists[] = {"North Pier", "West End", "Outer Drive", "Signal Park"};
    constexpr const char* keys[] = {"8A", "9A", "Am", "C"};
    const auto body = frame("TIT2", std::string(1, 3) + titles[index]) +
                      frame("TPE1", std::string(1, 3) + artists[index]) +
                      frame("TBPM", std::string(1, 0) + std::to_string(122 + 2 * index)) +
                      (withKey ? frame("TKEY", std::string(1, 0) + keys[index]) : std::string{}) +
                      frame("APIC", std::string("\0image/png\0\3\0", 13) + png(index));
    return "ID3" + std::string(1, modern ? 4 : 3) + std::string(2, 0) +
           word(static_cast<std::uint32_t>(body.size()), 7) + body;
}
} // namespace testart
