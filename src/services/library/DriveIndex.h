#pragma once

#include "base/SongTags.h"
#include "base/os/File.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace services::library
{
// The folder directory and the small fields needed for ordering live separately from
// artwork, cue data and waveforms. Only file stamps and song IDs join them.
class DriveIndex
{
public:
    explicit DriveIndex(std::filesystem::path root) : root_(std::move(root)) {}
    using Key = std::uint64_t;
    static constexpr std::string_view kKeyVersion = "key-version 5"; // shared with the song records
    static Key key(const std::filesystem::path&, const base::os::FileStamp&);
    static Key key(const std::filesystem::path&);
    Key folderKey(const std::filesystem::path&, std::stop_token stop = {},
                  const std::function<void()>& checkpoint = {});
    void resetFolders();
    static Key content(std::string_view song);

    struct Item
    {
        std::string name;
        bool folder;
        friend bool operator==(const Item&, const Item&) = default;
    };
    using Items = std::vector<Item>;
    std::optional<Items> directory(const std::filesystem::path&, Key) const;
    void saveDirectory(const std::filesystem::path&, Key, const Items&);

    // Reuse immutable names between searches. The caller validates each folder first.
    using Names = std::shared_ptr<const Items>;
    Names names(Key);
    void remember(Key, const Names&);

    struct Track
    {
        Key song = 0;
        base::SongTags tags {};
        std::uint32_t plays = 0;
        float seconds = 0;
        bool played = false; // current process only
        friend bool operator==(const Track&, const Track&) = default;
    };
    // Workers only. The index can always be rebuilt, the song files are authoritative.
    void prepare();
    void update(Key, Track, bool full = false);
    void invalidate(const std::set<Key>& songs, bool removed);

    // Message thread too. The data lock never spans storage I/O.
    Track find(Key) const;
    std::uint32_t played(Key, Key song, std::uint32_t previous);
    std::uint64_t revision() const { return revision_.load(std::memory_order_acquire); }

private:
    void load();
    void compact();
    const std::filesystem::path root_;
    std::mutex listings_;
    std::map<Key, Names> names_;
    std::map<Key, Key> verified_;
    std::uint64_t generation_ = 0;
    std::size_t nameBytes_ = 0;
    bool discardNames_ = false;
    std::mutex disk_;
    std::atomic<bool> ready_ {false};
    std::size_t records_ = 0;
    mutable std::mutex data_;
    std::map<Key, Track> tracks_;
    std::map<Key, std::uint32_t> session_;
    std::atomic<std::uint64_t> revision_ {0};
};
} // namespace services::library
