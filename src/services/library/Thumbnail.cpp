// JPEG and PNG only, decoded from bounded memory on a library worker.
#include "services/library/Thumbnail.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>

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
    constexpr int size = base::SongInfo::kSize;
    info.pixels.resize(size * size);
    const int side = std::min(w, h);
    // Crop centrally. Four samples per output pixel keep downsampling work independent of source size.
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x)
        {
            unsigned r = 0, g = 0, b = 0, a = 0;
            for (int i = 0; i < 4; ++i)
            {
                const int sx = (w - side) / 2 + ((4 * x + 1 + 2 * (i % 2)) * side) / (4 * size);
                const int sy = (h - side) / 2 + ((4 * y + 1 + 2 * (i / 2)) * side) / (4 * size);
                const auto* p = pixels + 4 * (sy * w + sx);
                r += p[0];
                g += p[1];
                b += p[2];
                a += p[3];
            }
            info.pixels[static_cast<std::size_t>(y * size + x)] =
                ((a / 4) << 24) | ((r / 4) << 16) | ((g / 4) << 8) | (b / 4);
        }
    stbi_image_free(pixels);
    return true;
}
} // namespace services::library
