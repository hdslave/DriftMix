#pragma once

#include "base/Result.h"
#include "base/SongTags.h"
#include "services/library/AnalysisLoad.h"
#include "services/library/DriveIndex.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <utility>

namespace services::decks { class SongStore; }

namespace services::library
{
// Worker only. Compact results survive scrolling and sorting independently of the cover LRU.
class SongIndex
{
public:
    explicit SongIndex(std::shared_ptr<const AnalysisLoad> load = {});
    ~SongIndex();
    bool held() const noexcept { return load_ && load_->hold(); }
    // Where analyze() keeps its results. read() asks here before it listens to a song.
    void setStore(std::shared_ptr<const decks::SongStore>);

    std::shared_ptr<DriveIndex> drive() const;
    using Cancel = std::function<bool()>;
    base::SongTags read(const std::filesystem::path&, bool analyse, const Cancel& cancelled = {});
    // Publish a browser row's duration and embedded tags together, only for the file measured.
    base::SongTags readHeader(const std::filesystem::path&, DriveIndex::Key stamp, float seconds, const Cancel&);
    // Recover plays for a new path or a rebuilt index, without decoding a song.
    bool restoreHistory(const std::filesystem::path&, DriveIndex::Key, const Cancel&);
    // Explicit full-song pass. Only the job worker may call this, never the audio thread.
    base::Result<base::SongTags> analyze(const std::filesystem::path&, const std::string& alias,
                                        decks::SongStore*, std::atomic<float>& progress, const Cancel&);
    static base::SongTags parse(std::string_view bpm, std::string_view key);
    void clear();

private:
    base::SongTags lookup(const std::filesystem::path&, bool analyse, const Cancel&, DriveIndex::Key header);
    base::SongTags remember(const std::filesystem::path&, DriveIndex::Key,
                            base::SongTags, bool full);
    std::shared_ptr<const AnalysisLoad> load_;
    std::shared_ptr<const decks::SongStore> store_; // under mutex_
    std::mutex analysisMutex_;
    struct Analysis;
    std::unique_ptr<Analysis> paused_; // at most one interrupted excerpt, no open file
    // Map keys have stable addresses until their own entry is erased.
    using Recency = std::list<const std::filesystem::path*>;
    Recency recent_;
    struct Entry
    {
        DriveIndex::Key stamp;
        base::SongTags tags;
        Recency::iterator use;
    };
    std::map<std::filesystem::path, Entry> cache_;
    mutable std::mutex mutex_;
    std::atomic<std::uint32_t> generation_ {0};
};
} // namespace services::library
