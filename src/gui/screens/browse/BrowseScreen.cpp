// BROWSE (07-ui-design/screens/browse.md; UI-310…315, UI-346, UID-675…686; v1 ui/screens/browse). Template
// rail+content with the compact five-item rail, context bar trackContext. ListTable tree of the library's locations
// (virtualised, 6 rows); push on a folder expands / collapses, push on a file loads it onto the selected track (inline
// progress, never blocking, UID-686); SHIFT + turn jumps folder to folder, a screenful of them at a time where they
// follow each other (LIB-017, gui/core/FastScroll.h); PREVIEW auditions the selected song; the assigned file is
// accent with ✓; USB marks removable files; UNLOAD acts at once with a toast, undoable (UID-683). SEARCH
// opens the search dialog. The BACK key goes up a folder (closes the focused row's folder, or the open folder under
// the focus; a search goes back to FOLDER) and leaves the screen only from the closed roots; the context bar's BACK
// button leaves to the TRACK MENU at once.
// The compact rail is the shell's; every item runs this screen's action (RailOwner: SEARCH, PREVIEW,
// SETTING popup, ASSIGNED SAMPLE, UNLOAD) and its state (value, on, disabled).
// The same body is "plugin.browse": the selected track's plug-in asked for a file (org.sixteen.sample-menu/1). A push
// loads the file into the plug-in, LOAD TO and UNLOAD TRACK are gone, pads keep the selected track, and BACK returns
// to the PLUGIN page.
// v1 drove the library itself (m1::BrowseSource, async lists); here the domain's library adapter keeps the tree in the
// "browse" view (BrowseView.h) and the screen asks with UiCommands (browse/Commands.md).
// The browse.* preferences (SEARCH, SORT, PREVIEW, PREVIEW VOLUME, LOAD TO, PREVIEW SEEK) have no catalogue
// row: screen-local columns, read through the ParamSource when it knows the key, else kept here with v1's defaults.
#include "gui/screens/browse/BrowseView.h"
#include "base/Limits.h"

#include "base/FileOrder.h"
#include "gui/core/FastScroll.h"
#include "gui/core/Layout.h"
#include "gui/widgets/BrowseScroll.h"
#include "gui/core/Owners.h"
#include "gui/core/Touch.h"
#include "gui/core/UiState.h"
#include "gui/screens/Screens.h"
#include "gui/widgets/Button.h"
#include "gui/widgets/LoadingWave.h"
#include "gui/widgets/ParamColumn.h"
#include "gui/widgets/RailItem.h"
#include "gui/widgets/TrackTile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace gui::screens
{
namespace
{
namespace L = layout;
using Kind = hal::ControlEvent::Kind;
constexpr RectF kLinkSeek{438, 152, 300, ListTable::kSort.h};
static_assert(kLinkSeek.x + kLinkSeek.w < ListTable::kDivider);

std::string_view linkLabel(base::LinkState state)
{
    using State = base::LinkState;
    switch (state)
    {
    case State::Preview:
        return "SENDING";
    case State::Ready:
        return "READY";
    case State::NoSlot:
        return "NO FREE ID";
    case State::Negotiating:
        return "WAIT CLOCK";
    case State::MixerOff:
        return "MIXER CUE OFF";
    case State::Unavailable:
        return "UNAVAILABLE";
    default:
        return "WAIT MIXER";
    }
}

// The strip's settings (v1 core/params/catalogue/library.cpp).
enum Setting : int
{
    kFilterType,
    kSort,
    kPreview,
    kPreviewVolume,
    kLoadTo,
    kSeek,
    kSettings
};
constexpr std::array<std::string_view, kSettings> kSettingKeys = {
    {"browse.filterType", "browse.sort", "browse.preview", "browse.previewVolume", "browse.loadTo", "browse.seek"}};
constexpr std::array<float, kSettings> kSettingDefaults = {{0, 0, 0, 50, 0, 0}};

constexpr std::string_view kFilterLabels[] = {"FOLDER", "RESULTS"};
constexpr std::string_view kPreviewLabels[] = {"PAUSED", "PLAYING"};
constexpr std::string_view kLoadToLabels[] = {"TRACK", "SLICES", "FOLDER \xE2\x86\x92 TRACKS"};

template <std::size_t N> int formatLabel(const std::string_view (&labels)[N], float v, char* buf, int n) noexcept
{
    const auto i = static_cast<std::size_t>(std::clamp(static_cast<int>(std::lround(v)), 0, static_cast<int>(N) - 1));
    return std::snprintf(buf, static_cast<std::size_t>(n > 0 ? n : 0), "%.*s", static_cast<int>(labels[i].size()),
                         labels[i].data());
}
int formatFilter(const void*, float v, char* buf, int n) noexcept
{
    return formatLabel(kFilterLabels, v, buf, n);
}
int formatSort(const void*, float v, char* buf, int n) noexcept
{
    return formatLabel(base::kFileOrderLabels, v, buf, n);
}
int formatPreview(const void*, float v, char* buf, int n) noexcept
{
    return formatLabel(kPreviewLabels, v, buf, n);
}
int formatLoadTo(const void*, float v, char* buf, int n) noexcept
{
    return formatLabel(kLoadToLabels, v, buf, n);
}
int formatInteger(const void*, float v, char* buf, int n) noexcept
{
    return std::snprintf(buf, static_cast<std::size_t>(n > 0 ? n : 0), "%ld", std::lround(v));
}
int formatSeek(const void*, float position, char* buf, int n) noexcept
{
    return std::snprintf(buf, static_cast<std::size_t>(std::max(0, n)), "%.1f%%", static_cast<double>(position) / 10);
}

ColumnSpec column(std::string_view label, ColumnSpec::Kind kind, float maxValue,
                  int (*format)(const void*, float, char*, int) noexcept)
{
    ColumnSpec c;
    c.label = label;
    c.kind = kind;
    c.minValue = 0;
    c.maxValue = maxValue;
    c.format = format;
    return c;
}
const std::array<ColumnSpec, kSettings> kColumns = {{
    column("SEARCH", ColumnSpec::Kind::Enum, 1, &formatFilter),
    column("SORT", ColumnSpec::Kind::Enum, static_cast<float>(base::kLastFileOrder), &formatSort),
    column("PREVIEW", ColumnSpec::Kind::Enum, 1, &formatPreview),
    column("PREVIEW VOLUME", ColumnSpec::Kind::Integer, 127, &formatInteger),
    column("LOAD TO", ColumnSpec::Kind::Enum, 2, &formatLoadTo),
    column("PREVIEW SEEK", ColumnSpec::Kind::Continuous, 999, &formatSeek),
}};

const auto kHarmonic = column("HARMONIC FILTER", ColumnSpec::Kind::Enum, 24, &formatInteger);
const auto kDeckTarget = column("LOAD DECK", ColumnSpec::Kind::Enum, base::kDecks - 1, &formatInteger);
constexpr int kRailFilter = 0, kRailPreview = 1, kRailAnalyze = 2, kRailAssigned = 3, kRailUnload = 4;

constexpr std::string_view kPluginBrowse = "plugin.browse";

class BrowseBody final : public Widget, public RailOwner, public StripOwner, public LeaveGuard, public SelectionKeeper
{
public:
    BrowseBody(const BodyArgs& a, bool forPlugin) : host_(a.host), forPlugin_(forPlugin)
    {
        settings_ = kSettingDefaults;
        if (host_ != nullptr && forPlugin_)
            host_->command({"browse.pick", 1, 0, 0});
        if (host_ != nullptr)
            host_->command({"browse.resume", host_->state().selectedTrack - 1, 0, 0}); // the roots, LIB-018 on entry
    }
    ~BrowseBody() override
    {
        if (host_ != nullptr && previewRow_ >= 0)
            host_->command({"browse.preview", -1, 0, 0}); // leaving stops the preview
        if (host_ != nullptr && forPlugin_)
            host_->command({"browse.pick", 0, 0, 0});
    }
    RectF bounds() const noexcept override { return {16, L::contentTop, 1248, L::columnTop - L::contentTop}; }

    void build(DrawList& dl, const UiContext& ctx) const override
    {
        if (host_ == nullptr)
            return;
        const auto* v = const_cast<BrowseBody*>(this)->sync();
        static_assert(ListTable::kRowY0 + ListTable::kRowH * ListTable::kVisible == L::columnTop);
        ListTableModel m;
        m.title = v != nullptr && ! v->title.empty() ? v->title : std::string_view("FOLDER");
        FixedText<32> destination;
        if (v && ! forPlugin_)
        {
            m.musicColumns = true;
            m.song = v->song;
            m.scan = {v->analysisAlias, v->analysisHeld};
            if (v->title.empty() && ! v->linkSend)
            {
                if (v->sample)
                    destination.format("LOAD SAMPLE %d", host_->state().selectedTrack);
                else if (v->deck && ! v->line)
                    destination.format("LOAD DECK %d", host_->state().selectedTrack);
                else
                    destination.set("PREVIEW ONLY");
                m.title = destination.view();
                m.monitor = "PHONES";
            }
        }
        const auto sort = base::fileOrder(static_cast<int>(std::lround(setting(kSort))));
        m.sortable = v != nullptr;
        m.sort = base::kFileOrderLabels[static_cast<std::size_t>(sort)];
        m.freeSpace = v != nullptr ? v->freeSpace : std::string_view {};
        m.rows = v != nullptr ? v->rows : std::span<const TreeRowModel>(&kUnavailable, 1);
        touch_.frame(ctx.nowMs, first_);
        m.first = first_;
        m.rowOffset = touch_.offset();
        m.focused = focus_;
        drawnOffline_ = v && v->offline;
        drawnPercent_ = v ? v->analysisPercent : -1;
        drawnPaused_ = v && v->paused;
        drawnPreview_ = m.previewing = v != nullptr && v->previewing;
        m.loading = v != nullptr ? v->loading : -1.0f;
        m.loadingRow = v != nullptr ? v->loadingRow : -1;
        drawnProgress_ = m.loading;
        if (v != nullptr)
            m.folderCount = v->folderCount;
        drawnAnalysis_ = v && v->analysing;
        drawnHeld_ = v && v->analysisHeld;
        if (drawnPaused_)
            m.freeSpace = "PAUSED";
        else if (drawnAnalysis_)
            m.freeSpace = drawnHeld_ ? "SCAN PAUSED" : "ANALYSING";
        if (m.loading >= 0)
            m.freeSpace = "LOADING";
        drawnLink_ = v ? v->linkState : base::LinkState::Off;
        const bool sending = ! forPlugin_ && v && v->linkSend && m.loading < 0;
        drawnLocked_ = v && v->locked;
        if (! sending && drawnLocked_ && m.loading < 0)
            m.freeSpace = "DECK LOCKED";
        if (sending)
        {
            m.linkSend = true;
            m.title = "LINK SEND";
            m.freeSpace = drawnPaused_ && drawnLink_ == base::LinkState::Preview ? "PAUSED" : linkLabel(drawnLink_);
        }
        FixedText<256> running;
        if (v && drawnOffline_ && ! forPlugin_ && ! sending && m.loading < 0)
        {
            m.monitor = "PREVIEW OFF";
            char songName[160];
            const auto shortName = TrackTile::middleTruncate(v->analysisName, 166, TextStyleId::Label,
                                                             ctx.measure, songName, sizeof songName);
            running.format("%s   %.*s", drawnHeld_ ? "SCAN PAUSED" : "ANALYZING",
                           static_cast<int>(shortName.size()), shortName.data());
            m.freeSpace = running.view();
        }
        auto table = ctx;
        table.scrollNames = ctx.scrollNames && ! forPlugin_ && ! host_->state().reduceMotion;
        ListTable::draw(dl, table, m);
        if (sending)
        {
            const auto& p = ctx.palette;
            const bool ready = previewRow_ >= 0 && selectionVisible();
            dl.fill(kLinkSeek, p.surface1, 5);
            if (ready)
                dl.fill({kLinkSeek.x + (kLinkSeek.w - 6) * static_cast<float>(seek_) / 1000, 155, 6, kLinkSeek.h - 6}, p.accent, 2);
            FixedText<36> label;
            label.format("TAP TO SEEK   %d%%", seek_ / 10);
            dl.text(kLinkSeek.x + kLinkSeek.w / 2, CapMid{184}, Align::Centre, TextStyleId::Label,
                    ready ? p.text1 : p.text3, ready ? label.view() : "SELECT A TRACK TO PREVIEW");
        }
        if (m.loading >= 0)
        {
            const float right = m.musicColumns ? ListTable::kDivider : ListTable::kSort.x;
            wave_.draw(dl, ctx.palette, ctx.nowMs, host_->state().reduceMotion, {right - 100, 165, 84, 38});
        }
    }

    bool dirty(double nowMs) const override
    {
        const auto* v = view();
        return v != nullptr && (touch_.animating() || v->previewing != drawnPreview_ ||
                                v->paused != drawnPaused_ || v->offline != drawnOffline_ ||
                                v->analysisPercent != drawnPercent_ ||
                                v->linkState != drawnLink_ || v->locked != drawnLocked_ ||
                                v->analysing != drawnAnalysis_ || v->analysisHeld != drawnHeld_ ||
                                v->focusSerial != focusSerial_ || v->loading != drawnProgress_ ||
                                (v->loading >= 0 && wave_.dirty(nowMs)));
    }

    bool handle(const hal::ControlEvent& e, UiContext& ctx) override
    {
        if (host_ == nullptr)
            return false;
        const auto* v = sync();
        if (e.control == hal::Control::Selector && e.kind == Kind::Turn)
        {
            if (host_->state().shift)
                moveFast(e.value);
            else
                setFocus(focus_ + e.value);
            return true;
        }
        if (e.control == hal::Control::SelectorPush && e.kind == Kind::Press)
        {
            if (touch_.moving() || ! selectionVisible())
                setFocus(first_);
            else
                activate(focus_);
            return true;
        }
        if (! touch::isTouch(e))
            return false;
        const float x = touch::x(e), y = touch::y(e);
        if (e.value == touch::kDown && contains(kLinkSeek, x, y) && previewRow_ >= 0 && selectionVisible())
        {
            if (! forPlugin_ && v && v->linkSend && v->loading < 0)
            {
                touch_.cancel();
                const int pos = std::clamp(static_cast<int>(1000 * (x - kLinkSeek.x) / kLinkSeek.w), 0, 999);
                if (host_->command({"browse.linkSection", previewRow_, pos}))
                {
                    seek_ = pos;
                    moved_ = false;
                }
                return true;
            }
        }
        if (e.value == touch::kDown && v && contains(forPlugin_ ? ListTable::kSort : ListTable::kMusicSort, x, y))
        {
            touch_.cancel();
            ListRequest request;
            request.title = "SORT FILES";
            request.current = static_cast<int>(std::lround(setting(kSort)));
            for (const auto label : base::kFileOrderChoices)
                request.items.push_back({label, {}, {}, static_cast<int>(request.items.size())});
            request.onChoose = [this](int index, const ListItem&) {
                setSetting(kSort, static_cast<float>(index));
                sync();
            };
            host_->showList(std::move(request));
            return true;
        }
        const int count = v ? static_cast<int>(v->rows.size()) : 0;
        const bool stopOnDrag = ! touch_.moving() && v && (v->previewing || v->paused);
        if (touch_.handle(e, ctx.nowMs, host_->state().reduceMotion, count, first_, [this](int row, bool sameRow) {
                // Allow a tap to stray across a divider when selecting, but never load across one.
                if (row != focus_)
                    setFocus(row, false);
                else if (sameRow)
                    activate(row);
            }))
        {
            if (stopOnDrag && touch_.moving())
                host_->command({"browse.preview", -1});
            return true;
        }
        return contains(bounds(), x, y);
    }

    // Return the selector to the song list immediately after an action such as PREVIEW.
    bool railActivationKeepsFocus() const override { return false; }

    // --- RailOwner: every item is this screen's action ---
    bool railActivate(int index, const RailItemSpec&, float, float) override
    {
        if (host_ == nullptr)
            return false;
        railAction(index);
        return true;
    }
    void railState(int index, const RailItemSpec&, RailItemState& st) const override
    {
        if (host_ == nullptr)
            return;
        const auto* v = view();
        const bool empty = v == nullptr || v->assignedEmpty;
        switch (index)
        {
        case kRailFilter:
            st.on = filterText();
            break;
        case kRailPreview:
            st.disabled = ! selectionVisible() || ! loadable(focus_) || (v && v->offline);
            st.transport = true;
            st.on = v && v->previewing;
            break;
        case kRailAnalyze:
            st.cancelProgress = v && ! forPlugin_ ? v->analysisPercent : -1;
            st.disabled = st.cancelProgress < 0 &&
                          (forPlugin_ || ! v || v->offline || ! selectionVisible() || ! loadable(focus_));
            break;
        case kRailAssigned:
            st.disabled = empty || filterText();
            break;
        case kRailUnload:
            st.disabled = empty && ! canTrash(v) && ! canRename(v);
            break;
        default:
            break;
        }
    }

    // --- StripOwner: the browse.* columns ---
    void stripTap(std::string_view id) override
    {
        if (id == "browse.filterType" && host_)
        {
            host_->open("browse.filterType");
            return;
        }
        if (id != "browse.harmonic" || forPlugin_ || ! host_)
            return;
        const auto* v = view();
        if (! v)
            return;
        ListRequest request;
        request.title = "HARMONIC FILTER";
        request.touchScroll = true;
        request.items.push_back({"SHOW ALL SONGS", {}, {}, 0, true, "OFF"});
        const auto* selected = selectionVisible() && loadable(focus_) ?
            v->rows[static_cast<std::size_t>(focus_)].music : nullptr;
        const auto addMatch = [&](std::string_view label, const base::SongTags* tags) {
            if (tags && tags->key)
                request.items.push_back({label, {}, {}, tags->key, true, tags->keyName()});
        };
        const std::string reference = selected ? std::string(v->rows[static_cast<std::size_t>(focus_)].alias) : "";
        request.items.push_back({"SELECTED TRACK", {}, {}, -1, selected != nullptr,
                                 ! selected ? "PICK A SONG" : selected->key ? selected->keyName() : "CHECK KEY"});
        if (v->deck && ! v->line)
            addMatch("MATCH LOADED DECK", v->assignedMusic);
        // Pitch names are ordered like the wheel, starting with 1A and 1B.
        constexpr std::string_view names[] = {"Ab minor", "B major", "Eb minor", "F# major",
            "Bb minor", "Db major", "F minor", "Ab major", "C minor", "Eb major", "G minor", "Bb major",
            "D minor", "F major", "A minor", "C major", "E minor", "G major", "B minor", "D major",
            "F# minor", "A major", "C# minor", "E major"};
        request.current = 0;
        request.focus = 0;
        for (std::uint8_t key = 1; key <= std::size(names); ++key)
        {
            if (key == v->harmonicKey)
                request.current = static_cast<int>(request.items.size());
            request.items.push_back({base::SongTags{0, key}.keyName(), {}, {}, key, true, names[key - 1]});
        }
        request.onChoose = [host = host_, reference](int, const ListItem& item) {
            if (item.value == -1)
                host->command({"browse.match." + reference});
            else
                host->command({"browse.harmonic", item.value});
        };
        host_->showList(std::move(request));
    }

    const ColumnSpec* stripSpec(std::string_view key) const override
    {
        if (key == "browse.harmonic" && ! forPlugin_)
            return &kHarmonic;
        for (int k = 0; k < kSettings; ++k)
            if (key == kSettingKeys[static_cast<std::size_t>(k)])
                return &kColumns[static_cast<std::size_t>(k)];
        return nullptr;
    }
    // Column order is independent of the persisted browse setting IDs.
    int stripSetting(int knob) const noexcept
    {
        constexpr int order[] = {kLoadTo, kFilterType, kSort, kPreview, kPreviewVolume, kSeek};
        return forPlugin_ || knob < 0 || knob >= kSettings ? knob : order[knob];
    }

    void stripColumn(int knob, ParamColumnModel& c) const override
    {
        if (c.spec == &kHarmonic)
        {
            const auto* v = view();
            c.value = v ? static_cast<float>(v->harmonicKey) : 0;
            c.valueText = v && v->checkingSelected ? "CHECKING" :
                v && v->harmonicKey ? base::SongTags{0, v->harmonicKey}.keyName() : "OFF";
            return;
        }
        const int column0 = stripSetting(knob);
        if (column0 < 0 || column0 >= kSettings || c.spec != &kColumns[static_cast<std::size_t>(column0)])
            return;
        if (column0 == kLoadTo && host_ && ! forPlugin_)
            if (const auto* v = view(); v && ! v->sample)
            {
                const int deck = host_->state().selectedTrack;
                auto& text = columnText_[kLoadTo];
                std::snprintf(text.data(), text.size(), "%d%s", deck, v->line ? "  IN 1-2" : v->locked ? "  LOCK" : "");
                c.spec = &kDeckTarget;
                c.value = static_cast<float>(host_->state().deckOrder.slotOf(deck) - 1);
                c.valueText = v->line || v->deck ? text.data() : "PICK DECK";
                return;
            }
        if (column0 == kPreview)
        {
            const auto* v = view();
            c.value = v && v->previewing ? 1.0f : 0.0f;
            c.valueText = c.value ? "PLAYING" : v && v->paused ? "PAUSED" :
                          selectionVisible() && loadable(focus_) ? "READY" : "SELECT";
            return;
        }
        auto& text = columnText_[static_cast<std::size_t>(column0)];
        if (column0 == kSeek)
        {
            c.readOnly = ! selectionVisible() || ! loadable(focus_);
            c.value = static_cast<float>(seek_);
            if (c.readOnly)
            {
                c.valueText = "SELECT";
                return;
            }
            const auto seconds = duration();
            if (seconds > 0)
            {
                const double offset = static_cast<double>(seconds) * seek_ / 1000;
                const int whole = static_cast<int>(offset);
                if (seconds < 60)
                    std::snprintf(text.data(), text.size(), "%.2f s", offset);
                else
                    std::snprintf(text.data(), text.size(), "%d:%02d", whole / 60, whole % 60);
                c.valueText = text.data();
                return;
            }
        }
        else
            c.value = setting(column0);
        const int len = c.spec->formatValue(c.value, text.data(), static_cast<int>(text.size()));
        c.valueText = {text.data(), static_cast<std::size_t>(std::max(0, len))};
    }
    bool stripTurn(int knob, const ColumnSpec& spec, int detents, bool fine) override
    {
        if (&spec == &kHarmonic && host_)
        {
            if (const auto* v = view())
                host_->command({"browse.harmonic", std::clamp(v->harmonicKey + detents, 0, 24)});
            return true;
        }
        const int column0 = stripSetting(knob);
        if (column0 == kLoadTo && host_ && ! forPlugin_)
            if (const auto* v = view(); v && ! v->sample)
            {
                // Count detents in song players. Crossing a sample must never
                // turn a deck load into a full sample decode.
                const int step = detents < 0 ? -1 : 1;
                const int current = host_->state().selectedTrack;
                int target = current;
                const auto order = host_->state().deckOrder;
                for (int i = order.slotOf(current) + step; detents && i >= 1 && i <= base::kDecks; i += step)
                {
                    const int t = order.deckAt(i);
                    if (v->deckTargets & (1u << (t - 1)))
                    {
                        target = t;
                        detents -= step;
                    }
                }
                if (target != current)
                    host_->selectTrack(target);
                return true;
            }
        if (column0 < 0 || column0 >= kSettings || &spec != &kColumns[static_cast<std::size_t>(column0)])
            return false;
        if (column0 == kFilterType && host_)
        {
            if (detents > 0)
                host_->open("browse.filterType");
            else if (detents < 0)
                host_->command({"browse.search."});
            return true;
        }
        if (column0 == kPreview)
        {
            if (detents)
                transport(detents > 0);
            return true;
        }
        if (column0 == kSeek)
        {
            if (! selectionVisible() || ! loadable(focus_))
                return true;
            // A full turn covers the same share of a short clip or a long song.
            const int target = std::clamp(seek_ + detents * (fine ? 2 : 25), 0, 999);
            if (target != seek_)
            {
                seek_ = target;
                const auto* v = view();
                moved_ = ! v || ! v->previewing || ! host_->command({"browse.seek", focus_, seek_});
            }
            return true;
        }
        setSetting(column0, spec.step(setting(column0), detents, fine));
        return true;
    }

    // --- LeaveGuard: the BACK key goes up a folder before it leaves; the BACK button always opens the TRACK MENU ---
    bool mayLeave(std::string_view target) override { return ! target.empty() || host_ == nullptr || ! goUp(); }
    std::string_view backButtonTarget() const override
    {
        if (forPlugin_)
            return "track.plugin";
        const auto* v = host_ ? view() : nullptr;
        return v && v->linkSend ? "mixer.cue" : "track.menu";
    }

    // The file goes to this track's plug-in: a pad plays and leaves the selection here.
    bool keepsSelection(int) const override { return forPlugin_; }

private:
    bool goUp()
    {
        sync();
        if (filterText())
        {
            setSetting(kFilterType, 0);
            return true;
        }
        if (focus_ < 0 || focus_ >= rowCount())
            return false;
        const auto rows = view()->rows;
        const int level = rows[static_cast<std::size_t>(focus_)].level;
        int folder = focus_; // an open folder under the focus (just opened): that one
        if (rows[static_cast<std::size_t>(focus_)].kind != TreeRowModel::Kind::OpenFolder)
        {
            if (level == 0)
                return false;
            while (folder > 0 && rows[static_cast<std::size_t>(folder)].level >= level)
                --folder;
        }
        host_->command({"browse.toggle", folder, static_cast<int>(std::lround(setting(kSort))), 0});
        setFocus(folder);
        return true;
    }

    static constexpr TreeRowModel kUnavailable {0, TreeRowModel::Kind::Message, "Library not available", {}, {},
                                                false, false, true};

    bool selectionVisible() const { return ! touch_.moving() && focus_ >= first_ && focus_ < first_ + ListTable::kVisible; }

    bool canRename(const BrowseView* v) const
    {
        return v && v->canRename && selectionVisible() && loadable(focus_);
    }

    bool canTrash(const BrowseView* v) const
    {
        return v != nullptr && v->canTrash && selectionVisible() && static_cast<std::size_t>(focus_) < v->rows.size() &&
               v->rows[static_cast<std::size_t>(focus_)].kind == TreeRowModel::Kind::File;
    }

    const BrowseView* view() const noexcept { return host_->viewAs<BrowseView>("browse"); }
    int rowCount() const noexcept
    {
        const auto* v = view();
        return v != nullptr ? static_cast<int>(v->rows.size()) : 0;
    }
    bool isFolder(int i) const noexcept
    {
        const auto k = view()->rows[static_cast<std::size_t>(i)].kind;
        return k == TreeRowModel::Kind::ClosedFolder || k == TreeRowModel::Kind::OpenFolder;
    }
    // SHIFT + turn goes from folder to folder, past all the files between them. Folders in a row are passed by the
    // screenful, since a plain turn goes through those one by one. Where no folder is left (the last one's files, the
    // results of a search), it goes through the rows by the screenful.
    void moveFast(int detents)
    {
        const auto* v = view(); // read once: each read brings the whole view up to date
        if (v == nullptr)
            return;
        using RowKind = TreeRowModel::Kind;
        const int n = static_cast<int>(v->rows.size());
        const auto is = [&](int i, RowKind kind)
        { return i >= 0 && i < n && v->rows[static_cast<std::size_t>(i)].kind == kind; };
        const auto folder = [&](int i) { return is(i, RowKind::ClosedFolder) || is(i, RowKind::OpenFolder); };
        const auto besideFiles = [&](int i) { return is(i - 1, RowKind::File) || is(i + 1, RowKind::File); };
        const int dir = detents > 0 ? 1 : -1;
        int at = focus_;
        for (int left = detents * dir; left > 0; --left)
        {
            const int from = at;
            at = fastScroll(from, dir, 0, n, ListTable::kVisible, folder, besideFiles);
            if (at == from) // No folder ahead. Page through files, skipping messages such as "Empty".
                at = fastScroll(from, dir, 0, n, ListTable::kVisible, [&](int i) { return is(i, RowKind::File); },
                                [](int) { return false; });
            if (at == from)
                break;
        }
        setFocus(at);
    }
    bool loadable(int i) const noexcept
    {
        const auto* v = view();
        return v != nullptr && i >= 0 && i < static_cast<int>(v->info.size()) &&
               v->info[static_cast<std::size_t>(i)].loadable;
    }
    float duration() const noexcept
    {
        const auto* v = view();
        return v != nullptr && focus_ >= 0 && focus_ < static_cast<int>(v->info.size())
                   ? v->info[static_cast<std::size_t>(focus_)].seconds
                   : 0.0f;
    }
    float setting(int k) const
    {
        const auto key = kSettingKeys[static_cast<std::size_t>(k)];
        if (host_->values().spec(key) != nullptr)
            return host_->values().get(key, 0);
        return settings_[static_cast<std::size_t>(k)];
    }
    void setSetting(int k, float v)
    {
        settings_[static_cast<std::size_t>(k)] = v;
        const auto key = kSettingKeys[static_cast<std::size_t>(k)];
        if (host_->values().spec(key) != nullptr)
            host_->values().set(key, 0, v);
        host_->command({"browse.setting", k, static_cast<int>(std::lround(v)), 0});
    }
    bool filterText() const { return setting(kFilterType) >= 0.5f; }

    // Each view() refreshes song data. Reuse it for this event unless we change focus.
    const BrowseView* sync()
    {
        const auto* v = view();
        if (v == nullptr)
            return nullptr;
        int requested = -1;
        if (v->focusSerial != focusSerial_)
        {
            touch_.cancel();
            focusSerial_ = v->focusSerial;
            requested = v->focusRow;
        }
        const int count = static_cast<int>(v->rows.size());
        if (requested < 0 && focus_ >= count)
            requested = count - 1;
        if (requested < 0)
            return v;
        setFocus(requested);
        return view();
    }

    void setFocus(int i, bool scroll = true)
    {
        const int n = rowCount();
        if (n == 0)
            return;
        touch_.cancel();
        const int previous = focus_;
        focus_ = std::clamp(i, 0, n - 1);
        if (scroll) // Keep a tapped edge row in place for the second tap.
            first_ = ListTable::scrollFor(focus_, first_, n);
        host_->command({"browse.focus", focus_, 0, 0}); // the free space of its location (LIB-004)
        // Keep the seek marker across reordering, but never start audio on a focus event.
        previewRow_ = loadable(focus_) ? focus_ : -1;
        const auto alias = previewRow_ >= 0 ? view()->rows[static_cast<std::size_t>(focus_)].alias : std::string_view {};
        // Equal-width names still need their own pause at the beginning.
        if (previewKey_ != alias || (alias.empty() && focus_ != previous))
            host_->restartTextScroll();
        if (previewKey_ != alias)
        {
            previewKey_ = alias;
            seek_ = 0;
            moved_ = false;
        }
    }

    void transport(bool play)
    {
        if (! selectionVisible() || ! loadable(focus_))
            return;
        const auto* v = view();
        const bool start = play && (moved_ || (seek_ && v && ! v->paused && ! v->previewing));
        if (host_->command({"browse.transport", focus_, play ? 1 : 0, start ? seek_ + 1 : 0}) && play)
            moved_ = false;
    }

    void activate(int i)
    {
        if (i < 0 || i >= rowCount())
            return;
        if (isFolder(i))
        {
            host_->command({"browse.toggle", i, static_cast<int>(std::lround(setting(kSort))), 0});
            return;
        }
        if (forPlugin_)
        {
            const auto* v = view();
            if (loadable(i))
                host_->command({"browse.loadPick", i, 0, 0});
            else if (i < static_cast<int>(v->info.size()) && v->info[static_cast<std::size_t>(i)].otherType)
                host_->showToast(v->onlyTypes);
            return;
        }
        if (const auto* v = view(); v && v->linkSend && loadable(i) && ! host_->state().shift)
        {
            // An audition must never replace a playing deck on a second tap or selector press.
            host_->command({"browse.preview", i});
            seek_ = 0;
            moved_ = false;
            host_->showToast("LINK SEND preview. Hold SHIFT and tap to load");
            return;
        }
        if (const auto* v = view(); v && ! v->deck && ! v->sample)
        {
            host_->showToast("Select a deck or sample channel to load");
            return;
        }
        if (loadable(i)) // inline progress in the view; a failure is the domain's "Can't load" message
            host_->command({"browse.load", host_->state().selectedTrack - 1, i,
                            static_cast<int>(std::lround(setting(kLoadTo)))});
    }

    void railAction(int i)
    {
        const auto* v = view();
        const int t0 = host_->state().selectedTrack - 1;
        switch (i)
        {
        case kRailFilter:
            host_->open("browse.filterType");
            break;
        case kRailPreview:
            transport(! v || ! v->previewing);
            break;
        case kRailAnalyze:
            if (! forPlugin_ && v && v->analysisPercent >= 0)
                host_->command({"browse.cancelAnalysis"});
            else if (! forPlugin_ && v && ! v->offline && selectionVisible() && loadable(focus_))
                host_->command({"browse.analyze", focus_});
            break;
        case kRailAssigned: // ASSIGNED SAMPLE: collapse to the roots, then open down to it (LIB-018)
            if (v != nullptr && ! v->assignedEmpty && ! filterText())
                host_->command({"browse.open", t0, 0, 0});
            break;
        case kRailUnload:
        {
            ListRequest request;
            request.title = "FILE ACTIONS";
            const bool deck = v && v->deck;
            request.items = {{deck ? "EJECT SONG" : "UNLOAD TRACK", {}, {}, 0,
                              v && ! v->assignedEmpty && ! v->locked && ! v->line},
                             {"RENAME FILE", {}, {}, 3, canRename(v)},
                             {"MOVE TO TRASH", {}, {}, 1, canTrash(v)}};
            if (v && (v->sample || forPlugin_))
                request.items.push_back({"OPEN IN CHOP", {}, {}, 2, selectionVisible() && loadable(focus_)});
            if (forPlugin_ || (v && ! deck && ! v->sample))
                request.items.erase(request.items.begin());
            auto* host = host_;
            // Background sorting and folder expansion may move the highlighted
            // file while this popup is open. Never apply its old row number.
            const auto revision = v ? v->mediaRevision : 0;
            const std::string alias = v && focus_ >= 0 && focus_ < static_cast<int>(v->rows.size())
                ? std::string(v->rows[static_cast<std::size_t>(focus_)].alias) : std::string {};
            request.onChoose = [host, t0, revision, alias, deck](int, const ListItem& item) {
                const auto* current = host->viewAs<BrowseView>("browse");
                if (! current || current->mediaRevision != revision)
                    return;
                int selected = -1;
                if (item.value != 0)
                {
                    const auto rows = current->rows;
                    const auto file = std::ranges::find(rows, alias, &TreeRowModel::alias);
                    if (alias.empty() || file == rows.end() || file->kind != TreeRowModel::Kind::File)
                    {
                        host->showToast("File no longer listed");
                        return;
                    }
                    selected = static_cast<int>(file - rows.begin());
                }
                if (item.value == 1)
                    host->command({"browse.trash", selected, 0, 0});
                else if (item.value == 2)
                    host->command({"browse.chop", selected, 0, 0});
                else if (item.value == 3)
                    host->command({"browse.rename", selected, 0, 0});
                else if (host->command({"browse.unload", t0, 0, 0}))
                    host->showToast(deck ? "Song ejected" : "Unloaded");
            };
            host_->showList(std::move(request));
            break;
        }
        default:
            break;
        }
    }

    mutable BrowseScroll touch_;
    ScreenHost* host_;
    const bool forPlugin_;
    LoadingWave wave_ {52, 24};
    mutable bool drawnPreview_ = false, drawnPaused_ = false, drawnOffline_ = false;
    mutable bool drawnAnalysis_ = false, drawnHeld_ = false;
    mutable bool drawnLocked_ = false;
    mutable base::LinkState drawnLink_ = base::LinkState::Off;
    int seek_ = 0;
    bool moved_ = false; // staged while silent or paused
    mutable int drawnPercent_ = -1;
    mutable float drawnProgress_ = -1;
    int focus_ = 0, previewRow_ = -1;
    mutable int first_ = 0;
    std::string previewKey_; // library alias of the previewed row
    std::uint32_t focusSerial_ = 0;
    std::array<float, kSettings> settings_ {};
    mutable std::array<std::array<char, 32>, kSettings> columnText_ {};
};

std::unique_ptr<Widget> makeListTable(const ScreenSpec& spec, const BodyArgs& a)
{
    return std::make_unique<BrowseBody>(a, spec.id == kPluginBrowse);
}

constexpr RailItemSpec kBrowseRail[] = {{RailItemSpec::Kind::Button, "SEARCH"},
                                        {RailItemSpec::Kind::Button, "PREVIEW"},
                                        {RailItemSpec::Kind::Button, "ANALYZE"},
                                        {RailItemSpec::Kind::Button, "LOADED FILE"},
                                        {RailItemSpec::Kind::Button, "FILE ACTIONS"}};
} // namespace

void registerBrowse(ScreenRegistry& screens, BodyRegistry& bodies)
{
    bodies.add("ListTable", &makeListTable);
    screens.add(ScreenSpec {.id = "track.browse",
                            .title = "BROWSE",
                            .parent = "track.menu",
                            .body = BodyTemplate::RailContent,
                            .contextBar = ContextBarKind::TrackContext,
                            .rail = kBrowseRail,
                            .bodyComponent = "ListTable",
                            .strip = {"BROWSE",
                                      {"browse.loadTo", "browse.filterType", "browse.sort", "browse.harmonic",
                                       "browse.previewVolume", "browse.seek"}}});
    screens.add(ScreenSpec {.id = kPluginBrowse,
                            .title = "BROWSE",
                            .parent = "track.plugin",
                            .body = BodyTemplate::RailContent,
                            .contextBar = ContextBarKind::TrackContext,
                            .rail = kBrowseRail,
                            .bodyComponent = "ListTable",
                            .strip = {"BROWSE",
                                      {"browse.filterType", "browse.sort", "browse.preview", "browse.previewVolume",
                                       "", "browse.seek"}},
                            .transient = true});
}
} // namespace gui::screens
