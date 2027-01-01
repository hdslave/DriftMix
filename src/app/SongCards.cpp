#include "app/SongCards.h"

#include "services/library/Locations.h"
#include "services/library/SongArtwork.h"

#include <algorithm>
#include <chrono>
#include <thread>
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

void SongCards::indexFolders(services::library::Workers& workers, const services::library::SampleLibrary& library,
                             double nowMs)
{
    namespace lib = services::library;
    if (nowMs < nextFolder_ || ! indexing_.empty() || ! reading_.empty() || ! pending_.empty() ||
        ! next_.tags.expired() || ! workers.threads() || ! workers.idle() || index_->held())
        return;
    if (revision_ == library.revision() && folders_.empty())
        return;
    auto disk = index_->drive();
    if (! disk)
        return;
    const auto roots = library.locations();
    if (revision_ != library.revision())
    {
        folders_.clear();
        revision_ = library.revision();
        for (const auto& root : roots)
        {
            if (root.root.empty())
                continue;
            if (root.alias == lib::kLibPrefix)
            {
                for (const char* sub : lib::SampleLibrary::kAudioFolders)
                {
                    folders_.push_back({root.root / sub});
                    for (const auto& older : root.olderRoots)
                        folders_.push_back({older / sub});
                }
            }
            else
                folders_.push_back({root.root});
        }
        nextFolder_ = nowMs + 1000; // let the first deck and screen start first
        return;
    }
    const auto current = folders_.front();
    indexing_ = current.path;
    nextFolder_ = nowMs + 150;
    const auto children = std::make_shared<std::vector<std::filesystem::path>>();
    auto stop = std::make_shared<std::stop_source>();
    workers.run([disk, children, stop, current, index = index_, token = cancel_.get_token(),
                 locations = std::vector<lib::Location>(roots.begin(), roots.end())] {
        try
        {
            std::stop_callback cancel(token, [stop] { stop->request_stop(); });
            unsigned count = 0;
            const auto pace = [&] {
                if (index->held())
                    stop->request_stop();
                else if (++count % 32 == 0)
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
            };
            disk->prepare();
            if (! stop->stop_requested())
                *children = lib::SampleLibrary::indexFolder(locations, current.path, stop->get_token(),
                                                            {true, pace, disk.get()});
        }
        catch (const std::exception&)
        {
            // An optional cache miss falls back to the normal on-demand folder scan.
        }
    }, [this, alive = std::weak_ptr(alive_), stop, current, children] {
        if (alive.expired())
            return;
        indexing_.clear();
        if (stop->stop_requested() || folders_.empty())
            return;
        folders_.pop_front();
        if (current.depth < lib::SampleLibrary::kMaxSearchDepth)
            for (auto& child : *children)
            {
                if (folders_.size() >= 4096)
                    break; // wider trees are indexed on demand
                folders_.push_back({std::move(child), current.depth + 1});
            }
    });
}

void SongCards::clear()
{
    next_ = {};
    revision_ = 0;
    folders_.clear();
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
    return (! reading_.empty() && services::library::sampleUnderRoot(reading_.native(), root)) ||
           (! indexing_.empty() && (indexing_.native() == root ||
                                     services::library::sampleUnderRoot(indexing_.native(), root)));
}
} // namespace app
