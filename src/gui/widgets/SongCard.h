#pragma once

#include "base/SongInfo.h"
#include "gui/render/DrawList.h"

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
        if (! info.pixels.empty())
            cover = {info.pixels.data(), base::SongInfo::kSize, base::SongInfo::kSize, base::SongInfo::kSize, 1};
    }
    SongCard(const SongCard&) = delete;
    SongCard& operator=(const SongCard&) = delete;
    base::SongInfo info;
    Image cover;
};
using SongCardPtr = std::shared_ptr<const SongCard>;
using SongRow = std::function<SongCardPtr(int, bool)>;
} // namespace gui
