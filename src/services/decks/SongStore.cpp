#include "services/decks/SongStore.h"

#include "base/os/File.h"
#include "services/decks/SongReader.h"
#include "services/library/Hash.h"
#include "services/store/AtomicWriter.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <system_error>
#include <utility>

namespace services::decks
{
namespace fs = std::filesystem;

namespace
{
constexpr std::string_view kFirstLine = "driftos-song 3"; // another analysis is another number
constexpr std::string_view kAnyVersion = "driftos-song ";
constexpr std::string_view kWave = "DWV2";
constexpr std::string_view kLegacyWave = "DWV1";
constexpr std::size_t kMostText = 64 * 1024;
constexpr auto kKeyVersion = library::DriveIndex::kKeyVersion;

std::string slurp(const fs::path& file, std::size_t most)
{
    std::ifstream in(file, std::ios::binary);
    std::string text;
    if (in)
    {
        text.resize(most + 1);
        in.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(in.gcount()));
    }
    return text.size() > most ? std::string() : text;
}

bool validWave(std::string_view bytes, std::size_t length)
{
    if (bytes.size() == length && bytes.starts_with(kLegacyWave))
        return true;
    if (bytes.size() != length + sizeof(std::uint64_t) || ! bytes.starts_with(kWave))
        return false;
    std::uint64_t stored;
    std::memcpy(&stored, bytes.data() + length, sizeof(stored));
    return stored == library::Xxh64::of(bytes.data(), length);
}

std::string oneLine(std::string_view text)
{
    std::string out(text);
    std::replace_if(out.begin(), out.end(), [](char c) { return c == '\n' || c == '\r'; }, ' ');
    return out;
}

// Up to N numbers, separated by blanks. False: not all there, or something else.
template <typename T, std::size_t N>
bool numbers(std::string_view text, std::array<T, N>& out)
{
    const char *at = text.data(), *end = text.data() + text.size();
    for (auto& v : out)
    {
        while (at < end && *at == ' ')
            ++at;
        const auto r = std::from_chars(at, end, v);
        if (r.ec != std::errc {})
            return false;
        at = r.ptr;
    }
    return at == end;
}
} // namespace

bool SongData::hasCues() const noexcept
{
    return cue != 0 || std::ranges::any_of(hotCues, [](std::int64_t c) { return c != kNoCue; });
}

void SongData::setHotCue(std::size_t pad, std::int64_t frame) noexcept
{
    if (pad >= hotCues.size())
        return;
    hotCues[pad] = frame;
    if (pad < 2)
    {
        const unsigned bit = 1u << pad;
        cleared = frame == kNoCue ? cleared | bit : cleared & ~bit;
    }
}

void SongData::offerMarkers() noexcept
{
    if (! analysed || ! grid.known() || markers.first < 0 || markers.first >= frames)
        return;
    const auto put = [&](std::size_t pad, std::int64_t at) {
        if (hotCues[pad] == kNoCue && !(cleared & (1u << pad)) && at < frames &&
            std::ranges::find(hotCues, at) == hotCues.end())
            hotCues[pad] = at;
    };
    put(0, markers.first);
    if (markers.full > markers.first)
        put(1, markers.full);
}

fs::path SongStore::file(std::string_view song, std::string_view extension) const
{
    constexpr std::string_view kSong = "song:";
    if (! song.starts_with(kSong) || folder_.empty())
        return {};
    song.remove_prefix(kSong.size());
    const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
    if (song.empty() || song.size() > 64 || ! std::ranges::all_of(song, hex))
        return {};
    return folder_ / (std::string(song) + std::string(extension));
}

std::optional<SongData> SongStore::read(std::string_view song) const
{
    const auto path = file(song, ".song");
    if (path.empty())
        return std::nullopt;
    const auto text = slurp(path, kMostText);
    std::string_view rest = text;
    const auto line = [&rest] {
        const auto end = std::min(rest.find('\n'), rest.size());
        const auto out = rest.substr(0, end);
        rest.remove_prefix(std::min(rest.size(), end + 1));
        return out;
    };
    const auto first = line();
    if (! first.starts_with(kAnyVersion))
        return std::nullopt;
    SongData d;
    bool currentKey = false;
    while (! rest.empty())
    {
        const auto all = line();
        const auto key = all.substr(0, all.find(' '));
        const auto value = all.substr(std::min(all.size(), key.size() + 1));
        std::array<std::int64_t, 1> one {};
        std::array<std::int64_t, 2> two {};
        std::array<double, 1> real {};
        std::array<double, 2> reals {};
        if (key == "name")
            d.name = value;
        else if (key == "path")
            d.path = value;
        else if (key == "frames" && numbers(value, one))
            d.frames = one[0];
        else if (key == "rate" && numbers(value, real))
            d.sampleRate = real[0];
        else if (key == "analysed" && numbers(value, one))
            d.analysed = one[0] != 0;
        else if (key == "beats" && numbers(value, reals))
            d.grid = {reals[0], reals[1]};
        else if (key == "plays" && numbers(value, one) && one[0] > 0 &&
                 one[0] <= std::numeric_limits<std::uint32_t>::max())
            d.plays = static_cast<std::uint32_t>(one[0]);
        else if (key == "music" && numbers(value, two) && two[0] >= 0 && two[0] <= 50000 &&
                 two[1] >= 0 && two[1] <= 24)
            d.music = {static_cast<std::uint16_t>(two[0]), static_cast<std::uint8_t>(two[1]),
                       two[0] != 0, two[1] != 0, true};
        else if (all == kKeyVersion)
            currentKey = true;
        else if (key == "column" && numbers(value, one))
            d.framesPerColumn = one[0];
        else if (key == "beat-one" && numbers(value, one))
            d.beatOne = one[0];
        else if (key == "markers" && numbers(value, two))
            d.markers = {two[0], two[1]};
        else if (key == "cleared" && numbers(value, one) && one[0] >= 0 && one[0] <= 3)
            d.cleared = static_cast<unsigned>(one[0]);
        else if (key == "cue" && numbers(value, one))
            d.cue = one[0];
        else if (key == "hotcue" && numbers(value, two) && two[0] >= 0 && two[0] < base::kPads)
            d.hotCues[static_cast<std::size_t>(two[0])] = two[1];
    }
    // A new key detector can retry old guesses (and old blanks) independently
    // of the waveform, grid, tempo and cues. A cue save must not promote one.
    if (! currentKey)
    {
        d.music.key = 0;
        d.music.estimatedKey = d.music.checked = false;
    }
    const auto inSong = [&d](std::int64_t frame) { return frame >= 0 && frame <= d.frames; };
    if (d.frames <= 0 || ! std::isfinite(d.sampleRate) || d.sampleRate <= 0 || d.sampleRate > SongReader::kMaxRate)
        return std::nullopt;
    if (d.beatOne < 0 || d.beatOne >= d.frames)
        d.beatOne = -1;
    if (! inSong(d.cue))
        d.cue = 0;
    for (auto& c : d.hotCues)
        if (! inSong(c))
            c = SongData::kNoCue;
    const bool beats = std::isfinite(d.grid.beat) && std::isfinite(d.grid.downbeat) &&
                       (d.grid.beat == 0 || (d.grid.beat > 0.1 * d.sampleRate && d.grid.beat < 4.0 * d.sampleRate)) &&
                       std::fabs(d.grid.downbeat) <= static_cast<double>(d.frames);
    if (first != kFirstLine || ! beats || d.framesPerColumn <= 0)
    {
        d.analysed = false; // to be found again; the cues stay
        d.grid = {};
    }
    if (! d.analysed || ! d.grid.known() || d.markers.first < 0 || d.markers.first >= d.frames)
        d.markers = {};
    if (d.markers.full <= d.markers.first || d.markers.full >= d.frames)
        d.markers.full = -1;
    return d;
}

bool SongStore::readWave(std::string_view song, dsp::SongPeaks& peaks) const
{
    const auto path = file(song, ".wave");
    if (path.empty())
        return false;
    const auto size = kWave.size() + static_cast<std::size_t>(3 * peaks.count());
    const auto bytes = slurp(path, size + sizeof(std::uint64_t));
    if (! validWave(bytes, size))
        return false;
    const auto at = [&bytes](std::size_t i) { return static_cast<std::uint8_t>(bytes[i]); };
    for (std::int64_t c = 0; c < peaks.count(); ++c)
    {
        const auto i = kWave.size() + static_cast<std::size_t>(3 * c);
        peaks.set(c, {at(i), at(i + 1), at(i + 2)});
    }
    return true;
}

base::Result<void> SongStore::write(std::string_view song, const SongData& given, const dsp::SongPeaks* peaks,
                                    std::uint64_t turn, Save save, library::DriveIndex::Key stamp)
{
    const auto path = file(song, ".song"), wave = file(song, ".wave");
    if (path.empty())
        return {};
    std::lock_guard lock(mutex_);
    auto& last = written_[path.stem().string()];
    const bool completePicture = peaks && peaks->count() > 0 && peaks->known() == peaks->count();
    const auto latePicture = turn < last;
    if (latePicture)
    {
        if (save == Save::Analysis)
            return base::Result<void>::failure("Song edits changed. Try analysis again.");
        // A later cue save may have beaten a just-finished waveform to disk.
        // Keep the newer edits, and never revive an explicitly removed song.
        if (save != Save::Playback || ! peaks || (! given.analysed && ! completePicture))
            return {};
    }
    // An in-flight deck save still owns its cues even if analysis finishes first.
    if (! latePicture && save != Save::Analysis)
        last = turn;
    std::error_code ec;
    fs::create_directories(folder_, ec);
    if (! std::exchange(tidied_, true))
        try
        {
            store::AtomicWriter::recoverLeftovers(folder_);
        }
        catch (const fs::filesystem_error&) // a stick pulled in the middle of it: the write below says so
        {
        }
    const auto now = read(song);
    auto data = given;
    if (latePicture)
    {
        if (! now || now->frames != given.frames)
            return {};
        data = *now;
        if (! data.analysed)
        {
            data.framesPerColumn = given.framesPerColumn;
            if (given.analysed)
            {
                data.analysed = true;
                data.grid = given.grid;
                data.markers = given.markers;
            }
        }
    }
    if (save == Save::Analysis)
    {
        // Merge under the write lock. An unreadable existing record may still contain cues.
        if (now)
        {
            data.cue = now->cue;
            data.hotCues = now->hotCues;
            data.cleared = now->cleared;
            data.beatOne = now->beatOne;
        }
        else if (fs::exists(path, ec) || ec)
            return base::Result<void>::failure("Cannot read saved cues. Song data left unchanged.");
    }
    if (now)
    {
        data.plays = std::max(data.plays, now->plays);
        // A deck opened before ANALYZE may hold an older key. Its cue and play
        // saves must never undo a later measurement.
        if (now->frames == data.frames && (save == Save::Playback || ! data.music.checked))
            data.music = now->music;
        if (now->frames == data.frames && save == Save::Analysis)
        {
            if (! data.music.tempo && now->music.tempo)
                data.music.tempo = now->music.tempo, data.music.estimatedTempo = true;
            if (! data.music.key && now->music.key)
                data.music.key = now->music.key, data.music.estimatedKey = true;
        }
    }
    if (! data.analysed && now && now->analysed && now->frames == data.frames)
    {
        data.analysed = true;
        data.grid = now->grid;
        data.markers = now->markers;
        data.framesPerColumn = now->framesPerColumn;
        if (! completePicture || data.framesPerColumn != given.framesPerColumn)
            peaks = nullptr;
    }
    if (save == Save::Playback)
    {
        const auto cached = index_->find(stamp).tags;
        if (! data.music.key && cached.key)
            data.music.key = cached.key;
        if (! data.music.tempo)
            data.music.tempo = cached.tempo;
        if (! data.music.tempo && data.analysed)
            data.music.tempo = base::SongTags::bpm(std::round(data.grid.bpm(data.sampleRate) * 10) / 10);
        data.music.checked |= data.music.key != 0;
    }
    // Apply after merging edits under the lock, including a deck save that
    // started before the browser finished scanning the same song.
    data.offerMarkers();
    const auto size = kWave.size() + static_cast<std::size_t>(peaks != nullptr ? 3 * peaks->count() : 0);
    const bool same = now && now->frames == data.frames && now->framesPerColumn == data.framesPerColumn &&
                      peaks && validWave(slurp(wave, size + sizeof(std::uint64_t)), size);
    if (save == Save::Analysis)
    {
        if (same && *now == data)
            return {}; // no flash write for an unchanged analysis
        const auto free = base::os::freeBytes(folder_.string());
        if (! free)
            return free.error();
        // Keep room for the atomic replacement and leave space for project and cue saves.
        constexpr std::uint64_t reserve = (1ull << 20) + kMostText;
        if (free.value() < reserve + (same ? 0 : size))
            return base::Result<void>::failure("Not enough free space to save analysis");
    }
    if (peaks && ! same && (data.analysed || (save == Save::Playback && completePicture)))
    {
        std::string bytes(kWave);
        bytes.reserve(size + sizeof(std::uint64_t));
        for (std::int64_t c = 0; c < peaks->count(); ++c)
        {
            const auto word = peaks->columns()[c].load(std::memory_order_relaxed);
            for (const int shift : {0, 8, 16})
                bytes.push_back(static_cast<char>(word >> shift & 0xffu));
        }
        const auto checksum = library::Xxh64::of(bytes.data(), bytes.size());
        bytes.append(reinterpret_cast<const char*>(&checksum), sizeof(checksum));
        if (auto r = store::AtomicWriter::writeFileAtomically(wave, bytes); ! r)
            return r;
    }
    char numbers[256];
    std::snprintf(numbers, sizeof numbers,
                  "frames %lld\nrate %.17g\nanalysed %d\nbeats %.17g %.17g\ncolumn %lld\ncue %lld\n",
                  static_cast<long long>(data.frames), data.sampleRate, data.analysed ? 1 : 0, data.grid.beat,
                  data.grid.downbeat, static_cast<long long>(data.framesPerColumn), static_cast<long long>(data.cue));
    std::string text = std::string(kFirstLine) + "\nname " + oneLine(data.name) + "\npath " + oneLine(data.path) +
                       "\n" + numbers;
    if (data.plays)
        text += "plays " + std::to_string(data.plays) + "\n";
    if (data.music.checked)
        text.append(kKeyVersion).push_back('\n');
    if (data.music.checked || data.music.tempo)
        text += "music " + std::to_string(data.music.tempo) + " " + std::to_string(data.music.key) + "\n";
    if (data.beatOne >= 0)
        text += "beat-one " + std::to_string(data.beatOne) + "\n";
    if (data.markers.first >= 0)
        text += "markers " + std::to_string(data.markers.first) + " " + std::to_string(data.markers.full) + "\n";
    if (data.cleared)
        text += "cleared " + std::to_string(data.cleared) + "\n";
    for (std::size_t i = 0; i < data.hotCues.size(); ++i)
        if (data.hotCues[i] != SongData::kNoCue)
            text += "hotcue " + std::to_string(i) + " " + std::to_string(data.hotCues[i]) + "\n";
    auto result = store::AtomicWriter::writeFileAtomically(path, std::string_view(text));
    if (result && save == Save::Deck && ! stamp)
        index_->invalidate({library::DriveIndex::content(song)}, false);
    if (result && stamp)
    {
        auto tags = data.music;
        tags.estimatedTempo = tags.tempo != 0;
        tags.estimatedKey = tags.key != 0;
        tags.checked = tags.key && tags.tempo;
        const auto seconds = static_cast<float>(static_cast<double>(data.frames) / data.sampleRate);
        index_->update(stamp, {library::DriveIndex::content(song), tags, data.plays, seconds});
    }
    return result;
}

std::vector<SongStore::Entry> SongStore::list() const
{
    std::vector<Entry> out;
    std::error_code ec;
    if (folder_.empty())
        return out;
    for (auto it = fs::directory_iterator(folder_, ec); ! ec && it != fs::directory_iterator(); it.increment(ec))
    {
        if (it->path().extension() != ".song")
            continue;
        Entry e;
        e.song = "song:" + it->path().stem().string();
        auto data = read(e.song);
        if (! data)
            continue;
        e.data = std::move(*data);
        for (const auto* extension : {".song", ".wave"})
        {
            std::error_code none;
            if (const auto n = fs::file_size(file(e.song, extension), none); ! none)
                e.bytes += n;
        }
        out.push_back(std::move(e));
    }
    std::ranges::sort(out, [](const Entry& a, const Entry& b) {
        return a.data.name != b.data.name ? a.data.name < b.data.name : a.song < b.song;
    });
    return out;
}

void SongStore::removeMany(const std::vector<std::string>& songs)
{
    std::set<library::DriveIndex::Key> removed;
    for (const auto& song : songs)
    {
        const auto path = file(song, ".song");
        if (path.empty())
            continue;
        // Let other songs save between removals, even for a large selection.
        std::lock_guard lock(mutex_);
        std::error_code ec;
        fs::remove(path, ec);
        if (ec)
            continue;
        written_[path.stem().string()] = turn();
        removed.insert(library::DriveIndex::content(song));
        fs::remove(file(song, ".wave"), ec);
    }
    index_->invalidate(removed, true);
}
} // namespace services::decks
