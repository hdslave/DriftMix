#pragma once

#include "base/SongTags.h"
#include "services/library/AnalysisLoad.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <utility>

namespace services::library
{
// Worker only. Compact results survive scrolling and sorting independently of the cover LRU.
class SongIndex
{
public:
    explicit SongIndex(std::shared_ptr<const AnalysisLoad> load = {}) : load_(std::move(load)) {}
    bool held() const noexcept { return load_ && load_->hold(); }

    using Cancel = std::function<bool()>;
    base::SongTags read(const std::filesystem::path&, bool analyse, const Cancel& cancelled = {});
    static base::SongTags parse(std::string_view bpm, std::string_view key);
    void clear();

private:
    std::shared_ptr<const AnalysisLoad> load_;
    std::mutex analysisMutex_;
    struct Entry
    {
        std::filesystem::file_time_type modified;
        std::uintmax_t bytes;
        base::SongTags tags;
        std::uint64_t use;
    };
    std::map<std::filesystem::path, Entry> cache_;
    std::mutex mutex_;
    std::uint64_t use_ = 0, generation_ = 0;
};
} // namespace services::library
