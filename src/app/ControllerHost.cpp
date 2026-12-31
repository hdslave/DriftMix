#include "app/ControllerHost.h"

#include "app/MidiHost.h"
#include "app/SettingsValues.h"
#include "base/Log.h"
#include "base/os/Time.h"
#include "hal/DdjAudio.h"

#include <algorithm>
#include <charconv>

namespace app
{
namespace
{
constexpr std::string_view kPortsPref = "controllers.ports", kLearnedPref = "controllers.learned";
constexpr char kSep = '|';

std::vector<std::string_view> split(std::string_view s, char sep)
{
    std::vector<std::string_view> out;
    std::size_t at = 0;
    for (;;)
    {
        const auto next = s.find(sep, at);
        out.push_back(s.substr(at, next == std::string_view::npos ? std::string_view::npos : next - at));
        if (next == std::string_view::npos)
            return out;
        at = next + 1;
    }
}

int number(std::string_view s, int fallback)
{
    int v = fallback;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    return r.ec == std::errc {} ? v : fallback;
}
} // namespace

ControllerHost::ControllerHost(MidiHost* midi, SettingsValues& settings, DeckHost* decks, EngineHost* engine)
    : midi_(midi), decks_(decks), engine_(engine), settings_(settings)
{
    load();
    updateModes();
}

void ControllerHost::updateModes()
{
    if (! midi_)
        return;
    using Mode = MidiHost::Mode;
    std::map<std::string, Mode> modes;
    for (const auto& [name, s] : saved_)
    {
        const bool ddj = s.profile.empty() ? controllers::ddjPort(name) : s.profile == controllers::kDdj;
        modes[name] = s.role == Role::Instrument ? Mode::Instrument
                    : ddj ? Mode::Decks
                    : s.role == Role::Controller ? Mode::Panel : Mode::Instrument;
    }
    midi_->setControllers(std::move(modes));
}

bool ControllerHost::isController(const std::string& name) const
{
    return midi_ && midi_->modeFor(name) != MidiHost::Mode::Instrument;
}

void ControllerHost::load()
{
    saved_.clear();
    for (const auto& line : settings_.list(kPortsPref))
    {
        const auto f = split(line, kSep);
        if (f.size() < 7 || f[0].empty())
            continue;
        auto& s = saved_[std::string(f[0])];
        s.role = static_cast<Role>(std::clamp(number(f[1], 0), 0, 2));
        s.profile = std::string(f[2]);
        const int fixed = number(f[6], 100); // lint-ok: field index
        s.response = {std::clamp(number(f[3], 3), 0, 7), std::clamp(number(f[4], 1), 1, base::kPads),
                      std::clamp(number(f[5], 8), 1, base::kPads), std::clamp(fixed, 1, 127)};
        if (f.size() > 7)
        {
            const auto t = split(f[7], ',');
            for (std::size_t i = 0; i < t.size() && i < s.trim.size(); ++i)
                s.trim[i] = std::clamp(number(t[i], 0), -20, 20);
        }
    }
    for (const auto& line : settings_.list(kLearnedPref))
    {
        const auto f = split(line, kSep);
        if (f.size() < 5)
            continue;
        const auto c = hal::controlFromName(f[4]);
        if (! c)
            continue;
        controllers::Learned l {static_cast<controllers::Source>(std::clamp(number(f[1], 0), 0, 4)), number(f[2], 0),
                                number(f[3], 1)};
        saved_[std::string(f[0])].learned.push_back(controllers::bindingOf(l, *c));
    }
    ++changes_;
}

void ControllerHost::save()
{
    std::vector<std::string> ports, learned;
    for (const auto& [name, s] : saved_)
    {
        std::string line = name + kSep + std::to_string(static_cast<int>(s.role)) + kSep + s.profile;
        for (int v : {s.response.curve, s.response.threshold, s.response.sensitivity, s.response.fixedVelocity})
            line += kSep + std::to_string(v);
        line += kSep;
        for (std::size_t i = 0; i < s.trim.size(); ++i)
            line += (i == 0 ? "" : ",") + std::to_string(s.trim[i]);
        ports.push_back(std::move(line));
        for (const auto& b : s.learned)
            learned.push_back(name + kSep + std::to_string(static_cast<int>(b.source)) + kSep +
                              std::to_string(b.number) + kSep + std::to_string(b.channel) + kSep +
                              std::string(hal::nameOf(b.control)));
    }
    updateModes();
    settings_.setList(kPortsPref, ports);
    settings_.setList(kLearnedPref, learned);
    ++changes_;
}

std::vector<std::pair<int, std::string>> ControllerHost::inputs(bool includeRetry) const
{
    std::vector<std::pair<int, std::string>> out;
    if (midi_ == nullptr)
        return out;
    const auto& slots = midi_->slots();
    for (int i = 0; i < MidiHost::kSlots; ++i)
        if (const auto& s = slots[static_cast<std::size_t>(i)];
            s && s->input &&
            (s->attached || (includeRetry && (s->deckSession || (ddj_ && s->name == ddj_->name())))))
            out.emplace_back(i, s->name);
    return out;
}

const controllers::Profile& ControllerHost::profileOf(const Port& p) const
{
    if (const auto* chosen = p.profile.empty() ? nullptr : controllers::findProfile(p.profile))
        return *chosen;
    if (controllers::ddjPort(p.name))
        return *controllers::findProfile(controllers::kDdj);
    return controllers::builtinProfiles().front();
}

void ControllerHost::configure(const std::string& port, controllers::Mapper& m) const
{
    const auto it = saved_.find(port);
    const Saved s = it != saved_.end() ? it->second : Saved {};
    Port p;
    p.name = port;
    p.profile = s.profile;
    m.setProfile(&profileOf(p));
    m.setResponse(s.response);
    for (int i = 0; i < base::kPads; ++i)
        m.setTrim(i, s.trim[static_cast<std::size_t>(i)]);
    m.setLearned(s.learned);
}

std::vector<ControllerHost::Port> ControllerHost::ports() const
{
    std::vector<Port> out;
    const auto fill = [&](Port& p) {
        if (const auto it = saved_.find(p.name); it != saved_.end())
        {
            p.role = it->second.role;
            p.profile = it->second.profile;
            p.response = it->second.response;
            p.trim = it->second.trim;
            p.learned = it->second.learned;
        }
        p.controller = isController(p.name);
        if (const auto v = lastVelocity_.find(p.name); v != lastVelocity_.end())
            p.lastVelocity = v->second;
    };
    for (const auto& [slot, name] : inputs(true))
    {
        Port p;
        p.name = name;
        if (midi_->slots()[static_cast<std::size_t>(slot)]->attached)
            p.slot = slot;
        fill(p);
        if (p.controller && profileOf(p).id == controllers::kDdj)
        {
            const bool same = ddj_ && ddj_->name() == name;
            if (same)
                p.mixerText = "MIX HELD";
            if (ambiguousDdj_)
                p.deckInput = "Use one DDJ USB port";
            else if (! p.connected())
                p.deckInput = "MIDI RETRY";
            else if (midi_->ports().stats(slot).lost)
                p.deckInput = "MIDI INPUT LOST";
            else if (same && midi_->ports().hasInput(slot))
            {
                p.deckInput = ddj_->lastControl();
                p.mixerText = ddj_->mixerText();
                p.jogText = ddj_->jogText();
            }
            else
                p.deckInput = "Check MIDI PORTS / IN";
        }
        out.push_back(std::move(p));
    }
    if (ddj_ && std::none_of(out.begin(), out.end(), [&](const Port& p) { return p.name == ddj_->name(); }))
    {
        Port p;
        p.name = ddj_->name();
        fill(p);
        p.deckInput = "DISCONNECTED";
        p.mixerText = "MIX HELD";
        out.push_back(std::move(p));
    }
    for (const auto& [name, s] : saved_)
    {
        if (std::any_of(out.begin(), out.end(), [&](const Port& p) { return p.name == name; }))
            continue;
        Port p;
        p.name = name;
        fill(p);
        out.push_back(std::move(p));
    }
    return out;
}

int ControllerHost::connectedCount() const
{
    int n = 0;
    for (const auto& [slot, name] : inputs())
        if (isController(name))
            ++n;
    return n;
}

void ControllerHost::setRole(const std::string& port, Role r)
{
    saved(port).role = r;
    APP_LOG_INFO("controllers", "%s: %s", port.c_str(),
                 r == Role::Controller ? "CONTROLLER" : (r == Role::Instrument ? "INSTRUMENT" : "AUTO"));
    if (r != Role::Controller && learnPort_ == port)
        cancelLearn();
    save();
}

void ControllerHost::setProfile(const std::string& port, std::string profileId)
{
    saved(port).profile = std::move(profileId);
    save();
}

void ControllerHost::setResponse(const std::string& port, const controllers::PadResponse& r)
{
    saved(port).response = {std::clamp(r.curve, 0, 7), std::clamp(r.threshold, 1, base::kPads),
                            std::clamp(r.sensitivity, 1, base::kPads), std::clamp(r.fixedVelocity, 1, 127)};
    save();
}

void ControllerHost::setTrim(const std::string& port, int pad0, int trim)
{
    if (pad0 < 0 || pad0 >= base::kPads)
        return;
    saved(port).trim[static_cast<std::size_t>(pad0)] = std::clamp(trim, -20, 20);
    save();
}

bool ControllerHost::startLearn(const std::string& port)
{
    const auto in = inputs();
    const bool connected = std::any_of(in.begin(), in.end(), [&](const auto& p) { return p.second == port; });
    if (! connected || ! isController(port))
        return false; // only a connected controller port's input is tapped
    for (const auto& [slot, name] : in)
        if (name == port)
            midi_->ports().motion(slot).enable(false);
    learn_ = Learn::Waiting;
    learnPort_ = port;
    midi_->setLearningPort(port);
    return true;
}

void ControllerHost::cancelLearn()
{
    learn_ = Learn::Idle;
    learnPort_.clear();
    if (midi_)
        midi_->setLearningPort({});
}

std::string ControllerHost::learnedText() const
{
    return learn_ == Learn::Captured ? controllers::describe(learned_) : std::string {};
}

bool ControllerHost::assignLearned(hal::Control c)
{
    if (learn_ != Learn::Captured || c >= hal::Control::Count)
        return false;
    auto& list = saved(learnPort_).learned;
    const auto b = controllers::bindingOf(learned_, c);
    // One control per message: the new binding replaces one of the same message.
    std::erase_if(list, [&](const controllers::Binding& x) {
        return x.source == b.source && x.number == b.number && x.channel == b.channel;
    });
    list.push_back(b);
    APP_LOG_INFO("controllers", "%s: %s = %.*s", learnPort_.c_str(), controllers::describe(learned_).c_str(),
                 static_cast<int>(hal::nameOf(c).size()), hal::nameOf(c).data());
    save();
    learn_ = Learn::Waiting; // keeps learning
    return true;
}

bool ControllerHost::waitForPlatter(std::int64_t timeoutNs)
{
    return platterSlot_ >= 0 && midi_->ports().waitSurfacePress(timeoutNs);
}

bool ControllerHost::takePlatter()
{
    // MidiHost rescans *after* frame(). A second deck session (even one retrying its
    // connection) or a change of role must go through normal ownership arbitration.
    if (platterSlot_ < 0 || configured_ != changes_ || learnPort_ == ddj_->name() ||
        midi_->tapped() != (1u << platterSlot_))
        return false;
    const auto& slots = midi_->slots();
    const auto& port = slots[static_cast<std::size_t>(platterSlot_)];
    if (! port || ! port->deckSession || port->name != ddj_->name() || port->mode != MidiHost::Mode::Decks ||
        midi_->modeFor(port->name) != port->mode)
        return false;
    for (const auto& other : slots)
        if (&other != &port && other && other->deckSession)
            return false;
    return ddj_->takePlatter(*decks_, midi_->ports(), platterSlot_, port->attachment);
}

void ControllerHost::frame(const Sink& sink)
{
    platterSlot_ = -1;
    ddjConnected_ = false;
    if (midi_ == nullptr)
        return;
    const auto isDeckPort = [&](int slot) {
        const auto& port = midi_->slots()[static_cast<std::size_t>(slot)];
        return decks_ && port && port->deckSession && port->mode == MidiHost::Mode::Decks &&
               midi_->modeFor(port->name) == port->mode;
    };
    const auto tapped = midi_->tapped();
    if (! tapped && ! ddj_)
    {
        ambiguousDdj_ = false;
        return;
    }
    // USB A and B can present identical controls. Do not play two commands from one press.
    // Drain both queues and discard the last ambiguous batch on the way back to one port.
    int deckPorts = 0;
    const MidiHost::Slot* owner = nullptr;
    for (int slot = 0; slot < MidiHost::kSlots; ++slot)
        if (isDeckPort(slot))
        {
            ++deckPorts;
            owner = &*midi_->slots()[static_cast<std::size_t>(slot)];
        }
    const bool discardDdj = ambiguousDdj_ || deckPorts > 1;
    ambiguousDdj_ = deckPorts > 1;
    if (ddj_)
    {
        // Reconnection can land on a different slot with IN disabled. Wait for a usable
        // input. Only a different controller, role or mixer should release the live levels.
        const bool replaced = deckPorts == 1 && owner->name != ddj_->name();
        if (replaced || midi_->modeFor(ddj_->name()) != MidiHost::Mode::Decks || ! ddj_->sameMix(*decks_))
        {
            ddj_->release(*decks_);
            ddj_.reset();
        }
        else if (discardDdj || ! owner || ! owner->attached)
            ddj_->disconnect(*decks_);
    }
    if (! tapped)
        return;
    const auto in = inputs();
    if (configured_ != changes_)
    {
        configured_ = changes_;
        for (auto& [name, m] : mappers_)
            configure(name, m);
    }
    std::array<midi::TapMessage, 64> buf {};
    std::vector<hal::ControlEvent> events;
    for (const auto& [slot, name] : in)
    {
        if ((tapped >> slot & 1u) == 0)
            continue;
        if (discardDdj && isDeckPort(slot))
        {
            for (std::size_t drained = 0; drained < midi::PortManager::kTapQueue; drained += buf.size())
                if (midi_->ports().takeTapped(slot, buf) < buf.size())
                    break;
            continue;
        }
        auto [it, fresh] = mappers_.try_emplace(name);
        if (fresh)
            configure(name, it->second);
        auto& m = it->second;
        Ddj1000* ddj = nullptr;
        const engine::midi_rt::SurfaceMotion* motion = nullptr;
        if (isDeckPort(slot))
        {
            if (! ddj_)
                ddj_ = std::make_unique<Ddj1000>(engine_, name);
            ddj = ddj_.get();
            // Only the unmodified DDJ mapping can accept the next wheel
            // count without first checking learned controls on the UI.
            const auto savedPort = saved_.find(name);
            const bool direct = learnPort_ != name && (savedPort == saved_.end() || savedPort->second.learned.empty());
            auto& history = midi_->ports().motion(slot);
            history.enable(direct);
            if (direct)
                motion = &history;
        }
        const auto dispatch = [&](const midi::TapMessage& msg) {
            controllers::Learned l;
            if (learn_ == Learn::Waiting && learnPort_ == name && controllers::learnable(msg, l))
            {
                learned_ = l;
                learn_ = Learn::Captured; // consumed: the control does nothing while it is learnt
                return;
            }
            if (! m.map(msg, static_cast<std::uint8_t>(hal::kSourceMidi + slot), events) && ddj)
                ddj->receive(*decks_, msg, motion);
        };
        if (ddj)
        {
            const auto before = midi_->ports().surfaceStatus(slot);
            if (! before.connected)
            {
                ddj->disconnect(*decks_);
                continue;
            }
            ddj->begin(*decks_, midi_->slots()[static_cast<std::size_t>(slot)]->attachment,
                       settings_.text("audio.interface") == hal::kDdj1000AudioId);
            ddj->display(midi_->ddjDisplay());
            for (const auto& msg : ddj->takeInput(*decks_, midi_->ports(), slot, before.dropped))
                dispatch(msg);
            ddjConnected_ = ddj->finish(*decks_, midi_->ports(), slot, base::os::monotonicNs());
            if (ddjConnected_ && motion && tapped == (1u << slot))
                platterSlot_ = slot;
        }
        else
            for (std::size_t n; (n = midi_->ports().takeTapped(slot, buf)) > 0;)
                for (std::size_t i = 0; i < n; ++i)
                    dispatch(buf[i]);
        if (m.lastVelocity() != 0)
            lastVelocity_[name] = m.lastVelocity();
    }
    if (sink)
        for (const auto& e : events)
            sink(e);
}
} // namespace app
