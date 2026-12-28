#include "services/library/SongIndex.h"

#include "dsp/stretch/StretchFft.h"
#include "services/decks/SongBeats.h"
#include "services/decks/SongCodec.h"
#include "services/decks/SongReader.h"
#include "services/decks/SongScan.h"
#include "services/library/CompressedAudio.h"
#include "services/library/SongArtwork.h"
#include "services/store/Pace.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <memory>
#include <numbers>
#include <numeric>

namespace services::library
{
namespace
{
std::string_view trim(std::string_view s)
{
    constexpr std::string_view space = " \t\r\n";
    const auto start = s.find_first_not_of(space);
    if (start == s.npos)
        return {};
    return s.substr(start, s.find_last_not_of(space) - start + 1);
}

std::uint8_t parseKey(std::string_view key)
{
    key = trim(key);
    if (key.empty() || key.size() > 24)
        return 0;
    int index = 0;
    const auto number = std::from_chars(key.data(), key.data() + key.size(), index);
    if (number.ec == std::errc{} && index >= 1 && index <= 12 && number.ptr == key.data() + key.size() - 1)
    {
        const char letter = key.back();
        if (letter == 'A' || letter == 'a' || letter == 'B' || letter == 'b')
            return static_cast<std::uint8_t>(index * 2 - (letter == 'A' || letter == 'a'));
        return 0;
    }
    constexpr int notes[] = {9, 11, 0, 2, 4, 5, 7};
    const int letter = std::toupper(static_cast<unsigned char>(key.front()));
    if (letter < 'A' || letter > 'G')
        return 0;
    int note = notes[letter - 'A'];
    key.remove_prefix(1);
    if (key.starts_with('#') || key.starts_with("♯"))
    {
        ++note;
        key.remove_prefix(key.front() == '#' ? 1 : 3);
    }
    else if (key.starts_with('b') || key.starts_with("♭"))
    {
        note += 11;
        key.remove_prefix(key.front() == 'b' ? 1 : 3);
    }
    key = trim(key);
    if (key.empty() || key == "M")
        return base::SongTags::camelot(note, false);
    std::string suffix(key);
    for (auto& c : suffix)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (suffix == "m" || suffix == "min" || suffix == "minor")
        return base::SongTags::camelot(note, true);
    if (suffix == "maj" || suffix == "major")
        return base::SongTags::camelot(note, false);
    return 0;
}

// A few short spectra per second. Fold tonal peaks into pitch classes and weigh each
// window separately so one loud hit cannot determine the key of the whole excerpt.
class Tonality
{
public:
    explicit Tonality(double rate)
        : step_(std::max(1, static_cast<int>(rate / 5000.0))), hz_(rate / (step_ * kSize))
    {
        fft_.prepare(kSize);
        for (int i = 0; i < kSize; ++i)
            window_[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / kSize));
    }

    // Sum groups of adjacent samples, skipping the gap between windows in one step.
    template<typename Sample>
    void add(std::int64_t count, Sample sample)
    {
        std::int64_t i = 0;
        while (i < count)
        {
            if (skip_ > 0)
            {
                const auto n = std::min<std::int64_t>(skip_, count - i);
                skip_ -= static_cast<int>(n);
                i += n;
                continue;
            }
            const auto end = std::min(count, i + step_ - samples_);
            samples_ += static_cast<int>(end - i);
            while (i < end)
                sum_ += sample(i++);
            if (samples_ < step_)
                break;
            real_[at_] = sum_ * window_[at_] / static_cast<float>(step_);
            samples_ = 0;
            sum_ = 0;
            if (++at_ == kSize)
            {
                analyse();
                at_ = 0;
                skip_ = step_ * kSize / 2;
            }
        }
    }

    std::uint8_t result() const
    {
        if (windows_ < 3)
            return 0;
        const auto mean = static_cast<double>(windows_) / 12;
        double energy = 0;
        int distinct = 0;
        for (double v : chroma_)
        {
            energy += (v - mean) * (v - mean);
            distinct += v > 0.85 * mean;
        }
        if (distinct < 3 || energy < 0.05 * mean * mean)
            return 0;
        // Tonic, third and fifth carry most weight. Penalise pitches outside the scale.
        constexpr double major[] = {5,-2,1,-2,3,1,-2,4,-2,1,-2,1};
        constexpr double minor[] = {5,-2,1,3,-2,1,-2,4,1,-2,1,0};
        double best = 0, second = 0;
        std::uint8_t choice = 0;
        for (int root = 0; root < 12; ++root)
            for (bool isMinor : {false, true})
            {
                const auto* weights = isMinor ? minor : major;
                const double centre = std::accumulate(weights, weights + 12, 0.0) / 12;
                double score = 0, norm = 0;
                for (int i = 0; i < 12; ++i)
                {
                    score += (chroma_[(i + root) % 12] - mean) * (weights[i] - centre);
                    norm += (weights[i] - centre) * (weights[i] - centre);
                }
                score /= std::sqrt(norm * energy);
                if (score > best)
                {
                    second = best;
                    best = score;
                    choice = base::SongTags::camelot(root, isMinor);
                }
                else
                    second = std::max(second, score);
            }
        return best >= 0.45 && best - second >= 0.025 ? choice : 0;
    }

private:
    void analyse()
    {
        imag_.fill(0);
        fft_.forward(real_.data(), imag_.data());
        float peak = 0;
        for (int k = 0; k < kSize / 2; ++k)
        {
            real_[k] = real_[k] * real_[k] + imag_[k] * imag_[k];
            peak = std::max(peak, real_[k]);
        }
        if (peak < 0.25f)
            return;
        std::array<double, 12> tones {};
        for (int k = 2; k < kSize / 2 - 1 && k * hz_ < 1700; ++k)
        {
            const float a = real_[k - 1], b = real_[k], c = real_[k + 1];
            if (k * hz_ < 65 || b < peak * 0.006f || b <= a || b <= c)
                continue;
            const double bin = k + 0.5 * static_cast<double>(c - a) / static_cast<double>(2 * b - a - c);
            const auto note = std::lround(69 + 12 * std::log2(bin * hz_ / 440));
            const auto pc = static_cast<std::size_t>(note % 12);
            tones[pc] = std::max(tones[pc], std::sqrt(static_cast<double>(b)));
        }
        const auto total = std::accumulate(tones.begin(), tones.end(), 0.0);
        if (total <= 0)
            return;
        ++windows_;
        for (std::size_t i = 0; i < tones.size(); ++i)
            chroma_[i] += tones[i] / total;
    }

    static constexpr int kSize = 2048;
    int step_, at_ = 0, skip_ = 0, samples_ = 0, windows_ = 0;
    float sum_ = 0;
    double hz_;
    dsp::stretch::StretchFft fft_;
    std::array<float, kSize> window_ {}, real_ {}, imag_ {};
    std::array<double, 12> chroma_ {};
};

// Sparse, evenly gated intros can make a drum-pattern score prefer a triplet subdivision.
// Check the existing peak columns for isolated attacks. Require every gap to agree.
double isolatedPulse(const dsp::SongPeaks& peaks, double rate)
{
    int quiet = 3, first = -1, last = 0, gaps = 0, shortest = 1000, longest = 0;
    double sum = 0, weighted = 0;
    for (int i = 0; i < peaks.count(); ++i)
    {
        const auto word = peaks.columns()[i].load(std::memory_order_relaxed);
        const auto volume = std::max({word & 255u, (word >> 8) & 255u, (word >> 16) & 255u});
        if (volume <= 12) // peaks retain a decaying tail between isolated hits
        {
            ++quiet;
            continue;
        }
        if (quiet >= 3)
        {
            if (first < 0)
                first = i;
            else
            {
                ++gaps;
                shortest = std::min(shortest, i - last);
                longest = std::max(longest, i - last);
                if (longest - shortest > 2)
                    return 0;
            }
            sum += i;
            weighted += static_cast<double>(gaps) * i;
            last = i;
        }
        quiet = 0;
    }
    if (gaps < 12)
        return 0;
    // Fit attack position versus beat number to average away column rounding.
    const double period = 12 * (weighted - 0.5 * gaps * sum) / (double(gaps) * (gaps + 1) * (gaps + 2));
    const double pulse = 60 * rate / (static_cast<double>(peaks.framesPerColumn()) * period);
    return pulse >= decks::SongBeats::kMinBpm && pulse <= decks::SongBeats::kMaxBpm ? pulse : 0;
}

void estimate(const std::filesystem::path& path, base::SongTags& tags, const SongIndex::Cancel& stop)
{
    auto source = FileSource::open(path);
    if (! source)
        return;
    // Request a sequential probe so VBR/CBR MP3s do not require a duration scan or a seek table.
    std::unique_ptr<CompressedAudio> mp3;
    auto probe = probeAudio(*source.value(), &mp3);
    if (! probe)
        return;
    auto info = probe.value();
    const double rate = info.sampleRate;
    if (! std::isfinite(rate) || rate < 4000 || rate > decks::SongReader::kMaxRate)
        return;
    const auto limit = static_cast<std::int64_t>(rate * 24);
    if (mp3)
        info.frames = limit;
    mp3.reset();
    const auto frames = std::min(info.frames, limit);
    if (frames < static_cast<std::int64_t>(rate))
        return;
    // The same mono, half-rate pass used to draw a deck. Never build an MP3 seek index.
    auto mono = decks::SongScan::framesPerSample(rate) == 2
        ? decks::Mp3Listener::open(*source.value(), info) : nullptr;
    std::unique_ptr<decks::SongReader> reader;
    if (! mono)
    {
        auto opened = decks::SongReader::openAgain(std::move(source.value()), info);
        if (! opened)
            return;
        reader = std::move(opened.value());
    }
    const auto width = decks::SongScan::framesPerColumn(frames, rate);
    dsp::SongPeaks peaks(frames, width);
    dsp::SongGrid grid;
    auto beats = tags.tempo ? nullptr : std::make_unique<decks::SongBeats>(grid, peaks.count(), width, rate);
    decks::SongScan scan(peaks, rate, beats.get());
    auto key = tags.key ? nullptr : std::make_unique<Tonality>(mono ? rate / 2 : rate);
    std::array<std::int16_t, 4096> stereo;
    std::array<float, 1024> samples;
    store::Pace pace({450'000, 1'150'000, 128 * 1024});
    const store::Pace::Scope scope(pace);
    dsp::BeatGrid found;
    std::uint32_t serial = 0;
    double lastTempo = 0;
    std::uint8_t lastKey = 0;
    auto check = static_cast<std::int64_t>(rate * 9);
    for (std::int64_t pos = 0; pos < frames;)
    {
        if (stop && stop())
            return;
        const auto want = std::min<std::int64_t>(2048, frames - pos);
        if (mono)
        {
            const auto n = mono->read((want + 1) / 2, samples.data());
            if (n <= 0)
                break;
            if (beats)
                scan.hear(pos / 2, samples.data(), n);
            if (key)
                key->add(n, [&](auto i) { return samples[i]; });
            pos += n * 2;
            store::Pace::point(static_cast<std::size_t>(n) * 8);
        }
        else
        {
            // SongReader already paces its own reads.
            const auto n = reader->read(want, stereo.data());
            if (n <= 0)
                break;
            if (beats)
                scan.take(pos, stereo.data(), n);
            if (key)
                key->add(n, [&](auto i) { return (stereo[i * 2] + stereo[i * 2 + 1]) / 65536.0f; });
            pos += n;
        }
        // Independent checkpoints. Keep listening to an uncertain intro instead of filling it
        // with a guess. Never stop on a single tempo report or a single key window.
        if (pos >= check)
        {
            check += static_cast<std::int64_t>(rate * 6);
            const bool fresh = beats && grid.read(found, serial);
            const double current = found.bpm(rate);
            const auto tone = key ? key->result() : tags.key;
            if ((! beats || (fresh && current > 0 && std::abs(current - lastTempo) <= 0.12)) &&
                (! key || (tone && tone == lastKey)))
                break;
            lastTempo = current;
            lastKey = tone;
        }
    }
    if (beats)
    {
        scan.finish();
        grid.read(found, serial);
        double bpm = found.bpm(rate);
        const double pulse = isolatedPulse(peaks, rate);
        if (pulse && (! bpm || std::abs(bpm - 1.5 * pulse) < 0.5 || std::abs(bpm * 2 - pulse) < 0.5))
            bpm = pulse;
        tags.tempo = base::SongTags::bpm(std::round(bpm * 10) / 10);
        tags.estimatedTempo = tags.tempo != 0;
    }
    if (key)
    {
        tags.key = key->result();
        tags.estimatedKey = tags.key != 0;
    }
}
} // namespace

base::SongTags SongIndex::parse(std::string_view bpm, std::string_view key)
{
    base::SongTags out;
    out.key = parseKey(key);
    bpm = trim(bpm);
    if (! bpm.empty())
    {
        double value = 0;
        const auto parsed = std::from_chars(bpm.data(), bpm.data() + bpm.size(), value, std::chars_format::fixed);
        if (parsed.ec == std::errc{} && parsed.ptr == bpm.data() + bpm.size())
            out.tempo = base::SongTags::bpm(value);
    }
    return out;
}

void SongIndex::clear()
{
    std::lock_guard lock(mutex_);
    cache_.clear();
    ++generation_;
}

base::SongTags SongIndex::read(const std::filesystem::path& file, bool analyse, const Cancel& stop)
{
    if (file.empty() || (stop && stop()))
        return {};
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(file, ec);
    if (ec)
        return {};
    const auto bytes = std::filesystem::file_size(file, ec);
    if (ec)
        return {};
    std::uint64_t generation;
    base::SongTags tags;
    bool cached = false;
    {
        std::lock_guard lock(mutex_);
        generation = generation_;
        if (auto it = cache_.find(file); it != cache_.end() &&
            it->second.modified == stamp && it->second.bytes == bytes)
        {
            it->second.use = ++use_;
            tags = it->second.tags;
            if (! analyse || tags.complete())
                return tags;
            cached = true;
        }
    }
    if (! cached)
    {
        const auto info = readSongInfo(file, false);
        tags = parse(info.bpm, info.key);
    }
    if (analyse && ! tags.complete())
    {
        estimate(file, tags, stop);
        tags.checked = true;
    }
    if (stop && stop())
        return {};
    std::lock_guard lock(mutex_);
    if (generation != generation_)
        return {};
    // A tag-only lookup must not erase an estimate from a concurrent visible-row request.
    if (auto it = cache_.find(file); it != cache_.end() && it->second.modified == stamp &&
        it->second.bytes == bytes && it->second.tags.complete())
        return it->second.tags;
    cache_.insert_or_assign(file, Entry{stamp, bytes, tags, ++use_});
    if (cache_.size() > 4096)
    {
        const auto oldest = std::ranges::min_element(cache_, {}, [](const auto& pair) { return pair.second.use; });
        cache_.erase(oldest);
    }
    return tags;
}
} // namespace services::library
