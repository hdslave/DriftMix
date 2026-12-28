#pragma once

#include "base/SongInfo.h"
#include "gui/render/DrawList.h"

#include <atomic>
#include <functional>
#include <memory>
#include <utility>

namespace gui
{
// Stable address for the draw list. The library keeps the most recent cards through presentation.
struct SongCard
{
    explicit SongCard(base::SongInfo data) : info(std::move(data))
    {
        constexpr auto size = base::SongInfo::kSize;
        if (info.pixels.size() == size * size)
        {
            // Immutable covers can reuse GLES textures. Never mistake a recycled buffer for its old artwork.
            static std::atomic<std::uint64_t> next {1ull << 63};
            cover = {info.pixels.data(), size, size, size, next.fetch_add(1, std::memory_order_relaxed), {}, true};
        }
    }
    SongCard(const SongCard&) = delete;
    SongCard& operator=(const SongCard&) = delete;
    base::SongInfo info;
    Image cover;
};
using SongCardPtr = std::shared_ptr<const SongCard>;
using SongRow = std::function<SongCardPtr(int, bool)>;
} // namespace gui
