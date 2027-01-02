#include "services/library/DriveIndex.h"

#include "services/library/Hash.h"
#include "services/store/AtomicWriter.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <fstream>
#include <limits>

namespace services::library
{
namespace fs = std::filesystem;

namespace
{
using Key = DriveIndex::Key;
using Track = DriveIndex::Track;
constexpr std::size_t kMostTracks = 65536, kMostDirectoryBytes = 2 << 20;
constexpr auto kDetector = DriveIndex::kKeyVersion;
const Key kVersion = Xxh64::of(kDetector.data(), kDetector.size(), 1); // record layout 1
// Fixed-size little-endian records. A torn tail never promotes a partial analysis.
using Record = std::array<Key, 5>;
Record encode(Key key, const Track& track)
{
    const auto& t = track.tags;
    const Key fields = t.tempo | (Key{t.key} << 16) | (Key{t.estimatedTempo} << 24) |
                       (Key{t.estimatedKey} << 25) | (Key{t.checked} << 26) | (Key{track.plays} << 32);
    Record row {key, track.song, fields, std::bit_cast<std::uint32_t>(track.seconds), 0};
    row.back() = Xxh64::of(row.data(), sizeof(row) - sizeof(Key), kVersion);
    return row;
}

fs::path listing(const fs::path& root, const fs::path& folder)
{
    const auto& name = folder.native();
    return root / (std::to_string(Xxh64::of(name.data(), name.size())) + ".dir");
}

bool writable(const fs::path& root, std::size_t bytes)
{
    if (root.empty())
        return false;
    std::error_code ec;
    fs::create_directories(root, ec);
    const auto space = base::os::freeBytes(root.string());
    return ! ec && space && space.value() >= (4ull << 20) + bytes;
}
} // namespace

DriveIndex::Key DriveIndex::key(const fs::path& path, const base::os::FileStamp& stamp)
{
    const auto& name = path.native();
    const std::array<Key, 4> parts {stamp.device, stamp.bytes, static_cast<Key>(stamp.modifiedNs),
                                    static_cast<Key>(stamp.changedNs)};
    return Xxh64::of(parts.data(), sizeof(parts), Xxh64::of(name.data(), name.size()));
}

DriveIndex::Key DriveIndex::key(const fs::path& path)
{
    const auto stamp = base::os::fileStamp(path.string());
    return stamp ? key(path, stamp.value()) : 0;
}

void DriveIndex::resetFolders()
{
    std::lock_guard lock(listings_);
    ++generation_;
    verified_.clear();
    discardNames_ = true; // free large directory snapshots on the next worker read
}

DriveIndex::Key DriveIndex::folderKey(const fs::path& folder, std::stop_token stop,
                                      const std::function<void()>& checkpoint)
{
    const auto stamp = base::os::fileStamp(folder.string());
    if (! stamp)
        return 0;
    const auto id = key(folder, stamp.value());
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto modified = sys_time<nanoseconds>(nanoseconds(stamp->modifiedNs));
    if (stamp->modifiedNs % 1'000'000'000 != 0 && modified <= now)
        return id;
    // Two FAT edits can share a tick. A restored timestamp ahead of the
    // clock can repeat too, even on a filesystem with subsecond precision.
    // Verify the names on first use and until the timestamp has settled.
    const bool settled = stamp->modifiedNs > 0 && modified < now - seconds(2);
    std::uint64_t generation = 0;
    if (settled)
    {
        std::lock_guard lock(listings_);
        generation = generation_;
        if (const auto hit = verified_.find(id); hit != verified_.end())
            return hit->second;
    }
    Xxh64 names(id);
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; ! ec && it != end; it.increment(ec))
    {
        if (checkpoint)
            checkpoint();
        if (stop.stop_requested())
            return 0;
        const auto name = it->path().filename().string();
        if (! name.empty() && name.front() != '.')
            names.update(name.c_str(), name.size() + 1);
    }
    if (ec || stop.stop_requested())
        return 0;
    const auto result = names.digest();
    if (settled)
    {
        std::lock_guard lock(listings_);
        if (generation == generation_ && verified_.size() < 4096)
            verified_[id] = result;
    }
    return result;
}

DriveIndex::Key DriveIndex::content(std::string_view id)
{
    return id.empty() ? 0 : Xxh64::of(id.data(), id.size());
}

std::optional<DriveIndex::Items> DriveIndex::directory(const fs::path& folder, Key expected) const
{
    if (! expected || root_.empty())
        return {};
    const auto bytes = base::os::readFile(listing(root_, folder).string(), kMostDirectoryBytes);
    if (! bytes || bytes->size() < sizeof(Key))
        return {};
    Key checksum;
    std::memcpy(&checksum, bytes->data(), sizeof(checksum));
    std::string_view rest(reinterpret_cast<const char*>(bytes->data()) + sizeof(Key), bytes->size() - sizeof(Key));
    if (checksum != Xxh64::of(rest.data(), rest.size(), expected))
        return {};
    Items items;
    while (! rest.empty())
    {
        const auto n = rest.find('\0');
        if (n == rest.npos || n < 2 || n > 256 || (rest[0] != 'D' && rest[0] != 'F') ||
            rest[1] == '.' || rest.substr(1, n - 1).find_first_of("/\\") != rest.npos || items.size() >= kMostTracks)
            return {};
        items.push_back({std::string(rest.substr(1, n - 1)), rest[0] == 'D'});
        rest.remove_prefix(n + 1);
    }
    return items;
}

void DriveIndex::saveDirectory(const fs::path& folder, Key expected, const Items& items)
{
    if (! expected || items.size() > kMostTracks || root_.empty())
        return;
    std::string data(sizeof(Key), '\0');
    for (const auto& item : items)
    {
        data.push_back(item.folder ? 'D' : 'F');
        data.append(item.name).push_back('\0');
        if (data.size() > kMostDirectoryBytes)
            return;
    }
    const auto checksum = Xxh64::of(data.data() + sizeof(Key), data.size() - sizeof(Key), expected);
    std::memcpy(data.data(), &checksum, sizeof(checksum));
    if (folderKey(folder) == expected && writable(root_, data.size()))
        (void) store::AtomicWriter::writeFileAtomically(listing(root_, folder), std::string_view(data));
}

DriveIndex::Names DriveIndex::names(Key id)
{
    // The old names are destroyed after unlocking, never on the UI thread.
    decltype(names_) discarded;
    std::lock_guard lock(listings_);
    if (std::exchange(discardNames_, false))
    {
        discarded.swap(names_);
        nameBytes_ = 0;
    }
    const auto it = names_.find(id);
    return it != names_.end() ? it->second : nullptr;
}

void DriveIndex::remember(Key id, const Names& items)
{
    constexpr std::size_t budget = 4u << 20;
    std::size_t bytes = 128 + items->capacity() * sizeof(Item);
    for (const auto& item : *items)
        bytes += item.name.capacity() + 1;
    std::lock_guard lock(listings_);
    if (bytes <= budget - nameBytes_ && names_.try_emplace(id, items).second)
        nameBytes_ += bytes;
}

void DriveIndex::prepare()
{
    // Warm queries don't wait behind a flash write or compaction.
    if (ready_.load(std::memory_order_acquire))
        return;
    std::lock_guard diskLock(disk_);
    load();
}

void DriveIndex::load()
{
    if (ready_.load(std::memory_order_relaxed) || root_.empty())
        return;
    std::ifstream file(root_ / "tracks.idx", std::ios::binary);
    if (! file)
    {
        ready_.store(true, std::memory_order_release);
        return;
    }
    Record row;
    std::map<Key, Track> loaded;
    while (records_ < 2 * kMostTracks && file.read(reinterpret_cast<char*>(row.data()), sizeof(row)))
    {
        ++records_;
        if (! row[0] || row.back() != Xxh64::of(row.data(), sizeof(row) - sizeof(Key), kVersion))
            continue;
        const auto bits = row[2];
        base::SongTags tags {static_cast<std::uint16_t>(bits), static_cast<std::uint8_t>(bits >> 16),
                             bool(bits & (1u << 24)), bool(bits & (1u << 25)), bool(bits & (1u << 26))};
        // A partial result may be worth another attempt on the next launch.
        tags.checked &= tags.tempo && tags.key;
        const auto seconds = std::bit_cast<float>(static_cast<std::uint32_t>(row[3]));
        if (tags.key <= 24 && tags.tempo <= 50000 && seconds >= 0 && seconds < 360000)
            loaded[row[0]] = {row[1], tags, static_cast<std::uint32_t>(bits >> 32), seconds};
        if (loaded.size() > kMostTracks)
            loaded.erase(loaded.begin());
    }
    // Several copies of the same recording can have different paths and stamps.
    // Fold their totals together once at startup, without marking any as played.
    std::map<Key, std::uint32_t> totals;
    for (const auto& [id, track] : loaded)
        if (track.song && track.plays)
            totals[track.song] = std::max(totals[track.song], track.plays);
    for (auto& [id, track] : loaded)
        if (auto it = totals.find(track.song); it != totals.end())
            track.plays = it->second;
    {
        std::lock_guard lock(data_);
        tracks_.swap(loaded);
    }
    ready_.store(true, std::memory_order_release);
    if (file.gcount() || records_ >= 2 * kMostTracks)
        compact();
}

void DriveIndex::compact()
{
    std::string data;
    {
        std::lock_guard lock(data_);
        data.reserve(tracks_.size() * sizeof(Record));
        for (const auto& [id, track] : tracks_)
        {
            const auto row = encode(id, track);
            data.append(reinterpret_cast<const char*>(row.data()), sizeof(row));
        }
    }
    if (writable(root_, data.size()) &&
        store::AtomicWriter::writeFileAtomically(root_ / "tracks.idx", std::string_view(data)))
        records_ = data.size() / sizeof(Record);
}

DriveIndex::Track DriveIndex::find(Key id) const
{
    std::lock_guard lock(data_);
    const auto it = tracks_.find(id);
    if (it == tracks_.end())
        return {};
    auto result = it->second;
    if (const auto play = session_.find(result.song); play != session_.end())
    {
        result.played = true;
        result.plays = std::max(result.plays, play->second);
    }
    return result;
}

std::uint32_t DriveIndex::played(Key id, Key song, std::uint32_t previous)
{
    std::lock_guard lock(data_);
    auto& count = session_[song];
    count = std::max(previous, count);
    if (count < std::numeric_limits<std::uint32_t>::max())
        ++count;
    if (id)
        tracks_[id].song = song;
    ++revision_;
    return count;
}

void DriveIndex::update(Key id, Track next, bool full)
{
    if (! id || root_.empty())
        return;
    std::lock_guard diskLock(disk_);
    load();
    next.played = false;
    const bool publishTags = full || (next.song && next.seconds > 0);
    bool shrink;
    {
        std::lock_guard lock(data_);
        if (tracks_.size() >= kMostTracks && ! tracks_.contains(id))
            tracks_.erase(tracks_.begin());
        auto& old = tracks_[id];
        if (! next.song || ! old.song || next.song == old.song)
        {
            if (! next.song)
                next.song = old.song;
            next.plays = std::max(old.plays, next.plays);
            if (! next.seconds)
                next.seconds = old.seconds;
            auto& t = next.tags;
            const auto& was = old.tags;
            if (! t.tempo || (t.estimatedTempo && was.tempo && (! full || ! was.estimatedTempo)))
                t.tempo = was.tempo, t.estimatedTempo = was.estimatedTempo;
            if (! t.key || (t.estimatedKey && was.key && (! full || ! was.estimatedKey)))
                t.key = was.key, t.estimatedKey = was.estimatedKey;
            t.checked |= was.checked;
        }
        if (next == old)
            return;
        if (next.plays != old.plays ||
            (next.song != old.song && (old.song || session_.contains(next.song))) ||
            (publishTags && next.tags != old.tags))
            ++revision_;
        old = next;
        shrink = records_ >= tracks_.size() * 2 + 1024 || records_ >= 2 * kMostTracks;
    }
    if (shrink)
        return compact();
    if (writable(root_, sizeof(Record)))
    {
        const auto row = encode(id, next);
        std::ofstream file(root_ / "tracks.idx", std::ios::binary | std::ios::app);
        if (file.write(reinterpret_cast<const char*>(row.data()), sizeof(row)))
            ++records_;
    }
}

void DriveIndex::invalidate(const std::set<Key>& songs, bool removed)
{
    if (songs.empty())
        return;
    std::lock_guard diskLock(disk_);
    load();
    {
        std::lock_guard lock(data_);
        if (removed)
            for (auto song : songs)
                session_.erase(song);
        if (! std::erase_if(tracks_, [&songs](const auto& entry) { return songs.contains(entry.second.song); }))
            return;
        ++revision_;
    }
    // One pass and one atomic rewrite for the entire SONG DATA selection.
    compact();
}
} // namespace services::library
