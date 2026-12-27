#include "app/SongCards.h"

#include "services/library/Locations.h"
#include "services/library/SongArtwork.h"

#include <algorithm>

namespace app
{
gui::SongCardPtr SongCards::find(const std::filesystem::path& file, bool priority, std::function<void()> redraw)
{
    constexpr std::size_t kMaxPendingCards = 16;
    if (file.empty())
        return {};
    if (fresh_)
    {
        fresh_ = false;
        pending_.clear();
    }
    auto hit = std::ranges::find(recent_, file, &Entry::file);
    if (hit != recent_.end())
    {
        recent_.splice(recent_.begin(), recent_, hit);
        return hit->card;
    }
    if (file != reading_ && pending_.size() < kMaxPendingCards &&
        std::ranges::find(pending_, file, &Request::file) == pending_.end())
        pending_.insert(priority ? pending_.begin() : pending_.end(), Request{file, std::move(redraw)});
    return {};
}

void SongCards::frame(services::library::Workers& workers, double nowMs)
{
    fresh_ = true;
    if (pending_.empty() || ! workers.threads())
        return;
    if (first_ != pending_.front().file)
    {
        first_ = pending_.front().file;
        readyAt_ = nowMs + 100; // skip transient rows during a fast scroll
    }
    if (nowMs < readyAt_ || ! reading_.empty() || ! workers.idle())
        return;
    auto request = std::move(pending_.front());
    pending_.erase(pending_.begin());
    reading_ = request.file;
    if (! pending_.empty())
        first_ = pending_.front().file;
    auto result = std::make_shared<base::SongInfo>();
    std::weak_ptr<bool> alive = alive_;
    workers.run([file = reading_, result] { *result = services::library::readSongInfo(file); },
                [this, alive, result, redraw = std::move(request.redraw)] {
        if (alive.expired())
            return;
        if (! discard_)
        {
            recent_.push_front({reading_, std::make_shared<gui::SongCard>(std::move(*result))});
            if (recent_.size() > 32) // 512 KiB of thumbnail pixels including the active decks
                recent_.pop_back();
        }
        reading_.clear();
        discard_ = false;
        if (redraw)
            redraw();
    });
}

void SongCards::clear()
{
    recent_.clear();
    pending_.clear();
    first_.clear();
    discard_ = ! reading_.empty();
}

bool SongCards::loadingFrom(std::string_view root) const
{
    return ! reading_.empty() && services::library::sampleUnderRoot(reading_.native(), root);
}
} // namespace app
