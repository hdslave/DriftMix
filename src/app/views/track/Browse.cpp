// BROWSE (browse/Commands.md, LIB-001…018): the library tree of the app's SampleLibrary flattened into view "browse",
// the preview through the SampleHost's PreviewService (installed into the engine's preview voice), loads through
// TrackSamples::loadFile and domain/SampleEdits (one undo step), unload.
// Directory reads publish names first. The visible rows then get the rest of their data on a worker.
// SEARCH lists matches across locations for "browse.search.<text>" (the search dialog's
// GO). The browse.* preferences are a parameter layer (no catalogue rows), so the screen, its strip and the SETTING
// popup read and write the same values.
// Opened for a plug-in (the screen "plugin.browse", SamplePick.h) the same tree shows the plug-in's file as the
// assigned one, greys out the types it cannot read and hands a loaded file to it instead of to the track.
#include "app/DeckHost.h"
#include "app/SampleVolumes.h"
#include "app/views/FileOrder.h"
#include "app/views/FolderCounts.h"
#include "app/views/track/TrackShared.h"

#include "app/EngineHost.h"
#include "app/MidiHost.h"
#include "app/SettingsValues.h"
#include "app/SampleHost.h"
#include "domain/SampleEdits.h"
#include "edit/CommandBus.h"
#include "gui/core/Popup.h"
#include "gui/core/ScreenHost.h"
#include "gui/screens/browse/BrowseView.h"
#include "model/Project.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace app::track
{
namespace
{
namespace fs = std::filesystem;
namespace lib = services::library;
using Row = gui::TreeRowModel;

enum Setting : int
{
    kFilterType,
    kSort,
    kPreview,
    kPreviewVolume,
    kLoadTo,
    kSeek // owned by the screen
};
constexpr int kSettings = 6;
constexpr std::array<std::string_view, kSettings> kKeys = {{"browse.filterType", "browse.sort", {},
                                                            "browse.previewVolume", "browse.loadTo", {}}};
constexpr std::array<float, kSettings> kDefaults = {{0, 0, 0, 50, 0, 0}};
constexpr std::string_view kFilterLabels[] = {"FOLDER", "RESULTS"};
constexpr std::string_view kLoadToLabels[] = {"TRACK", "SLICES", "FOLDER \xE2\x86\x92 TRACKS"};

// Ordinary hits should stay at their original speed. For untagged loops use the same whole-file
// tempo estimate as SAMPLING, including when the player explicitly chooses LOAD TO SLICES.
bool syncOnLoad(const lib::LoadInfo& file, std::int64_t frames, bool toSlices)
{
    if (frames <= 0)
        return false;
    if (file.sidecarBpm >= 20.0 && file.sidecarBpm <= 300.0)
        return true;
    if (file.sidecarBars > 0 && std::isfinite(file.sidecarBars))
    {
        const double bpm = 240.0 * file.sidecarBars * base::kEngineRate / static_cast<double>(frames);
        if (bpm >= 20.0 && bpm <= 300.0)
            return true;
    }
    if (frames < base::kEngineRate / 5) // shorter than a beat even at 300 BPM
        return false;
    if (toSlices || (file.loopStart == 0 && file.loopEnd == frames))
        return true;
    const auto namedLoop = [](std::string name) {
        for (auto& c : name)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (std::size_t i = 0; i < name.size();)
        {
            const auto start = i;
            while (i < name.size() && name[i] >= 'a' && name[i] <= 'z')
                ++i;
            const auto word = std::string_view(name).substr(start, i - start);
            if (word == "loop" || word == "loops" || word == "bpm")
                return true;
            ++i;
        }
        return false;
    };
    return namedLoop(file.file.stem().string()) || namedLoop(file.file.parent_path().filename().string());
}

template <std::size_t N> int formatLabel(const std::string_view (&labels)[N], float v, char* buf, int n) noexcept
{
    const auto i = static_cast<std::size_t>(std::clamp(static_cast<int>(std::lround(v)), 0, static_cast<int>(N) - 1));
    return std::snprintf(buf, static_cast<std::size_t>(n > 0 ? n : 0), "%.*s", static_cast<int>(labels[i].size()),
                         labels[i].data());
}
int formatFilter(const void*, float v, char* buf, int n) noexcept { return formatLabel(kFilterLabels, v, buf, n); }
int formatSort(const void*, float v, char* buf, int n) noexcept { return formatLabel(base::kFileOrderLabels, v, buf, n); }
int formatLoadTo(const void*, float v, char* buf, int n) noexcept { return formatLabel(kLoadToLabels, v, buf, n); }
int formatInt(const void*, float v, char* buf, int n) noexcept
{
    return std::snprintf(buf, static_cast<std::size_t>(n > 0 ? n : 0), "%d", static_cast<int>(std::lround(v)));
}
gui::ColumnSpec column(std::string_view label, gui::ColumnSpec::Kind kind, float hi,
                       int (*format)(const void*, float, char*, int) noexcept)
{
    gui::ColumnSpec c;
    c.label = label;
    c.kind = kind;
    c.minValue = 0;
    c.maxValue = hi;
    c.format = format;
    return c;
}
const std::array<gui::ColumnSpec, kSettings> kColumns = {
    {column("SEARCH", gui::ColumnSpec::Kind::Enum, 1, &formatFilter),
     column("SORT", gui::ColumnSpec::Kind::Enum, static_cast<float>(base::kLastFileOrder), &formatSort),
     gui::ColumnSpec {}, // The DJ strip owns its harmonic filter.
     column("PREVIEW VOLUME", gui::ColumnSpec::Kind::Integer, 127, &formatInt),
     column("LOAD TO", gui::ColumnSpec::Kind::Enum, 2, &formatLoadTo),
     gui::ColumnSpec {}}}; // Knob 6 selects the preview start.

enum LoadTo : int
{
    kToTrack,
    kToSlices,
    kFolderToTracks
};

constexpr int kPickFrames = 3; // a screen that opens is there by then

bool sameLocations(std::span<const lib::Location> a, std::span<const lib::Location> b)
{
    return std::ranges::equal(a, b, [](const auto& x, const auto& y) {
        return x.alias == y.alias && x.root == y.root && x.readOnly == y.readOnly &&
               x.removable == y.removable && x.olderRoots == y.olderRoots;
    });
}

float lengthOf(const lib::Entry& file)
{
    return file.rate > 0 && file.frames > 0 ? static_cast<float>(static_cast<double>(file.frames) / file.rate) : 0;
}

struct SongDetails
{
    lib::Entry file;
    base::SongTags tags;
};

void readDetails(SongDetails& result, lib::SongIndex& index, const lib::SongIndex::Cancel& cancelled)
{
    if (cancelled())
        return;
    const auto disk = index.drive();
    const auto stamp = disk ? lib::DriveIndex::key(result.file.file) : 0;
    lib::SampleLibrary::readDetails(result.file, true);
    if (! result.file.readable || cancelled())
        return;
    result.tags = index.read(result.file.file, false, cancelled);
    if (stamp && ! cancelled() && lengthOf(result.file) > 0 && lib::DriveIndex::key(result.file.file) == stamp)
        disk->update(stamp, {0, result.tags, 0, lengthOf(result.file)});
    if (! result.tags.tempo)
        result.tags.tempo = base::SongTags::bpm(result.file.bpm);
}

struct Node : FileOrderKey
{
    std::string alias;
    fs::path file;
    std::vector<fs::path> older; // Entry::older
    int level = 0;
    bool open = false, message = false, removable = false, readable = true;
    float seconds = 0;
    bool details = false, mayHaveSidecar = false;
    struct Header
    {
        bool ready = false, readable = true;
        float seconds = 0;
    };
    lib::DriveIndex::Key stamp = 0;
    bool played = false, identified = false;
    std::shared_ptr<Header> header; // UI only, shared with the directory snapshot
    FolderCounts::Cell count {};
};

struct BrowsePart : std::enable_shared_from_this<BrowsePart>
{
    explicit BrowsePart(Shared& s) : sh(s)
    {
        view.song = [this](int i, bool focused) -> gui::SongCardPtr {
            i = nodeAt(i);
            if (! host() || picking || ! validRow(i))
                return {};
            auto& n = nodes[static_cast<std::size_t>(i)];
            if (! n.readable || ! n.music)
                return {};
            requestDetails(n);
            // Fully tagged files skip the normal excerpt and its content lookup.
            // Resolve visible copies and renames too, even in name order.
            if (n.details && n.music->complete() && ! n.identified && n.stamp && sh.ctx.decks && sh.ctx.decks->songs())
                identify(n);
            auto redraw = [weak = weak_from_this()] {
                if (auto part = weak.lock(); part && part->sh.ctx.host)
                    part->sh.ctx.host->requestRedraw();
            };
            auto& cards = host()->songCards();
            cards.measure(n.file, n.music, focused ? SongCards::Priority::Focus : SongCards::Priority::Visible, redraw);
            return cards.find(n.file, focused, redraw);
        };
        view.folderCount = [this](int i) -> std::string_view {
            i = nodeAt(i);
            if (! validRow(i) || host() == nullptr)
                return {};
            auto& node = nodes[static_cast<std::size_t>(i)];
            if (! node.folder)
                return {};
            if (node.count)
                return *node.count;
            if (const auto hit = std::ranges::find(recent, node.alias, &Folder::alias); hit != recent.end())
            {
                node.count = std::make_shared<std::string>(std::to_string((*hit)->rows.size()));
                return *node.count;
            }
            if (active || readingDetails || ! host()->workers().threads() || ! host()->workers().idle() ||
                host()->songCards().analysisHeld() || host()->scheduler().analysisLoad()->active())
                return {};
            const auto mode = node.alias == lib::kLibPrefix ? FolderCounts::View::LibraryRoot : FolderCounts::View::Browse;
            return counts.label(node.count, node.file, mode, host()->workers(), [weak = weak_from_this()] {
                if (const auto part = weak.lock(); part && part->sh.ctx.host != nullptr)
                    part->sh.ctx.host->requestRedraw();
            }, {}, node.older, host()->scheduler().analysisLoad());
        };
        if (sh.ctx.settings != nullptr && host() != nullptr)
            setting(kPreviewVolume, static_cast<int>(std::lround(sh.ctx.settings->get(kKeys[kPreviewVolume], 0))));
    }
    ~BrowsePart()
    {
        if (active)
            active->stop.request_stop();
        cancelAnalysis();
    }
    Shared& sh;
    FolderCounts counts;
    std::uint64_t revision = 0, history = 0;
    std::uint32_t navigation = 0;
    int lastTrack = -1;
    bool readingDetails = false;
    std::vector<Node> nodes;
    // Keep the complete tree for folder actions, sorting and background analysis.
    // Only filtered rows need a map to the original nodes.
    std::vector<int> visible;
    std::vector<Row> rows;
    std::vector<gui::screens::BrowseRowInfo> info;
    gui::screens::BrowseView view;
    std::string freeSpace;
    int focus = -1;
    base::FileOrder sort = base::FileOrder::AToZ;
    int loadTo = kToTrack;
    // The load in flight: its row, scene and track (−1 = none).
    int loadingRow = -1, loadingScene = -1, loadingTrack = -1;
    int pendingLoads = 0;
    bool rowsDirty = true;
    std::string rowAssignment;
    // The file being chosen for a plug-in (sh.pick): what its rows, title and refusal say, and the screen's life.
    bool picking = false, pickShown = false;
    int pickWait = 0;
    std::string pickAssigned, pickTitle, pickOnly;

    // TrackSamples drops completions for superseded loads. Release the busy state
    // when the last copy of the callback goes away, including cancellation.
    struct LoadTicket
    {
        std::weak_ptr<BrowsePart> owner;
        ~LoadTicket()
        {
            if (auto part = owner.lock(); part && --part->pendingLoads == 0)
            {
                part->loadingRow = part->loadingScene = part->loadingTrack = -1;
                if (part->sh.ctx.host)
                    part->sh.ctx.host->requestRedraw();
            }
        }
    };
    std::array<float, kSettings> values = kDefaults;
    bool gainPending = false;
    std::string query, title; // SEARCH: the last search ("" = FOLDER)

    struct TreeState
    {
        std::vector<std::string> open;
        std::string focus;
    };
    TreeState folderTree; // the FOLDER tree while a search shows its hits
    bool visited = false; // browse.open ran once: later entries resume the tree

    SampleHost* host() const noexcept { return sh.ctx.samples; }
    lib::SampleLibrary& library() const noexcept { return host()->library(); }
    bool validRow(int i) const noexcept { return i >= 0 && i < static_cast<int>(nodes.size()); }

    static Node nodeOf(const lib::Entry& e, int level)
    {
        Node n;
        n.name = e.name;
        n.alias = e.aliasPath;
        n.file = e.file;
        n.older = e.older;
        n.level = level;
        n.folder = e.folder;
        n.removable = e.removable;
        n.readable = e.readable;
        n.seconds = lengthOf(e);
        n.mayHaveSidecar = e.mayHaveSidecar;
        return n;
    }

    static void applyDetails(Node& node, const SongDetails& detail)
    {
        node.details = true;
        node.readable = detail.file.readable;
        node.seconds = lengthOf(detail.file);
        if (! node.music)
            return;
        if (detail.tags.tempo && (! node.music->tempo || (node.music->estimatedTempo && ! detail.tags.estimatedTempo)))
        {
            node.music->tempo = detail.tags.tempo;
            node.music->estimatedTempo = detail.tags.estimatedTempo;
        }
        if (detail.tags.key && (! node.music->key || (node.music->estimatedKey && ! detail.tags.estimatedKey)))
        {
            node.music->key = detail.tags.key;
            node.music->estimatedKey = detail.tags.estimatedKey;
        }
    }

    void requestDetails(const Node& node)
    {
        if (node.details || ! node.music || active || readingDetails || ! host()->workers().threads() ||
            ! host()->workers().idle() || host()->songCards().analysisHeld() || host()->preview().suspended())
            return;
        auto detail = std::make_shared<SongDetails>();
        detail->file.file = node.file;
        detail->file.mayHaveSidecar = node.mayHaveSidecar;
        const std::weak_ptr<base::SongTags> row = node.music;
        const auto load = host()->scheduler().analysisLoad();
        readingDetails = true;
        auto cancelled = std::make_shared<bool>(false);
        host()->workers().run([detail, row, load, cancelled, index = host()->songCards().index()] {
            const auto shouldStop = [&] { return row.expired() || load->hold(); };
            try
            {
                readDetails(*detail, *index, shouldStop);
                *cancelled = shouldStop();
            }
            catch (...)
            {
                *cancelled = shouldStop();
                detail->file.readable = false;
            }
            // Pace visible detail and artwork requests using the same worker pool.
            std::this_thread::sleep_for(std::chrono::milliseconds(load->active() ? 28 : 8));
        }, [weak = weak_from_this(), detail, row, cancelled, alias = node.alias] {
            if (auto self = weak.lock())
            {
                self->readingDetails = false;
                const int i = self->find(alias);
                if (! *cancelled && self->validRow(i))
                {
                    auto& n = self->nodes[static_cast<std::size_t>(i)];
                    if (auto tags = row.lock(); tags && n.music == tags && n.file == detail->file.file)
                    {
                        const auto before = *tags;
                        applyDetails(n, *detail);
                        if (n.header)
                            *n.header = {true, n.readable, n.seconds};
                        // The normal list already points to the updated tags.
                        // Patch only this row instead of rebuilding the whole
                        // directory on every header completion.
                        const auto at = static_cast<std::size_t>(i);
                        if (! self->rowsDirty && ! self->view.harmonicKey && ! self->picking &&
                            at < self->rows.size() && at < self->info.size())
                        {
                            auto& r = self->rows[at];
                            r.seconds = n.seconds;
                            r.disabled = ! n.readable;
                            self->info[at] = {n.readable, n.seconds, false};
                        }
                        else
                            self->rowsDirty = true;
                        if (base::musicOrder(self->sort) &&
                            (base::tempoOrder(self->sort) ? before.tempo != tags->tempo : before.key != tags->key))
                            self->waitingForSort = true;
                    }
                }
                if (self->sh.ctx.host)
                    self->sh.ctx.host->requestRedraw();
            }
        });
    }

    bool before(const Node& a, const Node& b) const
    {
        if (const int order = a.compare(b, sort); order != 0)
            return order < 0;
        return a.alias < b.alias;
    }

    void orderListing(std::vector<Node>& entries) const
    {
        std::sort(entries.begin(), entries.end(), [this](const Node& a, const Node& b) { return before(a, b); });
    }

    // The list is flattened. Sort each group of siblings with its open subtrees attached, without
    // reading audio headers again, re-running a search or discarding a folder's count.
    void orderTree(std::vector<Node>& result, std::size_t begin, std::size_t end)
    {
        const int level = nodes[begin].level;
        using Range = std::pair<std::size_t, std::size_t>;
        std::vector<Range> children;
        for (auto i = begin; i < end;)
        {
            const auto start = i++;
            while (i < end && nodes[i].level > level)
                ++i;
            children.emplace_back(start, i);
        }
        if (level > 0) // location order is fixed
            std::sort(children.begin(), children.end(), [&](const Range& a, const Range& b) {
                return before(nodes[a.first], nodes[b.first]);
            });
        for (const auto& [i, next] : children)
        {
            result.push_back(std::move(nodes[i]));
            if (i + 1 < next)
                orderTree(result, i + 1, next);
        }
    }

    void reorder()
    {
        if (nodes.empty())
            return;
        rowsDirty = true;
        const auto selected = validRow(focus) ? nodes[static_cast<std::size_t>(focus)].alias : std::string();
        const auto loading = validRow(loadingRow) ? nodes[static_cast<std::size_t>(loadingRow)].alias : std::string();
        if (query.empty())
        {
            std::vector<Node> ordered;
            ordered.reserve(nodes.size());
            orderTree(ordered, 0, nodes.size());
            nodes.swap(ordered);
        }
        else if (! nodes.front().message)
            orderListing(nodes);
        loadingRow = loading.empty() ? -1 : find(loading);
        view.focusRow = selected.empty() ? std::max(0, focus) : find(selected);
        focus = view.focusRow;
        ++view.focusSerial;
    }

    // The worker copies immutable names and sort keys. Tags, counts and late
    // header results are shared handles that only the UI thread dereferences.
    using Stamp = std::vector<lib::DriveIndex::Key>;
    struct Folder
    {
        std::string alias;
        Stamp stamp;
        std::vector<Node> rows;
        std::size_t bytes = 0;
    };
    using Folders = std::list<std::shared_ptr<const Folder>>;
    Folders recent;

    static bool historyOf(Node& n, const lib::DriveIndex& disk)
    {
        if (! n.music || ! n.stamp)
            return false;
        const auto track = disk.find(n.stamp);
        const auto before = *n.music;
        if (track.tags.tempo && (! before.tempo || before.estimatedTempo))
        {
            n.music->tempo = track.tags.tempo;
            n.music->estimatedTempo = track.tags.estimatedTempo;
        }
        if (track.tags.key && (! before.key || before.estimatedKey))
        {
            n.music->key = track.tags.key;
            n.music->estimatedKey = track.tags.estimatedKey;
        }
        const bool changed = n.plays != track.plays || n.played != track.played || before != *n.music;
        n.identified |= track.song != 0;
        n.plays = track.plays;
        n.played = track.played;
        return changed;
    }

    struct Scan
    {
        std::vector<lib::Location> locations;
        std::map<std::string, std::vector<Node>> listings;
        std::stop_source stop;
        std::shared_ptr<lib::SongIndex> index;
        std::shared_ptr<lib::DriveIndex> disk;
        std::shared_ptr<const lib::AnalysisLoad> load;
        Folders recent;
        std::uint64_t revision = 0;
        std::string_view status;
        std::string folder;
        bool failed = false, changed = false, allCached = true;
        unsigned entriesSincePause = 0;

        void checkpoint()
        {
            constexpr unsigned batch = 16;
            if (++entriesSincePause < batch || stop.stop_requested())
                return;
            entriesSincePause = 0;
            const auto pause = load && load->playbackBusy() ? 22 : load && load->active() ? 10 : 2;
            std::this_thread::sleep_for(std::chrono::milliseconds(pause));
        }

        // Validate each directory layer, including the legacy sample
        // locations, without opening or statting the individual songs.
        std::optional<Stamp> stampOf(const std::string& alias) const
        {
            if (! index || alias.empty())
                return {};
            const auto slash = alias.find('/');
            const auto loc = std::ranges::find(locations, alias.substr(0, slash), &lib::Location::alias);
            if (loc == locations.end())
                return {};
            const fs::path suffix = slash == std::string::npos ? "" : alias.substr(slash + 1);
            if (suffix.is_absolute() || std::ranges::find(suffix, "..") != suffix.end())
                return {};
            const auto folderStamp = [&](const fs::path& root) {
                return disk ? disk->folderKey(root / suffix, stop.get_token()) : lib::DriveIndex::key(root / suffix);
            };
            Stamp stamp {folderStamp(loc->root)};
            for (const auto& root : loc->olderRoots)
                stamp.push_back(folderStamp(root));
            return stamp;
        }

        void remember(const std::string& alias, const Stamp& stamp, const std::vector<Node>& rows)
        {
            constexpr std::size_t budget = 2 * 1024 * 1024, maxFolders = 24, maxRows = 4096;
            if (rows.empty() || rows.size() > maxRows || stop.stop_requested())
                return;
            std::size_t bytes = sizeof(Folder) + alias.size();
            for (const auto& row : rows)
            {
                bytes += sizeof(Node) + 128 + row.name.size() + row.alias.size() + 2 * row.file.native().size();
                for (const auto& path : row.older)
                    bytes += sizeof(fs::path) + 2 * path.native().size();
            }
            if (bytes > budget || stampOf(alias) != stamp)
                return;
            recent.push_front(std::make_shared<Folder>(Folder {alias, stamp, rows, bytes}));
            std::size_t used = 0, count = 0;
            for (auto it = recent.begin(); it != recent.end(); ++it)
                if ((used += (*it)->bytes) > budget || ++count > maxFolders)
                {
                    recent.erase(it, recent.end());
                    break;
                }
        }

        void read(const std::string& alias, bool search = false)
        {
            if (stop.stop_requested() || listings.contains(alias))
                return;
            const auto stamp = search ? std::nullopt : stampOf(alias);
            if (stamp)
            {
                const auto hit = std::ranges::find(recent, alias, &Folder::alias);
                if (hit != recent.end())
                {
                    const auto current = [&](const Node& n) {
                        if (stop.stop_requested())
                            return false;
                        // A file may have been edited without touching its directory.
                        if (! n.folder && load && load->active())
                            checkpoint();
                        return n.folder || (n.stamp && lib::DriveIndex::key(n.file) == n.stamp);
                    };
                    if ((*hit)->stamp == *stamp && std::ranges::all_of((*hit)->rows, current))
                    {
                        listings[alias] = (*hit)->rows;
                        recent.splice(recent.begin(), recent, hit);
                        return;
                    }
                    changed = true;
                    recent.erase(hit);
                }
            }
            if (! alias.empty())
                allCached = false;
            const lib::DirectoryRead options {index != nullptr, [this] { checkpoint(); }, disk.get()};
            const auto entries = search ?
                lib::SampleLibrary::searchIn(locations, alias, lib::SampleLibrary::kMaxSearchResults, stop.get_token(), options) :
                lib::SampleLibrary::listIn(locations, alias, lib::SortOrder::AToZ, stop.get_token(), options);
            auto& result = listings[alias];
            result.reserve(entries.size());
            // Seed at most one screen of details on small lists. Large folders expose the
            // names immediately. Focus and visibility drive the rest of the reads.
            const bool seedDetails = index && entries.size() <= 8 && (! load || (! load->active() && ! load->hold()));
            for (const auto& entry : entries)
            {
                checkpoint();
                if (stop.stop_requested())
                    return;
                auto& n = result.emplace_back(nodeOf(entry, 0));
                if (! alias.empty())
                {
                    if (const auto st = base::os::fileStamp(n.file.string()))
                    {
                        n.stamp = lib::DriveIndex::key(n.file, st.value());
                        n.written = fs::file_time_type::clock::from_sys(
                            std::chrono::sys_time<std::chrono::nanoseconds>(std::chrono::nanoseconds(st->modifiedNs)));
                        if (! n.folder)
                            n.bytes = st->bytes;
                    }
                }
                if (! n.folder && index)
                {
                    n.music = std::make_shared<base::SongTags>();
                    if (disk && n.stamp)
                    {
                        const auto track = disk->find(n.stamp);
                        *n.music = track.tags;
                        n.identified = track.song != 0;
                        n.plays = track.plays;
                        n.played = track.played;
                        if (track.seconds > 0 && ! n.mayHaveSidecar)
                        {
                            n.seconds = track.seconds;
                            n.details = true;
                        }
                    }
                    if (stamp)
                        n.header = std::make_shared<Node::Header>();
                    const auto cancelled = [this] { return stop.stop_requested() || (load && load->hold()); };
                    if (! n.details && seedDetails && ! cancelled())
                    {
                        std::this_thread::sleep_for(std::chrono::milliseconds(2));
                        SongDetails details {entry, {}};
                        readDetails(details, *index, cancelled);
                        if (! cancelled())
                            applyDetails(n, details);
                    }
                }
            }
            if (stamp)
                remember(alias, *stamp, result);
        }
    };
    std::shared_ptr<Scan> active;

    void cancelScan()
    {
        if (! active)
            return;
        active->stop.request_stop();
        active.reset();
        values[kFilterType] = query.empty() ? 0 : 1;
    }

    template<class Read, class Apply>
    void scan(std::string_view status, std::string folder, Read read, Apply apply)
    {
        cancelScan();
        const auto locations = library().locations();
        auto task = std::make_shared<Scan>();
        active = task;
        task->locations.assign(locations.begin(), locations.end());
        task->load = host()->scheduler().analysisLoad();
        task->status = status;
        task->revision = library().revision();
        if (revision == task->revision)
            task->recent = recent;
        task->folder = std::move(folder);
        if (! picking)
        {
            task->index = host()->songCards().index();
            if (sh.ctx.decks && sh.ctx.decks->songs())
                task->disk = sh.ctx.decks->songs()->index();
        }
        auto work = [task, read = std::move(read)] {
            try
            {
                if (task->disk)
                    task->disk->prepare();
                read(*task);
            }
            catch (...)
            {
                task->failed = true;
            }
        };
        auto complete = [weak = weak_from_this(), task, generation = sh.bus().generation(), apply = std::move(apply)] {
            const auto self = weak.lock();
            if (! self || self->active != task)
                return;
            self->cancelScan();
            auto* ui = self->sh.ctx.host;
            if (ui)
                ui->requestRedraw();
            const auto current = self->library().locations();
            if (self->sh.bus().generation() != generation)
                return;
            if (task->revision != self->library().revision())
                return;
            if (task->failed || ! sameLocations(task->locations, current))
            {
                if (ui)
                    ui->showToast("Could not read the library. Check storage and try again.");
                return;
            }
            const auto loading = self->validRow(self->loadingRow) ?
                self->nodes[static_cast<std::size_t>(self->loadingRow)].alias : std::string {};
            if (task->changed && ! self->manual)
                self->host()->songCards().clear();
            self->revision = task->revision;
            self->recent = std::move(task->recent);
            apply(*task);
            self->loadingRow = loading.empty() ? -1 : self->find(loading);
        };
        if (! sh.ctx.host) // command-only use without a frame loop
        {
            work();
            return complete();
        }
        if (! host()->workers().threads())
        {
            cancelScan();
            return sh.ctx.host->showToast("No library worker available");
        }
        sh.ctx.host->requestRedraw();
        host()->workers().run(std::move(work), std::move(complete));
    }

    // Independent of directory scans and screen navigation. Only the worker
    // opens the song, and it never keeps a pointer into the live browser rows.
    struct AnalysisJob
    {
        fs::path file;
        std::string title, alias;
        std::stop_source stop;
        std::atomic<float> fraction {0};
        std::optional<base::Result<base::SongTags>> result;
    };
    std::shared_ptr<AnalysisJob> manual;

    bool cancelAnalysis()
    {
        return manual && manual->stop.request_stop();
    }

    void finishAnalysis(const std::shared_ptr<AnalysisJob>& job, bool saved)
    {
        if (manual != job)
            return;
        manual.reset();
        auto* ui = sh.ctx.host;
        if (ui)
            ui->requestRedraw();
        if (job->stop.stop_requested())
            return;
        if (! job->result || ! *job->result)
        {
            if (ui)
                ui->showToast(job->result ? job->result->error().message : "Analysis failed");
            return;
        }
        // The user may have moved, sorted or opened another folder in the meantime.
        bool found = false;
        for (auto& row : nodes)
            if (row.music && row.file == job->file)
            {
                *row.music = job->result->value();
                found = true;
            }
        if (found)
        {
            rowsDirty = true;
            if (base::musicOrder(sort))
                reorder();
        }
        if (ui && ui->current().id == "track.browse")
            ui->showToast(saved ? "Analysis saved" : "Analysis complete");
    }

    bool analyze(int i)
    {
        if (picking || ! sh.ctx.host || manual || ! validRow(i) || i != focus ||
            host()->preview().suspended() || ! host()->workers().threads())
            return false;
        const auto& node = nodes[static_cast<std::size_t>(i)];
        if (node.folder || node.message || ! node.readable || ! takes(node) || ! node.music)
            return false;
        auto job = std::make_shared<AnalysisJob>();
        job->file = node.file;
        job->alias = node.alias;
        job->title = node.file.stem().string();
        if (! host()->preview().suspendForAnalysis(std::shared_ptr<const fs::path>(job, &job->file)))
        {
            sh.ctx.host->showToast("Preview busy. Try analysis again.");
            return false;
        }
        manual = job;
        auto store = sh.ctx.decks ? sh.ctx.decks->songStore() : nullptr;
        host()->workers().run([job, store, index = host()->songCards().index()] {
            try
            {
                job->result = index->analyze(job->file, job->alias, store.get(), job->fraction,
                                             [&job] { return job->stop.stop_requested(); });
            }
            catch (...)
            {
                // No result. The completion releases preview and reports the failure.
            }
        }, [weak = weak_from_this(), job, saved = static_cast<bool>(store)] {
            if (const auto self = weak.lock())
                self->finishAnalysis(job, saved);
        });
        return true;
    }

    void search(std::string text, std::string selected = {})
    {
        scan("SEARCHING", {}, [text](Scan& task) { task.read(text, true); },
             [this, text, selected, before = navigation](Scan& task) {
            const auto target = before != navigation && validRow(focus) ?
                nodes[static_cast<std::size_t>(focus)].alias : selected;
            if (query.empty())
                folderTree = treeState();
            rowsDirty = true;
            query = text;
            values[kFilterType] = 1;
            nodes = std::move(task.listings[text]);
            if (sort != base::FileOrder::AToZ)
                orderListing(nodes);
            if (nodes.empty())
            {
                Node none;
                none.name = "No samples match \"" + query + "\"";
                none.message = true;
                nodes.push_back(std::move(none));
            }
            title = "TEXT: \"" + query + "\"";
            view.focusRow = target.empty() ? 0 : std::max(0, find(target));
            focusRow(view.focusRow);
            ++view.focusSerial;
        });
    }

    void roots()
    {
        rowsDirty = true;
        nodes.clear();
        spaceRoot.clear();
        if (revision != library().revision())
            recent.clear();
        revision = library().revision();
        for (const auto& e : library().listNow("", lib::SortOrder::AToZ))
            nodes.push_back(nodeOf(e, 0));
        focus = -1;
    }

    void expand(int i)
    {
        const auto& n = nodes[static_cast<std::size_t>(i)];
        if (! n.folder || n.open)
            return;
        const auto alias = n.alias;
        if (active && active->folder == alias)
        {
            cancelScan();
            return;
        }
        scan("READING FOLDER", alias, [alias](Scan& task) { task.read(alias); },
             [this, alias](Scan& task) {
                 const auto selected = validRow(focus) ? nodes[static_cast<std::size_t>(focus)].alias : std::string {};
                 insertChildren(find(alias), task);
                 if (! selected.empty())
                 {
                     const int at = find(selected);
                     if (at >= 0 && at != focus)
                     {
                         focusRow(at);
                         view.focusRow = displayed(at);
                         ++view.focusSerial;
                     }
                 }
             });
    }

    void insertChildren(int i, Scan& task)
    {
        if (! validRow(i) || ! nodes[static_cast<std::size_t>(i)].folder || nodes[static_cast<std::size_t>(i)].open)
            return;
        auto& n = nodes[static_cast<std::size_t>(i)];
        rowsDirty = true;
        n.open = true;
        auto& children = task.listings[n.alias];
        for (auto& child : children)
        {
            child.level = n.level + 1;
            if (task.disk)
                historyOf(child, *task.disk);
            if (child.header && child.header->ready)
            {
                child.details = true;
                child.readable = child.header->readable;
                child.seconds = child.header->seconds;
            }
        }
        if (sort != base::FileOrder::AToZ || n.alias == lib::kLibPrefix)
            orderListing(children);
        n.count = std::make_shared<std::string>(std::to_string(children.size()));
        if (children.empty())
        {
            Node empty;
            empty.name = "Empty";
            empty.level = n.level + 1;
            empty.message = true;
            children.push_back(std::move(empty));
        }
        nodes.insert(nodes.begin() + i + 1, std::make_move_iterator(children.begin()),
                     std::make_move_iterator(children.end()));
    }

    void collapse(int i)
    {
        if (! validRow(i))
            return;
        cancelScan();
        auto& n = nodes[static_cast<std::size_t>(i)];
        rowsDirty = true;
        n.open = false;
        auto end = nodes.begin() + i + 1;
        while (end != nodes.end() && end->level > n.level)
            ++end;
        if (loadingRow > i)
        {
            const auto removed = static_cast<int>(end - (nodes.begin() + i + 1));
            loadingRow = loadingRow <= i + removed ? -1 : loadingRow - removed;
        }
        nodes.erase(nodes.begin() + i + 1, end);
    }

    TreeState treeState() const
    {
        TreeState t;
        for (const auto& n : nodes)
            if (n.folder && n.open)
                t.open.push_back(n.alias);
        if (validRow(focus))
            t.focus = nodes[static_cast<std::size_t>(focus)].alias;
        return t;
    }

    // The roots listed afresh, `t`'s folders reopened where they still exist; the focus on its row, else on `fallback`
    // (clamped). The screen is asked to focus it.
    void restore(TreeState t, int fallback = 0, std::string path = {}, bool quiet = false)
    {
        // Resolve the assigned path first. Only read the previous tree if that sample has gone.
        auto state = std::make_shared<TreeState>(std::move(t));
        scan(quiet ? "" : "UPDATING FOLDERS", {}, [state, path](Scan& task) {
            task.read("");
            if (! path.empty())
            {
                std::vector<std::string> parents;
                for (auto at = path.find('/'); at != std::string::npos; at = path.find('/', at + 1))
                {
                    auto alias = path.substr(0, at);
                    task.read(alias);
                    parents.push_back(std::move(alias));
                    const auto next = path.substr(0, path.find('/', at + 1));
                    if (task.stop.stop_requested())
                        return;
                    const auto& children = task.listings.at(parents.back());
                    if (std::ranges::none_of(children, [&](const Node& n) { return n.alias == next; }))
                        break;
                    if (next == path)
                    {
                        *state = {std::move(parents), path};
                        return;
                    }
                }
            }
            for (const auto& alias : state->open)
                task.read(alias);
        }, [this, state, fallback, quiet, before = navigation](Scan& task) {
            if (quiet && task.allCached)
                return;
            if (navigation != before && validRow(focus))
                state->focus = nodes[static_cast<std::size_t>(focus)].alias;
            query.clear();
            title.clear();
            values[kFilterType] = 0;
            nodes = std::move(task.listings[""]);
            rowsDirty = true;
            for (const auto& alias : state->open)
                insertChildren(find(alias), task);
            int f = state->focus.empty() ? -1 : find(state->focus);
            if (f < 0)
                f = std::clamp(fallback, 0, std::max(0, static_cast<int>(nodes.size()) - 1));
            view.focusRow = f;
            ++view.focusSerial;
            focusRow(f);
        });
    }

    // browse.resume, every entry to BROWSE: opens at the track's sample (its folder open, the file focused), else the
    // tree as it was last left (the last folder browsed, this run), else the roots. TEXT keeps its hits and focus,
    // except when choosing for a plug-in: that starts at the plug-in's file.
    void resume(int track)
    {
        // Returning from the mixer should not rescan the directory or move the selection.
        if (manual && ! picking && ! nodes.empty())
        {
            view.focusRow = std::max(0, displayed(focus));
            ++view.focusSerial;
            return;
        }
        if (picking && ! query.empty())
            return restore(folderTree, 0, assignedRow(sh.scene(), track & (base::kTracks - 1)));
        if (! query.empty() && revision == library().revision())
        {
            view.focusRow = std::max(0, displayed(focus));
            ++view.focusSerial;
            if (! active && host()->workers().threads())
                search(query, validRow(focus) ? nodes[static_cast<std::size_t>(focus)].alias : std::string {});
            return;
        }
        if (! picking && lastTrack == track && ! nodes.empty() && revision == library().revision())
        {
            view.focusRow = displayed(focus);
            ++view.focusSerial;
            validateOpenFolders();
            return;
        }
        open(track);
    }

    void validateOpenFolders()
    {
        if (active || manual || picking || ! host()->workers().threads())
            return;
        auto tree = treeState();
        if (! tree.open.empty())
            restore(std::move(tree), focus, {}, true);
    }

    int find(std::string_view alias) const noexcept
    {
        for (std::size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].alias == alias)
                return static_cast<int>(i);
        return -1;
    }

    // The track's assigned file, as an alias path ("" = none); while choosing for a plug-in, the plug-in's file.
    std::string assignedPath(int scene, int track) const
    {
        if (picking)
            return pickAssigned;
        const auto& p = sh.project();
        const auto& t = p.scenes[static_cast<std::size_t>(scene)].tracks[static_cast<std::size_t>(track)];
        if (t.type == model::TrackType::Plugin)
            return {};
        const auto& id = t.type == model::TrackType::Deck ? t.deck.song : t.playback.sample;
        if (id.empty())
            return {};
        const auto* ref = p.sample(id);
        return ref != nullptr ? ref->path : std::string {};
    }

    // Only resolve the alias here. The worker walking its parent folders checks whether it still exists.
    std::string assignedRow(int scene, int track) const
    {
        const std::string model = assignedPath(scene, track);
        if (model.empty() || picking)
            return model;
        auto sampleRoots = library().roots();
        sampleRoots.bundle = host()->tracks().roots().bundle;
        const auto file = lib::resolveSamplePath(model, sampleRoots);
        if (! file)
            return {};
        return library().aliasPathOf(*file).value_or(std::string {});
    }

    void open(int track)
    {
        lastTrack = track;
        const auto path = assignedRow(sh.scene(), track & (base::kTracks - 1));
        if (query.empty() && ! nodes.empty() && revision == library().revision() && ! picking &&
            std::ranges::none_of(nodes, [](const Node& n) { return ! n.folder && ! n.message && ! n.music; }))
        {
            const int assigned = path.empty() ? -1 : find(path);
            if (path.empty() || assigned >= 0)
            {
                focusRow(path.empty() ? std::max(0, focus) : assigned);
                view.focusRow = displayed(focus);
                ++view.focusSerial;
                validateOpenFolders();
                return;
            }
        }
        auto left = visited ? treeState() : TreeState {};
        visited = true;
        if (path.empty() && left.open.empty())
        {
            cancelScan();
            roots();
            view.focusRow = left.focus.empty() ? 0 : std::max(0, find(left.focus));
            ++view.focusSerial;
            focusRow(view.focusRow);
            return;
        }
        restore(std::move(left), focus, path);
    }

    fs::path spaceRoot;
    void focusRow(int i)
    {
        if (focus != i)
            ++navigation;
        focus = i;
        if (host() && ! host()->preview().focused().empty() &&
            (! validRow(i) || nodes[static_cast<std::size_t>(i)].file != host()->preview().focused()))
            preview(-1);
        const auto alias = validRow(i) ? std::string_view(nodes[static_cast<std::size_t>(i)].alias) : std::string_view {};
        const auto* loc = library().findLocation(alias.substr(0, alias.find('/')));
        const fs::path root = loc ? loc->root : fs::path {};
        if (! root.empty() && root == spaceRoot)
            return;
        spaceRoot = root;
        freeSpace.clear();
        if (root.empty() || ! host()->workers().threads())
            return;
        auto space = std::make_shared<std::string>();
        host()->workers().run([root, space] {
            std::error_code ec;
            const auto available = fs::space(root, ec).available;
            if (ec)
                return;
            char buf[32];
            const double gb = static_cast<double>(available) / (1024.0 * 1024.0 * 1024.0);
            if (gb >= 1.0)
                std::snprintf(buf, sizeof buf, "%.1f GB FREE", gb);
            else
                std::snprintf(buf, sizeof buf, "%d MB FREE", static_cast<int>(gb * 1024.0));
            *space = buf;
        }, [weak = weak_from_this(), root, space] {
            if (auto self = weak.lock(); self && self->spaceRoot == root)
            {
                self->freeSpace = std::move(*space);
                if (self->sh.ctx.host)
                    self->sh.ctx.host->requestRedraw();
            }
        });
    }

    bool linkSend() const
    {
        return sh.ctx.midi && sh.ctx.engine && sh.ctx.engine->engine().cueSelection().input == base::CueInput::LinkSend;
    }

    void preview(int i)
    {
        auto& pv = host()->preview();
        if (! validRow(i) || nodes[static_cast<std::size_t>(i)].folder || nodes[static_cast<std::size_t>(i)].message)
        {
            pv.stop();
            pv.focus({});
            return;
        }
        const auto& row = nodes[static_cast<std::size_t>(i)];
        if (row.readable && takes(row))
            pv.playFile(row.file, linkSend());
    }

    // A project install can fill the control queue at startup. Keep only the latest
    // requested values and retry rejected controls on the UI thread.
    void postPreviewControls()
    {
        if (! gainPending || ! sh.ctx.engine)
            return;
        auto& bridge = sh.ctx.engine->bridge();
        if (bridge.roomForControl())
            gainPending = ! bridge.control(engine::bridge::ControlId::PreviewGain,
                                           std::clamp(values[kPreviewVolume], 0.0f, 127.0f) / 127.0f);
    }

    void setting(int k, int v)
    {
        if (k >= 0 && k < kSettings && k != kPreview && k != kSeek)
            values[static_cast<std::size_t>(k)] = static_cast<float>(v);
        switch (k)
        {
        case kFilterType:
            if (v == 0 && active && active->status == "SEARCHING")
                cancelScan();
            if (v == 0 && ! query.empty()) // back to FOLDER: the tree again
            {
                restore(folderTree);
            }
            break;
        case kSort:
            values[kSort] = static_cast<float>(base::fileOrder(v));
            if (sort != base::fileOrder(v))
            {
                sort = base::fileOrder(v);
                reorder();
            }
            break;
        case kPreviewVolume:
            gainPending = true;
            postPreviewControls();
            if (sh.ctx.settings != nullptr)
                sh.ctx.settings->set("browse.previewVolume", 0, static_cast<float>(v));
            break;
        case kLoadTo:
            loadTo = std::clamp(v, 0, 2);
            break;
        default:
            break;
        }
    }

    void fail(const std::string& name, const std::string& why) const
    {
        if (sh.ctx.host == nullptr)
            return;
        gui::MessageRequest m;
        m.icon = gui::glyph::Kind::Error;
        m.title = "Can't load";
        m.lines = {name, why};
        m.buttons = {{"OK", gui::ButtonStyle::Primary}};
        sh.ctx.host->showMessage(std::move(m));
    }

    bool sampleTarget(int scene, int track) const
    {
        return base::deckIndex(track) && ! line(track) &&
               sh.project().scenes[static_cast<std::size_t>(scene)].tracks[static_cast<std::size_t>(track)].type ==
                   model::TrackType::Sample;
    }

    // One file onto one track: decode on the workers, then the model edit (undoable).
    void loadOne(int scene, int track, const fs::path& file, bool slices)
    {
        auto& tracks = host()->tracks();
        auto roots = library().roots();
        roots.bundle = tracks.roots().bundle;
        tracks.setRoots(std::move(roots));
        auto ticket = std::make_shared<LoadTicket>();
        ticket->owner = weak_from_this();
        ++pendingLoads;
        tracks.loadFile(base::SceneIndex {scene}, base::TrackIndex {track}, file, base::kEngineRate,
                        [ticket, slices, name = file.filename().string(), generation = sh.bus().generation()](
                            base::SceneIndex s, base::TrackIndex t, base::Result<lib::SampleHandle> r,
                            const lib::LoadInfo& loaded) {
                            auto part = ticket->owner.lock();
                            if (! part || part->sh.bus().generation() != generation ||
                                ! part->sampleTarget(s.value(), t.value()))
                                return;
                            if (! r)
                            {
                                part->fail(name, r.error().message);
                                return;
                            }
                            domain::SampleLoad load;
                            load.ref = part->host()->tracks().refFor(loaded.file, loaded, &part->sh.project());
                            load.frames = r.value() ? r.value()->frames : 0;
                            load.loopStart = loaded.loopStart;
                            const auto& current = part->sh.project().scenes[static_cast<std::size_t>(s.value())]
                                                      .tracks[static_cast<std::size_t>(t.value())].playback;
                            // Cuts belong to the audio. A normal reload of the same content keeps manual edits.
                            const bool changed = current.sample != load.ref.id;
                            load.resetSlices = changed || slices;
                            if ((changed || slices) && current.stretch == model::StretchMode::Off &&
                                syncOnLoad(loaded, load.frames, slices))
                                load.stretch = model::StretchMode::MasterTempo;
                            domain::assignSample(part->sh.bus(), s.value(), t.value(), load);
                        });
    }

    // ---- choosing a file for a plug-in ----
    void showPick(bool shown)
    {
        pickShown = shown;
        if (! shown)
            sh.endPick();
        refreshPick();
    }
    // The rows, title and assigned mark follow sh.pick.
    void refreshPick()
    {
        const bool now = sh.pick.has_value() && pickShown;
        if (now != picking)
        {
            cancelScan();
            picking = now;
            lastTrack = -1;
            rowsDirty = true;
            pickTitle.clear();
            pickOnly.clear();
            if (picking)
            {
                assignPick(sh.pick->current);
                if (! sh.pick->label.empty())
                    pickTitle = "LOAD TO " + upper(sh.pick->label);
                for (const auto& type : sh.pick->types)
                    pickOnly += (pickOnly.empty() ? "" : ", ") + upper(type);
                if (! pickOnly.empty())
                    pickOnly = "Only " + pickOnly + " files load here";
            }
        }
    }
    // Each frame: a choice whose screen never opened ends, and one that ended takes its screen along.
    void followPick()
    {
        refreshPick();
        if (! sh.pick || pickShown)
            pickWait = 0;
        else if (++pickWait > kPickFrames)
            sh.endPick();
        if (! sh.pick && pickShown && sh.ctx.host != nullptr && sh.ctx.host->current().id == "plugin.browse")
            sh.ctx.host->open("track.plugin");
    }
    void assignPick(const fs::path& file)
    {
        sh.pick->current = file;
        pickAssigned = file.empty() || host() == nullptr ? std::string {} : library().aliasPathOf(file).value_or("");
    }
    static std::string upper(std::string text)
    {
        for (auto& c : text)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return text;
    }
    bool takes(const Node& n) const
    {
        if (! picking || ! sh.pick || sh.pick->types.empty())
            return true;
        const auto type = upper(n.file.extension().string());
        return std::ranges::any_of(sh.pick->types, [&](const auto& t) { return type == "." + upper(t); });
    }
    bool loadPick(int row)
    {
        if (! picking || ! sh.pick || ! validRow(row))
            return false;
        const auto& n = nodes[static_cast<std::size_t>(row)];
        if (n.folder || n.message || ! n.readable || ! takes(n))
            return false;
        host()->preview().stop();
        const auto file = n.file;
        std::string why;
        if (sh.pick->load(file, why))
            assignPick(file);
        else
            fail(file.filename().string(), why.empty() ? "The plug-in cannot use this file." : why);
        return true;
    }

    bool isDeck(int scene, int track) const
    {
        return sh.project().scenes[static_cast<std::size_t>(scene)].tracks[static_cast<std::size_t>(track)].type ==
               model::TrackType::Deck;
    }

    bool line(int track) const
    {
        return base::deckIndex(track) && sh.ctx.engine && sh.ctx.engine->engine().lineInput().route == track + 1;
    }

    bool locked(int scene, int track) const
    {
        if (! sh.ctx.decks || (sh.ctx.settings && sh.ctx.settings->get("deck.loadLock", 0) < 0.5f))
            return false;
        const auto state = sh.ctx.decks->status(scene, track);
        return state.playing || state.waiting || state.cueing;
    }

    bool canReplace(int scene, int track)
    {
        if (! isDeck(scene, track) || ! sh.ctx.decks)
            return false;
        const bool input = line(track);
        if (! input && ! locked(scene, track))
            return true;
        if (sh.ctx.host)
            sh.ctx.host->showToast(input ? "Switch IN 1-2 back to a deck first"
                                         : "Pause deck " + std::to_string(track + 1) + " first. Load lock is on");
        return false;
    }

    bool load(int track, int row, int to)
    {
        if (! validRow(row) || (sh.ctx.decks && ! base::deckIndex(track)))
            return false;
        const auto& n = nodes[static_cast<std::size_t>(row)];
        if (n.folder || n.message || ! n.readable)
            return false;
        const int scene = sh.scene(), t0 = track & (base::kTracks - 1);
        if (isDeck(scene, t0))
        {
            if (! canReplace(scene, t0))
                return false;
            host()->preview().stop();
            sh.ctx.decks->load(scene, t0, n.file,
                               [owner = weak_from_this(), name = n.file.filename().string()](const base::Error& why) {
                                   if (const auto part = owner.lock())
                                       part->fail(name, why.message);
                               },
                               [owner = weak_from_this()](int s, int t) {
                                   const auto part = owner.lock();
                                   return part && part->canReplace(s, t);
                               });
            return true;
        }
        if (! sampleTarget(scene, t0))
            return false;
        host()->preview().stop();
        loadingRow = row;
        loadingScene = scene;
        loadingTrack = t0;
        if (to != kFolderToTracks)
        {
            loadOne(scene, t0, n.file, to == kToSlices);
            return true;
        }
        // FOLDER → TRACKS: the row's folder's loadable files onto this track and the ones after it.
        int first = row;
        while (first > 0 && nodes[static_cast<std::size_t>(first - 1)].level >= n.level)
            --first;
        int t = t0;
        for (int i = first; i < static_cast<int>(nodes.size()) && t < base::kDecks; ++i)
        {
            const auto& m = nodes[static_cast<std::size_t>(i)];
            if (m.level < n.level)
                break;
            if (m.level == n.level && ! m.folder && ! m.message && m.readable &&
                (query.empty() || m.file.parent_path() == n.file.parent_path()))
            {
                while (t < base::kDecks && ! sampleTarget(scene, t))
                    ++t;
                if (t < base::kDecks)
                    loadOne(scene, t++, m.file, false);
            }
        }
        return true;
    }

    bool rename(int row)
    {
        if (! validRow(row) || pendingLoads != 0 || ! sh.ctx.nameSample)
            return false;
        const auto& node = nodes[static_cast<std::size_t>(row)];
        if (node.folder || node.message || (manual && node.file == manual->file))
            return false;
        host()->preview().stop();
        return sh.ctx.nameSample({node.file, false, {}, {}});
    }

    void moved(const fs::path& source, const fs::path& target)
    {
        if (std::string why; picking && sh.pick && sh.pick->current == source && sh.pick->load(target, why))
            assignPick(target);
        cancelScan();
        recent.clear();
        const auto alias = library().aliasPathOf(target);
        for (auto& node : nodes)
            if (! node.folder && node.file == source)
            {
                if (! query.empty())
                {
                    search(query, alias.value_or(""));
                }
                else if (alias && source.parent_path() == target.parent_path())
                {
                    node.file = target;
                    node.alias = *alias;
                    node.name = target.filename().string();
                    // The stamp includes the path. Keep the row visible while a
                    // worker refreshes its identity for counts and later edits.
                    node.stamp = 0;
                    node.identified = false;
                    reorder();
                    validateOpenFolders();
                }
                else
                    restore(treeState(), focus);
                return;
            }
    }

    bool trash(int row)
    {
        if (! validRow(row) || pendingLoads != 0 || ! sh.ctx.trashSample)
            return false;
        const auto& node = nodes[static_cast<std::size_t>(row)];
        if (node.folder || node.message || (manual && node.file == manual->file))
            return false;
        const auto file = node.file;
        host()->preview().stop();
        if (picking && sh.pick && sh.pick->current == file)
        {
            sh.toast("The plug-in uses this file");
            return false;
        }
        return sh.ctx.trashSample(file, [weak = weak_from_this(), file] {
            if (auto part = weak.lock())
            {
                part->cancelScan();
                part->recent.clear();
                if (! part->query.empty())
                    part->search(part->query);
                else
                {
                    part->rowsDirty = true;
                    std::erase_if(part->nodes, [&file](const Node& item) { return ! item.folder && item.file == file; });
                    for (auto& folder : part->nodes)
                        if (folder.folder && folder.file == file.parent_path())
                            folder.count.reset();
                    part->focusRow(-1);
                    part->view.focusRow = -1;
                    ++part->view.focusSerial;
                }
            }
        });
    }

    bool chop(int row)
    {
        if (! validRow(row) || ! sh.ctx.openChop)
            return false;
        const auto& node = nodes[static_cast<std::size_t>(row)];
        if (node.folder || node.message || ! node.readable)
            return false;
        host()->preview().stop();
        return sh.ctx.openChop(node.file);
    }

    int nodeAt(int row) const noexcept
    {
        if (! view.harmonicKey)
            return row;
        return row >= 0 && row < static_cast<int>(visible.size()) ? visible[static_cast<std::size_t>(row)] : -1;
    }

    int displayed(int node) const noexcept
    {
        if (! view.harmonicKey || node < 0)
            return node;
        const auto it = std::lower_bound(visible.begin(), visible.end(), node);
        return it == visible.end() || *it != node ? -1 : static_cast<int>(it - visible.begin());
    }

    std::string matchAlias;
    bool matchSelected(std::string_view alias)
    {
        const int at = find(alias);
        if (picking || ! validRow(at))
            return false;
        const auto& selected = nodes[static_cast<std::size_t>(at)];
        if (! selected.music || ! selected.readable)
            return false;
        matchAlias = selected.alias;
        followMatch();
        return true;
    }

    void followMatch()
    {
        view.checkingSelected = false;
        if (matchAlias.empty())
            return;
        const int at = find(matchAlias);
        if (! validRow(at) || picking)
        {
            matchAlias.clear();
            return;
        }
        const auto& n = nodes[static_cast<std::size_t>(at)];
        if (n.music && n.music->key)
        {
            harmonic(n.music->key);
            return;
        }
        if (! n.music || n.music->checked || ! n.readable || ! host()->workers().threads())
        {
            matchAlias.clear();
            if (sh.ctx.host)
                sh.ctx.host->showToast("No reliable key. Try ANALYZE.");
            return;
        }
        view.checkingSelected = true;
        host()->songCards().measure(n.file, n.music, SongCards::Priority::Focus, [weak = weak_from_this()] {
            if (auto self = weak.lock(); self && self->sh.ctx.host)
                self->sh.ctx.host->requestRedraw();
        });
    }

    bool harmonic(int key)
    {
        if (key < 0 || key > 24 || (key && picking))
            return false;
        matchAlias.clear();
        view.checkingSelected = false;
        if (view.harmonicKey != key)
        {
            view.harmonicKey = static_cast<std::uint8_t>(key);
            rowsDirty = true;
            ++view.focusSerial;
        }
        return true;
    }

    void rebuildRows(const std::string& assigned)
    {
        view.assignedMusic = nullptr;
        visible.clear();
        rows.clear();
        info.clear();
        rows.reserve(nodes.size());
        info.reserve(nodes.size());
        int firstMatch = -1;
        for (std::size_t i = 0; i < nodes.size(); ++i)
        {
            const auto& n = nodes[i];
            if (! assigned.empty() && n.alias == assigned)
                view.assignedMusic = n.music.get();
            if (view.harmonicKey)
            {
                if (! n.folder && ! n.message)
                {
                    if (! n.music || ! n.music->compatibleWith(view.harmonicKey))
                        continue;
                    if (firstMatch < 0)
                        firstMatch = static_cast<int>(i);
                }
                visible.push_back(static_cast<int>(i));
            }
            auto& r = rows.emplace_back();
            r.level = n.level;
            r.kind = n.message ? Row::Kind::Message
                     : n.folder ? (n.open ? Row::Kind::OpenFolder : Row::Kind::ClosedFolder)
                                : Row::Kind::File;
            r.name = n.name;
            r.alias = n.alias;
            r.seconds = n.seconds;
            if (! picking)
            {
                r.music = n.music.get();
                r.plays = n.plays;
                r.played = n.played;
            }
            if (! query.empty() && ! n.message)
                r.value = std::string_view(n.alias).substr(0, n.alias.rfind('/'));
            const bool internal = n.alias.starts_with(kInternalAlias); // the unit's disk: not a USB volume
            r.usb = n.removable && ! internal;
            // The tree root's locations carry v1's badge: "Samples [INTERNAL]", "Samples [USB]" (addendum p.80).
            if (n.level == 0 && n.folder && ! n.message)
                r.badge = internal ? std::string_view("INTERNAL") : n.removable ? std::string_view("USB") : std::string_view {};
            r.assigned = ! n.folder && ! assigned.empty() && n.alias == assigned;
            const bool file = ! n.folder && ! n.message;
            const bool otherType = file && ! takes(n);
            r.disabled = ! n.readable || otherType;
            info.push_back({file && ! r.disabled, n.seconds, otherType});
        }
        if (view.harmonicKey)
        {
            if (firstMatch < 0)
            {
                auto& message = rows.emplace_back();
                message.kind = Row::Kind::Message;
                message.name = view.analysing ? "Checking keys..." : "No compatible songs";
                info.emplace_back();
            }
            if (displayed(focus) < 0)
                focusRow(firstMatch >= 0 ? firstMatch : nodeAt(0));
            ++view.focusSerial;
        }
        view.rows = rows;
        view.info = info;
        rowAssignment = assigned;
        rowsDirty = false;
    }

    // Sort tagged rows immediately. Missing values are filled one song at a time, then
    // commit one final ordering so a scrolling target does not jump on every completion.
    std::size_t cursor = 0;
    bool waitingForSort = false;
    void identify(const Node& node)
    {
        if (active || readingDetails || ! host()->workers().threads() || ! host()->workers().idle() ||
            host()->songCards().analysisHeld() ||
            host()->preview().suspended())
            return;
        readingDetails = true;
        const auto done = std::make_shared<bool>(false);
        const std::weak_ptr<base::SongTags> row = node.music;
        host()->workers().run([index = host()->songCards().index(), file = node.file, stamp = node.stamp, done, row] {
            *done = index->restoreHistory(file, stamp, [&] { return row.expired(); });
        }, [weak = weak_from_this(), alias = node.alias, done, row] {
            if (auto self = weak.lock())
            {
                self->readingDetails = false;
                const int at = self->find(alias);
                if (*done && self->validRow(at))
                {
                    auto& n = self->nodes[static_cast<std::size_t>(at)];
                    if (n.music == row.lock())
                        n.identified = true;
                }
                if (self->sh.ctx.host)
                    self->sh.ctx.host->requestRedraw();
            }
        });
    }

    void followSort()
    {
        view.analysing = false;
        view.analysisHeld = false;
        const bool byPlays = base::playOrder(sort) && sh.ctx.decks && sh.ctx.decks->songs();
        const bool needed = base::musicOrder(sort) || view.harmonicKey || byPlays;
        if (rowsDirty || ! needed || picking)
            cursor = 0;
        if (! needed || picking)
            waitingForSort = false;
        if (! needed || picking || ! host()->workers().threads())
            return;
        const bool byTempo = base::tempoOrder(sort);
        while (cursor < nodes.size())
        {
            const auto& n = nodes[cursor];
            if (byPlays && n.readable && n.music && ! n.identified && n.stamp)
            {
                identify(n);
                return;
            }
            if ((! byPlays || view.harmonicKey) && n.readable && n.music && ! n.music->complete() &&
                ((byTempo && ! n.music->tempo) || ((! byTempo || view.harmonicKey) && ! n.music->key)))
            {
                view.analysing = waitingForSort = true;
                view.analysisHeld = host()->songCards().analysisHeld();
                host()->songCards().measure(n.file, n.music, SongCards::Priority::Sort, [weak = weak_from_this()] {
                    if (auto part = weak.lock(); part && part->sh.ctx.host)
                        part->sh.ctx.host->requestRedraw();
                });
                return;
            }
            ++cursor;
        }
        if (std::exchange(waitingForSort, false))
        {
            if (base::musicOrder(sort))
                reorder();
            else
                rowsDirty = true;
        }
    }

    const gui::screens::BrowseView* fill()
    {
        if (host() == nullptr)
            return nullptr;
        if (revision != library().revision() && (! active || active->revision != library().revision()))
        {
            cancelScan();
            cancelAnalysis();
            recent.clear();
            folderTree = {};
            values[kFilterType] = 0;
            title.clear();
            query.clear();
            lastTrack = -1;
            loadingRow = -1;
            host()->preview().stop();
            roots();
            focusRow(0);
            ++view.focusSerial;
        }
        else if (nodes.empty())
            roots();
        if (picking)
            harmonic(0);
        if (validRow(focus) && ! picking)
            requestDetails(nodes[static_cast<std::size_t>(focus)]);
        if (! picking && sh.ctx.decks && sh.ctx.decks->songs())
        {
            const auto disk = sh.ctx.decks->songs()->index();
            if (const auto now = disk->revision(); now != history)
            {
                history = now;
                bool changed = false;
                for (auto& n : nodes)
                    changed |= historyOf(n, *disk);
                if (changed && (base::playOrder(sort) || base::musicOrder(sort)))
                    reorder();
                rowsDirty |= changed;
            }
        }
        followMatch();
        followSort();
        view.query = query;
        const auto assigned = assignedPath(sh.scene(), sh.track());
        if (rowsDirty || assigned != rowAssignment)
            rebuildRows(assigned);
        view.focusRow = displayed(focus);
        view.title = picking && title.empty() ? pickTitle : title;
        view.onlyTypes = pickOnly;
        view.freeSpace = active ? std::string_view(active->status) : std::string_view(freeSpace);
        view.assignedEmpty = assigned.empty();
        view.mediaRevision = library().revision();
        view.deckTargets = 0;
        for (int t = 0; t < base::kDecks; ++t)
            if (isDeck(sh.scene(), t) && ! line(t))
                view.deckTargets |= 1u << t;
        view.deck = ! picking && isDeck(sh.scene(), sh.track());
        view.line = ! picking && line(sh.track());
        view.sample = ! picking && sampleTarget(sh.scene(), sh.track());
        view.locked = view.deck && ! view.line && locked(sh.scene(), sh.track());
        view.canRename = static_cast<bool>(sh.ctx.nameSample) && pendingLoads == 0;
        view.canTrash = static_cast<bool>(sh.ctx.trashSample) && pendingLoads == 0;
        const auto& pv = host()->preview();
        view.offline = pv.suspended();
        view.analysisPercent = manual ? std::clamp(static_cast<int>(manual->fraction.load(std::memory_order_relaxed) * 100),
                                                   0, 99) : -1;
        view.analysisName = manual ? std::string_view(manual->title) : std::string_view {};
        view.analysisAlias = manual ? std::string_view(manual->alias) : std::string_view {};
        if (manual)
        {
            view.analysisHeld = host()->songCards().analysisHeld();
            const bool scanning = validRow(focus) && nodes[static_cast<std::size_t>(focus)].file == manual->file;
            if (scanning)
                view.canRename = view.canTrash = false;
        }
        view.linkSend = linkSend();
        view.linkState = view.linkSend ? sh.ctx.midi->proDjLink().linkState() : base::LinkState::Off;
        view.paused = validRow(focus) && pv.paused(nodes[static_cast<std::size_t>(focus)].file);
        view.previewing = validRow(focus) && pv.previewing(nodes[static_cast<std::size_t>(focus)].file);
        view.loading = -1;
        view.loadingRow = -1;
        if (loadingTrack >= 0)
        {
            view.loading = host()->tracks().progress(base::SceneIndex {loadingScene}, base::TrackIndex {loadingTrack});
            view.loadingRow = displayed(loadingRow);
        }
        return &view;
    }
};
} // namespace

namespace
{
// The browse.* preferences as a parameter layer (project scope; the values live in the part).
class BrowseKeys final : public gui::ParamSource
{
public:
    explicit BrowseKeys(BrowsePart& p) noexcept : part_(p) {}
    const gui::ColumnSpec* spec(std::string_view key) const override
    {
        const int k = index(key);
        return k < 0 ? nullptr : &kColumns[static_cast<std::size_t>(k)];
    }
    float get(std::string_view key, std::uint16_t) const override
    {
        const int k = index(key);
        return k < 0 ? 0.0f : part_.values[static_cast<std::size_t>(k)];
    }
    void set(std::string_view key, std::uint16_t, float value) override
    {
        const int k = index(key);
        if (k >= 0 && part_.host() != nullptr)
            part_.setting(k, static_cast<int>(std::lround(kColumns[static_cast<std::size_t>(k)].clamp(value))));
    }

private:
    static int index(std::string_view key) noexcept
    {
        for (int k = 0; k < kSettings; ++k)
            if (k != kPreview && k != kSeek && kKeys[static_cast<std::size_t>(k)] == key)
                return k;
        return -1;
    }
    BrowsePart& part_;
};

struct BrowseHolder
{
    explicit BrowseHolder(Shared& sh) : part(std::make_shared<BrowsePart>(sh)), keys(*part) {}
    std::shared_ptr<BrowsePart> part;
    BrowseKeys keys;
};
} // namespace

void registerBrowse(UiRouter& r, Shared& sh)
{
    // The layer must outlive the router: the holder is kept alive by the router's own handlers.
    auto holder = std::make_shared<BrowseHolder>(sh);
    r.addValues(&holder->keys);
    auto part = holder->part;
    sh.ctx.sampleMoved = [weak = std::weak_ptr<BrowsePart>(part)](const auto& from, const auto& to) {
        if (auto browse = weak.lock(); browse && browse->host())
            browse->moved(from, to);
    };
    r.addFrame([holder](double) {
        holder->part->postPreviewControls();
        holder->part->followPick();
    });
    r.addView("browse", [part] { return static_cast<const void*>(part->fill()); });
    auto on = [&r, part](std::string_view id, auto fn) {
        r.addCommand(id, [part, fn](const gui::UiCommand& c) {
            if (part->host() == nullptr)
                return false; // no library: the screen shows "Library not available"
            return fn(*part, c);
        });
    };
    on("browse.resume",
       [](BrowsePart& p, const gui::UiCommand& c)
       {
           p.resume(c.a);
           return true;
       });
    on("browse.open", [](BrowsePart& p, const gui::UiCommand& c) {
        p.harmonic(0); // LOADED FILE must be able to reveal an incompatible song.
        p.open(c.a);
        return true;
    });
    on("browse.match.", [](BrowsePart& p, const gui::UiCommand& c) {
        return p.matchSelected(c.id.substr(std::string_view("browse.match.").size()));
    });
    on("browse.harmonic", [](BrowsePart& p, const gui::UiCommand& c) { return p.harmonic(c.a); });
    auto onRow = [&on](std::string_view id, auto fn) {
        on(id, [fn](BrowsePart& p, gui::UiCommand c) {
            c.a = p.nodeAt(c.a);
            return fn(p, c);
        });
    };
    onRow("browse.focus", [](BrowsePart& p, const gui::UiCommand& c) {
        p.focusRow(c.a);
        return true;
    });
    on("browse.cancelAnalysis", [](BrowsePart& p, const gui::UiCommand&) { return p.cancelAnalysis(); });
    onRow("browse.analyze", [](BrowsePart& p, const gui::UiCommand& c) { return p.analyze(c.a); });
    onRow("browse.preview", [](BrowsePart& p, const gui::UiCommand& c) {
        if (c.a >= 0 && p.host()->preview().suspended())
            return false;
        p.preview(c.a);
        return true;
    });
    onRow("browse.transport", [](BrowsePart& p, const gui::UiCommand& c) {
        if (c.a != p.focus || ! p.validRow(c.a) || ! p.host())
            return false;
        const auto& row = p.nodes[static_cast<std::size_t>(c.a)];
        if (! row.readable || row.folder || row.message || ! p.takes(row))
            return false;
        auto& preview = p.host()->preview();
        if (c.b && c.c > 0) // an explicit start, including a move back to the beginning
            return preview.playFile(row.file, p.linkSend(), c.c == 1 ? -1 : c.c - 1);
        return preview.transport(row.file, c.b != 0, p.linkSend());
    });
    onRow("browse.seek", [](BrowsePart& p, const gui::UiCommand& c) {
        if (c.a != p.focus || ! p.validRow(c.a) || ! p.host())
            return false;
        const auto& row = p.nodes[static_cast<std::size_t>(c.a)];
        return row.readable && ! row.folder && ! row.message && p.takes(row) &&
               p.host()->preview().seekPlaying(row.file, c.b);
    });
    onRow("browse.linkSection", [](BrowsePart& p, const gui::UiCommand& c) {
        if (! p.linkSend() || ! p.validRow(c.a) || ! p.host())
            return false;
        const auto& row = p.nodes[static_cast<std::size_t>(c.a)];
        return c.a == p.focus && c.b >= 0 && ! row.folder && ! row.message && row.readable &&
               p.host()->preview().playFile(row.file, true, c.b);
    });
    onRow("browse.toggle", [](BrowsePart& p, const gui::UiCommand& c) {
        if (! p.validRow(c.a))
            return false;
        if (p.nodes[static_cast<std::size_t>(c.a)].open)
            p.collapse(c.a);
        else
            p.expand(c.a);
        return true;
    });
    on("browse.load", [](BrowsePart& p, const gui::UiCommand& c) { return p.load(c.a, p.nodeAt(c.b), c.c); });
    on("browse.pick", [](BrowsePart& p, const gui::UiCommand& c) {
        p.showPick(c.a != 0);
        return true;
    });
    onRow("browse.loadPick", [](BrowsePart& p, const gui::UiCommand& c) { return p.loadPick(c.a); });
    onRow("browse.rename", [](BrowsePart& p, const gui::UiCommand& c) { return p.rename(c.a); });
    onRow("browse.trash", [](BrowsePart& p, const gui::UiCommand& c) { return p.trash(c.a); });
    onRow("browse.chop", [](BrowsePart& p, const gui::UiCommand& c) { return p.chop(c.a); });
    on("browse.unload", [](BrowsePart& p, const gui::UiCommand& c) {
        if (p.sh.ctx.decks && ! base::deckIndex(c.a))
            return false;
        const int scene = p.sh.scene(), track = c.a & (base::kTracks - 1);
        if (p.isDeck(scene, track))
            return p.canReplace(scene, track) && p.sh.ctx.decks->unload(scene, track);
        return p.sampleTarget(scene, track) && domain::unloadSample(p.sh.bus(), scene, track);
    });
    on("browse.setting", [](BrowsePart& p, const gui::UiCommand& c) {
        if (c.a == kPreview || c.a == kSeek)
            return false;
        p.setting(c.a, c.b);
        return true;
    });
    // The search dialog's GO: the text is the id's tail ("browse.search.kick"); empty = back to FOLDER.
    on("browse.search.", [](BrowsePart& p, const gui::UiCommand& c) {
        const auto text = c.id.substr(std::string_view("browse.search.").size());
        if (text.empty())
        {
            p.setting(kFilterType, 0);
            return true;
        }
        p.search(std::string(text));
        return true;
    });
}
} // namespace app::track
