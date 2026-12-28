// JPEG and PNG only, decoded from bounded memory on a library worker.
#include "services/library/Thumbnail.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <memory>

namespace
{
// Include decoder scratch, progressive JPEG coefficients and inflated PNG data in the same ceiling.
struct alignas(std::max_align_t) Block
{
    std::size_t bytes;
};
thread_local std::size_t used = 0;
constexpr std::size_t kBudget = 16u << 20;

void* resizeBlock(void* ptr, std::size_t bytes)
{
    auto* block = ptr ? static_cast<Block*>(ptr) - 1 : nullptr;
    const auto retained = used - (block ? block->bytes : 0);
    if (bytes > kBudget - retained)
        return nullptr;
    auto* next = static_cast<Block*>(std::realloc(block, sizeof(Block) + bytes));
    if (! next)
        return nullptr;
    next->bytes = bytes;
    used = retained + bytes;
    return next + 1;
}

void releaseBlock(void* ptr)
{
    if (ptr)
    {
        auto* block = static_cast<Block*>(ptr) - 1;
        used -= block->bytes;
        std::free(block);
    }
}
} // namespace

#define STBI_MALLOC(n) resizeBlock(nullptr, (n))
#define STBI_REALLOC(p, n) resizeBlock((p), (n))
#define STBI_FREE(p) releaseBlock(p)
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_MAX_DIMENSIONS 3072
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h> // lint-ok: vendored image decoder

namespace services::library
{
bool thumbnail(std::span<const unsigned char> bytes, base::SongInfo& info)
{
    if (bytes.empty() || bytes.size() > kPictureLimit)
        return false;
    int w = 0, h = 0;
    const int n = static_cast<int>(bytes.size());
    if (! stbi_info_from_memory(bytes.data(), n, &w, &h, nullptr) || w < 1 || h < 1 ||
        w > STBI_MAX_DIMENSIONS || h > STBI_MAX_DIMENSIONS || w * h > 2500000)
        return false;
    auto* pixels = stbi_load_from_memory(bytes.data(), n, &w, &h, nullptr, 4);
    if (! pixels)
        return false;
    const std::unique_ptr<unsigned char, decltype(&stbi_image_free)> decoded(pixels, stbi_image_free);
    constexpr int size = base::SongInfo::kSize;
    info.pixels.resize(size * size);
    const int side = std::min(w, h);
    // Sample a centred square once, on the worker. Four evenly spaced taps per axis
    // bound the cost even for large scans. A one-pixel minimum footprint smooths tiny covers.
    constexpr int taps = 4;
    std::array<int, size * taps> positions;
    for (int i = 0; i < size * taps; ++i)
    {
        const int centre = (2 * (i / taps) + 1) * side * taps;
        const int offset = (2 * (i % taps) + 1 - taps) * std::max(size, side);
        positions[i] = std::clamp((centre + offset) / (2 * size * taps), 0, side - 1);
    }
    const auto* crop = pixels + 4 * (((h - side) / 2) * w + (w - side) / 2);
    for (int y = 0; y < size; ++y)
    {
        std::array<const unsigned char*, taps> rows;
        for (int j = 0; j < taps; ++j)
            rows[j] = crop + 4 * positions[y * taps + j] * w;
        for (int x = 0; x < size; ++x)
        {
            unsigned r = 0, g = 0, b = 0, a = 0;
            for (const auto* row : rows)
                for (int i = 0; i < taps; ++i)
                {
                    const auto* p = row + 4 * positions[x * taps + i];
                    r += p[0] * p[3];
                    g += p[1] * p[3];
                    b += p[2] * p[3];
                    a += p[3];
                }
            // Unpremultiply only translucent pixels. JPEGs and opaque PNGs use a constant divisor.
            constexpr unsigned count = taps * taps;
            const auto channel = [a](unsigned sum) {
                constexpr unsigned full = count * 255;
                return a == full ? (sum + full / 2) / full : a ? (sum + a / 2) / a : 0u;
            };
            info.pixels[static_cast<std::size_t>(y * size + x)] =
                (((a + count / 2) / count) << 24) | (channel(r) << 16) | (channel(g) << 8) | channel(b);
        }
    }
    return true;
}
} // namespace services::library
