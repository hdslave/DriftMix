#include "app/SongCards.h"

#include "services/library/Locations.h"
#include "services/library/SongArtwork.h"

#include <algorithm>
#include <utility>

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

void SongCards::measure(const std::filesystem::path& file, const std::shared_ptr<base::SongTags>& tags,
                        Priority priority, std::function<void()> redraw)
{
    if (! tags || tags->complete() || file.empty() || file == reading_)
        return;
    if (next_.tags.expired() || priority > next_.priority || (priority == Priority::Focus && next_.file != file))
        next_ = {file, tags, priority, std::move(redraw)};
}

void SongCards::frame(services::library::Workers& workers, double nowMs)
{
    fresh_ = true;
    if (! workers.threads() || index_->held())
        return;
    if (pending_.empty())
    {
        if (next_.tags.expired() || ! reading_.empty() || ! workers.idle())
            return;
        auto task = std::exchange(next_, {});
        reading_ = task.file;
        auto result = std::make_shared<base::SongTags>();
        std::weak_ptr<bool> alive = alive_;
        // The completion moves task. Capture the row before constructing either
        // argument to run(), regardless of which lambda the compiler builds first.
        const auto pendingRow = task.tags;
        workers.run([file = reading_, row = pendingRow, index = index_, token = cancel_.get_token(), result] {
            *result = index->read(file, true, [&] { return token.stop_requested() || row.expired(); });
        }, [this, alive, result, task = std::move(task)] {
            if (alive.expired())
                return;
            reading_.clear();
            const bool valid = ! std::exchange(discard_, false);
            if (auto row = task.tags.lock(); valid && row)
            {
                if (! result->complete())
                {
                    // Playback interrupted the scan. A newer focused row wins the retry.
                    if (next_.tags.expired() || task.priority > next_.priority)
                        next_ = std::move(task);
                    return;
                }
                if (! row->tempo)
                {
                    row->tempo = result->tempo;
                    row->estimatedTempo = result->estimatedTempo;
                }
                if (! row->key)
                {
                    row->key = result->key;
                    row->estimatedKey = result->estimatedKey;
                }
                row->checked = true;
                if (task.redraw)
                    task.redraw();
            }
        });
        return;
    }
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
            if (recent_.size() > 32) // 288 KiB of thumbnail pixels in the cache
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
    next_ = {};
    cancel_.request_stop();
    cancel_ = {};
    index_->clear();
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
