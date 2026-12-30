// DDJ-1000 overview and live reports. Wire format and hardware observations linked in docs/DDJ-1000.md.
#include "app/DdjJog.h"

#include "app/DeckHost.h"
#include "dsp/SongPeaks.h"
#include "model/Track.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace app
{
namespace
{
using Byte = std::uint8_t;
using Bytes = std::span<Byte>;
constexpr int kColumns = 600, kPayload = 58;
constexpr int kMaxMs = 128 * 60 * 1000 - 1; // top minute bit reserved for negative time

void little(Bytes bytes, std::size_t offset, int value, int count = 2)
{
    auto bits = static_cast<unsigned>(value);
    for (int i = 0; i < count; ++i, bits >>= 8)
        bytes[offset++] = static_cast<Byte>(bits);
}

void timeField(Bytes bytes, std::size_t offset, int ms)
{
    bytes[offset] = static_cast<Byte>(ms / 60000);
    bytes[offset + 1] = static_cast<Byte>(ms / 1000 % 60);
    little(bytes, offset + 2, ms % 1000);
}

int millis(const DeckStatus& s, double frame)
{
    return static_cast<int>(std::lround(std::clamp(frame * 1000.0 / s.sampleRate, 0.0, double(kMaxMs))));
}

hal::DdjTransfer packets(Byte address, Byte type, std::span<const Byte> data = {})
{
    const int count = std::max(1, (static_cast<int>(data.size()) + kPayload - 1) / kPayload);
    auto result = std::make_shared<std::vector<hal::DdjReport>>(static_cast<std::size_t>(count));
    int sequence = 0;
    for (auto& packet : *result)
    {
        packet[0] = address;
        packet[1] = type;
        little(packet, 2, ++sequence);
        little(packet, 4, count);
        const auto block = data.first(std::min<std::size_t>(data.size(), kPayload));
        std::copy(block.begin(), block.end(), packet.begin() + 6);
        data = data.subspan(block.size());
    }
    return result;
}

hal::DdjTransfer beats(Byte address, const DeckStatus& s, dsp::BeatGrid grid)
{
    // Stay within 255 reports. Do not truncate a long track to a misleading time axis.
    constexpr int maxBeats = (255 * kPayload - 2) / 4;
    if (! grid.known() || ! std::isfinite(grid.beat) || ! std::isfinite(grid.downbeat) ||
        s.seconds(s.frames) * 1000 > kMaxMs)
        return {};
    const double first = std::ceil(grid.beatsAt(0));
    const double count = std::ceil(grid.beatsAt(static_cast<double>(s.frames))) - first;
    if (! (std::abs(first) <= 4 && count >= 5 && count <= maxBeats))
        return {};
    const int n = static_cast<int>(count);
    std::vector<Byte> data(2 + static_cast<std::size_t>(n) * 4);
    little(data, 0, n);
    for (int i = 0; i < n; ++i)
    {
        const auto offset = 2 + 4 * static_cast<std::size_t>(i);
        data[offset] = static_cast<Byte>(1 + (static_cast<int>(first) + i + 4) % 4);
        little(data, offset + 1, millis(s, grid.frameOf(first + i)), 3);
    }
    return packets(address, 0x2f, data);
}

hal::DdjTransfer waveform(Byte address, const dsp::SongPeaks& peaks)
{
    // Peak-pool all 756 overview samples, including both endpoints. Preserve transients at bin boundaries.
    std::array<dsp::SongPeaks::Bands, kColumns> columns {};
    int maximum = 1;
    for (int i = 0; i < dsp::SongPeaks::kOverview; ++i)
    {
        const auto word = peaks.overview()[i].load(std::memory_order_relaxed);
        auto& c = columns[static_cast<std::size_t>(i * kColumns / dsp::SongPeaks::kOverview)];
        c.low = std::max(c.low, static_cast<Byte>(word));
        c.mid = std::max(c.mid, static_cast<Byte>(word >> 8));
        c.high = std::max(c.high, static_cast<Byte>(word >> 16));
        maximum = std::max<int>(maximum, std::max({c.low, c.mid, c.high}));
    }
    std::array<Byte, 1 + kColumns * 7> data {};
    data[0] = 0x80;
    std::size_t p = 1;
    for (const auto& c : columns)
    {
        const int peak = std::max({c.low, c.mid, c.high});
        if (peak)
        {
            // Blue lows, green mids and red highs with a brighter inner core.
            const int r = 4 + 27 * c.high / peak, g = 9 + 54 * c.mid / peak, b = 5 + 26 * c.low / peak;
            little(data, p, (r << 11) | (g << 5) | b);
            little(data, p + 2, ((r + 31) / 2 << 11) | ((g + 63) / 2 << 5) | ((b + 31) / 2));
            data[p + 4] = static_cast<Byte>(std::max(1, (40 * peak + maximum / 2) / maximum));
            data[p + 5] = static_cast<Byte>(data[p + 4] * 2 / 3);
        }
        p += 7;
    }
    return packets(address, 0x2c, data);
}
} // namespace

const hal::DdjScreen& DdjJog::update(int deck, std::uint64_t ticket, const DeckStatus& s,
                                     const model::DeckTrack& track, bool onAir)
{
    const auto address = static_cast<Byte>((deck + 1) << 4);
    const bool loaded = ticket && s.load == DeckStatus::Load::Ready && s.frames > 0 && s.sampleRate > 0;
    if (! loaded)
        ticket = 0;
    const bool fresh = ! screen_.grid || ticket != ticket_;
    ticket_ = ticket;
    auto& live = screen_.live;
    live = {};
    live[0] = address;
    live[1] = 0x21;
    live[9] = loaded ? 0xb4 : 0x10;
    if (! loaded)
    {
        if (fresh)
        {
            screen_.grid = packets(address, 0x2f);
            screen_.cues = packets(address, 0x30);
            screen_.wave = packets(address, 0x2c);
        }
        return screen_;
    }

    const auto ms = [&](std::int64_t frame) { return millis(s, static_cast<double>(frame)); };
    const int duration = ms(s.frames), cue = ms(track.cue);
    live[2] = static_cast<Byte>(0x18 | (s.playing || s.held ? 0 : 2) | (s.loop.slip ? 1 : 0));
    live[3] = static_cast<Byte>(0x08 | (onAir ? 2 : 0) | (s.held ? 0x10 : 0));
    live[4] = 0x11;
    live[5] = track.sync ? 0x11 : 1;
    live[10] = s.loop.active ? 0x0d : 0;
    timeField(live, 11, ms(s.position));
    timeField(live, 15, duration);
    const int bpm = static_cast<int>(std::round(std::clamp(s.grid.bpm(s.sampleRate) * s.speed * 10, 0.0, 9999.0)));
    for (auto offset : {21u, 38u})
        little(live, offset, bpm / 10 | (bpm % 10 << 12));
    little(live, 23, static_cast<int>(std::round(std::clamp((s.speed - 1) * 10000, -10000.0, 10000.0))));
    little(live, 25, s.loop.active ? ms(s.loop.in) : cue | 0x800000, 3);
    little(live, 28, s.loop.active ? ms(s.loop.out) : 0, 3);
    little(live, 31, cue, 3);
    little(live, 55, cue, 3);
    live[58] = track.cue >= 0 ? 1 : 0;
    live[61] = static_cast<Byte>(13 + std::clamp(s.key, -12, 12));

    std::array<std::int64_t, base::kPads> marks;
    marks.fill(-1);
    for (const auto& mark : track.hotCues)
        if (mark.pad >= 0 && mark.pad < base::kPads && mark.frame >= 0 && mark.frame < s.frames)
            marks[static_cast<std::size_t>(mark.pad)] = mark.frame;
    if (fresh || cues_ != marks)
    {
        cues_ = marks;
        std::array<Byte, 4 + base::kPads * 6> data {};
        timeField(data, 0, duration);
        for (std::size_t i = 0; i < marks.size(); ++i)
            if (marks[i] >= 0)
            {
                data[4 + 6 * i] = 1;
                data[5 + 6 * i] = 0x16;
                timeField(data, 6 + 6 * i, ms(marks[i]));
            }
        screen_.cues = packets(address, 0x30, data);
    }
    // The analyser refines its estimate as it reads. Wait for the whole overview before sending a static image.
    const bool complete = s.peaks && s.peaks->count() > 0 && s.peaks->known() == s.peaks->count();
    const auto grid = complete ? s.grid : dsp::BeatGrid {};
    if (fresh || complete_ != complete || grid_ != grid)
    {
        grid_ = grid;
        complete_ = complete;
        screen_.grid = beats(address, s, grid);
        if (complete && screen_.grid)
            screen_.wave = waveform(address, *s.peaks);
        else
        {
            screen_.grid = packets(address, 0x2f);
            screen_.wave = packets(address, 0x2c);
        }
    }
    return screen_;
}
} // namespace app
