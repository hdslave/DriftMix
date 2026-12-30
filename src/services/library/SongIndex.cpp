#include "services/library/SongIndex.h"

#include "base/os/Memory.h"
#include "base/os/Time.h"
#include "dsp/stretch/StretchFft.h"
#include "services/decks/SongStore.h"
#include "services/decks/SongBeats.h"
#include "services/decks/SongCodec.h"
#include "services/decks/SongReader.h"
#include "services/decks/SongScan.h"
#include "services/library/AudioFile.h"
#include "services/library/BrowserRead.h"
#include "services/library/SamplePool.h"
#include "services/library/SongArtwork.h"
#include "services/store/Pace.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <exception>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>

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
        // Open Key starts with C major / A minor at 1d / 1m.
        if (letter == 'd' || letter == 'D' || letter == 'm' || letter == 'M')
            return static_cast<std::uint8_t>(1 + 2 * ((index + 6) % 12) + (letter == 'd' || letter == 'D'));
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

// Hann-windowed, real-valued spectra. Share the immutable plan across worker jobs.
// Pack pairs of real samples into one complex input of half the length.
class KeySpectrum
{
public:
    static constexpr int kSize = 2048, kHalf = kSize / 2;
    KeySpectrum()
    {
        fft_.prepare(kHalf);
        for (int i = 0; i < kHalf; ++i)
        {
            const double angle = 2 * std::numbers::pi * i / kSize;
            cosine_[i] = static_cast<float>(std::cos(angle));
            sine_[i] = static_cast<float>(std::sin(angle));
            window_[i] = 0.5f - 0.5f * cosine_[i];
            window_[i + kHalf] = 0.5f + 0.5f * cosine_[i];
        }
    }

    // Replace the input with squared magnitudes for just the bins used by the detector.
    void power(float* samples, float* real, float* imag, int first, int last) const
    {
        for (int i = 0; i < kHalf; ++i)
        {
            real[i] = samples[2 * i] * window_[2 * i];
            imag[i] = samples[2 * i + 1] * window_[2 * i + 1];
        }
        fft_.forward(real, imag);
        for (int i = first; i <= last; ++i)
        {
            const int j = kHalf - i;
            const float evenRe = real[i] + real[j], evenIm = imag[i] - imag[j];
            const float oddRe = imag[i] + imag[j], oddIm = real[j] - real[i];
            const float re = evenRe + cosine_[i] * oddRe + sine_[i] * oddIm;
            const float im = evenIm + cosine_[i] * oddIm - sine_[i] * oddRe;
            samples[i] = 0.25f * (re * re + im * im);
        }
    }

private:
    dsp::stretch::StretchFft fft_;
    std::array<float, kSize> window_ {};
    std::array<float, kHalf> cosine_ {}, sine_ {};
};

// Weigh each window separately so a single loud hit cannot set the key.
class Tonality
{
public:
    explicit Tonality(double rate)
        : step_(std::max(1, static_cast<int>(rate / 4000.0))), scale_(1.0f / static_cast<float>(step_)),
          hz_(static_cast<float>(rate / (step_ * kSize))), first_(std::max(3, static_cast<int>(std::ceil(58 / hz_)))),
          mid_(static_cast<int>(100 / hz_) + 1), last_(std::min(kSize / 2 - 3, static_cast<int>(1700 / hz_)))
    {
    }

    // Cover the entire excerpt at about 4 kHz, carrying partial groups across reads.
    template<typename Sample>
    void add(std::int64_t count, Sample sample)
    {
        std::int64_t i = 0;
        const auto push = [&](float sum) {
            input_[at_++] = sum * scale_;
            if (at_ == kSize)
            {
                analyse();
                at_ = 0;
            }
        };
        if (samples_)
        {
            while (i < count && samples_ < step_)
            {
                sum_ += sample(i++);
                ++samples_;
            }
            if (samples_ < step_)
                return;
            push(sum_);
            samples_ = 0;
            sum_ = 0;
        }
        // The common 22.05 kHz MP3 path has five samples per group. Let the
        // compiler unroll whole groups and handle partial ones only at the ends.
        const auto groups = [&](int step) {
            for (; i + step <= count; i += step)
            {
                float sum = 0;
                for (int k = 0; k < step; ++k)
                    sum += sample(i + k);
                push(sum);
            }
        };
        if (step_ == 5)
            groups(5);
        else if (step_ == 11)
            groups(11);
        else
            groups(step_);
        samples_ = static_cast<int>(count - i);
        while (i < count)
            sum_ += sample(i++);
    }

    std::uint8_t result() const
    {
        // Require musical evidence in at least a fifth of the excerpt.
        if (windows_ < 3 || windows_ * 5 < analysed_)
            return 0;
        const auto mean = std::accumulate(chroma_.begin(), chroma_.end(), 0.0) / 12;
        double energy = 0, strongest = 0;
        int distinct = 0;
        for (double v : chroma_)
        {
            energy += (v - mean) * (v - mean);
            strongest = std::max(strongest, v);
            distinct += v > 0.85 * mean;
        }
        // Avoid assigning a key to one or two notes or a nearly flat pitch distribution.
        if (distinct < 3 || strongest < 1.4 * mean)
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
    // Estimate the fractional bin from the two sides of a Hann peak.
    float frequency(int k) const
    {
        const float left = std::sqrt(input_[k - 1]), right = std::sqrt(input_[k + 1]);
        return static_cast<float>(k) + 2 * (right - left) / (left + 2 * std::sqrt(input_[k]) + right);
    }

    void analyse()
    {
        static const KeySpectrum spectrum;
        ++analysed_;
        spectrum.power(input_.data(), real_.data(), imag_.data(), first_ - 2, last_ + 2);
        float energy = 0, peak = 0, upperEnergy = 0, upperPeak = 0;
        int strongest = 0;
        for (int k = first_; k <= last_; ++k)
        {
            const float b = input_[k];
            energy += b;
            if (k >= mid_)
            {
                upperEnergy += b;
                if (b <= upperPeak || ! narrow(k))
                    continue;
                upperPeak = b;
            }
            else if (b <= peak || ! narrow(k))
                continue;
            if (b > peak)
            {
                peak = b;
                strongest = k;
            }
        }
        // If the bass peak straddles 100 Hz, its Hann main lobe is not noise in
        // the upper band. Otherwise a quiet chord just above it can be masked.
        if (strongest < mid_)
            for (int k = mid_; k <= strongest + 2; ++k)
                upperEnergy -= input_[k];
        // A sharp kick can dominate an otherwise noisy spectrum. Require a tonal
        // peak above 100 Hz as well, even if it is quiet compared with the bass.
        if (peak < 0.001f || peak < 0.018f * energy ||
            upperPeak < 0.015f * upperEnergy || upperPeak < 0.0002f * peak)
            return;
        const float fundamental = frequency(strongest);
        // Allow for the power in the neighbouring bins of a single Hann-windowed tone.
        // Raise the floor in noisy spectra while retaining soft voices under a loud bass.
        const float quietFloor = std::min(0.04f, 0.01f * peak);
        const float floor = std::max(quietFloor, 0.0002f * peak + 0.00025f * std::max(0.0f, energy - 1.8f * peak));
        std::array<float, 12> tones {};
        float harmonic = 0, independent = 0;
        std::size_t dominant = 0;
        int lower = 0;
        for (int k = first_; k <= last_; ++k)
        {
            const float b = input_[k];
            if (b < floor || ! narrow(k))
                continue;
            const auto bin = k == strongest ? fundamental : frequency(k);
            if (k < strongest)
                ++lower;
            else if (k > strongest)
            {
                const auto multiple = std::round(bin / fundamental);
                if (std::abs(bin - multiple * fundamental) > bin * 0.014f)
                    independent = std::max(independent, b);
                else
                    harmonic = std::max(harmonic, b);
            }
            const auto note = std::lround(69.0f + 12.0f * std::log2(bin * hz_ / 440.0f));
            const auto pc = static_cast<std::size_t>(note % 12);
            if (k == strongest)
                dominant = pc;
            tones[pc] = std::max(tones[pc], std::sqrt(b));
        }
        ++windows_;
        const float others = std::accumulate(tones.begin(), tones.end(), 0.0f) - tones[dominant];
        // A note and its overtones, even with one lower kick, give little evidence of a chord.
        const bool overtones = harmonic > 0 && independent <= 0.02f * harmonic && lower <= 1;
        if (others <= 0 || overtones)
        {
            chroma_[dominant] += 0.12;
            return;
        }
        // Limit one pitch class to two thirds of a window's vote.
        tones[dominant] = std::min(tones[dominant], 2 * others);
        const double scale = 1.0 / static_cast<double>(tones[dominant] + others);
        for (std::size_t i = 0; i < tones.size(); ++i)
            chroma_[i] += static_cast<double>(tones[i]) * scale;
    }

    bool narrow(int k) const
    {
        const float b = input_[k];
        // Be stricter in the bass, where a kick can span several adjacent bins.
        return b > input_[k - 1] && b > input_[k + 1] &&
               input_[k - 2] + input_[k + 2] < (k < mid_ ? 0.5f : 1.8f) * b;
    }

    static constexpr int kSize = KeySpectrum::kSize;
    const int step_;
    const float scale_, hz_;
    const int first_, mid_, last_;
    int at_ = 0, samples_ = 0, windows_ = 0, analysed_ = 0;
    float sum_ = 0;
    std::array<float, kSize> input_ {};
    std::array<float, kSize / 2> real_ {}, imag_ {};
    std::array<double, 12> chroma_ {};
};

// Worker-local pacing. A thread-local Pace::Scope must never survive a yield.
class AnalysisPace
{
public:
    AnalysisPace(const AnalysisLoad* load, const SongIndex::Cancel& stop,
                 const std::atomic<std::uint32_t>& generation, std::uint32_t expected, bool offline = false)
        : load_(load), stop_(stop), generation_(generation), expected_(expected), offline_(offline) {}

    bool proceed()
    {
        if ((stop_ && stop_()) || generation_.load(std::memory_order_relaxed) != expected_)
            return false;
        while (load_ && load_->hold())
        {
            if (! offline_)
            {
                interrupted = true;
                return false;
            }
            // A manual job keeps its cursor and does no I/O while a deck refills.
            base::os::sleepForNs(10'000'000);
            if ((stop_ && stop_()) || generation_.load(std::memory_order_relaxed) != expected_)
                return false;
        }
        const bool active = load_ && load_->active();
        if (! scope_ || active != active_)
        {
            scope_.reset();
            active_ = active;
            pace_.emplace(active ? store::Pace::Rate {250'000, 3'000'000, 64 * 1024}
                                 : store::Pace::Rate {450'000, 800'000, 384 * 1024});
            scope_.emplace(*pace_);
        }
        return true;
    }

    bool interrupted = false;

private:
    const AnalysisLoad* load_;
    const SongIndex::Cancel& stop_;
    const std::atomic<std::uint32_t>& generation_;
    const std::uint32_t expected_;
    const bool offline_;
    bool active_ = false;
    std::optional<store::Pace> pace_;
    std::optional<store::Pace::Scope> scope_;
};

// Decoders keep a cursor into a random-access source. Keep that source stable
// while closing the underlying file between jobs, including during USB STOP.
class ExcerptSource final : public ByteSource
{
public:
    explicit ExcerptSource(const std::unique_ptr<FileSource>& file) : file_(file) {}
    void paceBy(AnalysisPace* pace) noexcept { pace_ = pace; }
    std::int64_t size() const noexcept override { return file_ ? file_->size() : 0; }
    std::size_t read(std::int64_t offset, void* dst, std::size_t bytes) noexcept override
    {
        if (! file_)
            return 0;
        if (pace_)
            return browserRead(*file_, offset, dst, bytes, [this] { return pace_->proceed(); });
        return file_->read(offset, dst, bytes);
    }

private:
    const std::unique_ptr<FileSource>& file_;
    AnalysisPace* pace_ = nullptr; // only for work that stays on this worker
};
} // namespace

// One scanner can move between workers. Its decoder, partial FFT window, beat
// history and independent confidence checkpoints all advance together.
struct SongIndex::Analysis
{
    std::filesystem::path path;
    std::filesystem::file_time_type modified;
    std::uintmax_t bytes = 0;
    base::SongTags tags;
    std::unique_ptr<FileSource> file;
    ExcerptSource input {file};
    std::unique_ptr<decks::Mp3Listener> mono;
    std::unique_ptr<decks::SongReader> reader;
    std::unique_ptr<dsp::SongPeaks> peaks;
    dsp::SongGrid grid;
    std::unique_ptr<decks::SongBeats> beats;
    std::optional<decks::SongScan> scan;
    std::unique_ptr<Tonality> key;
    dsp::BeatGrid found;
    std::uint32_t serial = 0;
    double rate = 0, lastTempo = 0;
    std::uint8_t lastKey = 0;
    std::int64_t frames = 0, pos = 0, check = 0;
    bool asked = false; // the store was looked in, so a scan that resumes does not ask again

    // What analyze() saved of the song, known by its content wherever it is now. All of it was heard, so nothing is left
    // to listen for. Tags in the file stay.
    bool recall(const decks::SongStore& store, AnalysisPace& pace)
    {
        input.paceBy(&pace);
        const auto id = decks::songIdOf(input);
        input.paceBy(nullptr);
        const auto saved = id ? store.read(id.value()) : std::nullopt;
        asked = ! pace.interrupted;
        if (! saved || ! saved->analysed || ! saved->music.checked)
            return false;
        if (! tags.tempo)
        {
            tags.tempo = saved->music.tempo;
            tags.estimatedTempo = saved->music.estimatedTempo;
        }
        if (! tags.key)
        {
            tags.key = saved->music.key;
            tags.estimatedKey = saved->music.estimatedKey;
        }
        return true;
    }

    bool begin(bool full = false)
    {
        auto probe = full ? probeAudio(input) : probeAnalysisAudio(input);
        if (! probe)
            return false;
        auto info = probe.value();
        rate = info.sampleRate;
        if (! std::isfinite(rate) || rate < 4000 || rate > decks::SongReader::kMaxRate)
            return false;
        const auto limit = static_cast<std::int64_t>(rate * 24);
        if (! full && ! info.frames && (info.container == AudioContainer::Mp3 || info.container == AudioContainer::Flac))
            info.frames = limit;
        frames = full ? info.frames : std::min(info.frames, limit);
        if (info.channels < 1 || frames <= 0 || (! full && frames < static_cast<std::int64_t>(rate)) ||
            (full && info.truncated))
            return false;
        if (decks::SongScan::framesPerSample(rate) == 2)
            mono = decks::Mp3Listener::open(input, info);
        if (! mono)
        {
            auto opened = decks::SongReader::openAgain(std::make_unique<ExcerptSource>(input), info);
            if (! opened)
                return false;
            reader = std::move(opened.value());
        }
        if (full)
        {
            const auto width = decks::SongScan::framesPerColumn(frames, rate);
            peaks = std::make_unique<dsp::SongPeaks>(frames, width);
            beats = std::make_unique<decks::SongBeats>(grid, peaks->count(), width, rate);
            scan.emplace(*peaks, rate, beats.get());
        }
        else if (! tags.tempo)
        {
            const auto width = decks::SongScan::framesPerColumn(frames, rate);
            const auto columns = (frames + width - 1) / width;
            beats = std::make_unique<decks::SongBeats>(grid, columns, width, rate, decks::SongBeats::Mode::TempoOnly);
            scan.emplace(*beats, rate, width);
        }
        if (! tags.key)
            key = std::make_unique<Tonality>(mono ? rate / 2 : rate);
        check = static_cast<std::int64_t>(rate * 9);
        return true;
    }

    bool advance(AnalysisPace& pace, std::atomic<float>* progress = nullptr)
    {
        if (! pace.proceed())
            return false;
        if (! mono && ! reader && ! begin())
            return true;
        std::array<std::int16_t, 4096> stereo;
        std::array<float, 1024> samples;
        const auto finishTempo = [this] {
            scan->finish();
            grid.read(found, serial);
            double bpm = found.bpm(rate);
            if (const double pulse = beats->isolatedBpm(); ! peaks && pulse > 0)
                bpm = pulse;
            tags.tempo = base::SongTags::bpm(std::round(bpm * 10) / 10);
            tags.estimatedTempo = tags.tempo != 0;
            scan.reset();
            beats.reset();
        };
        while (pos < frames)
        {
            if (! pace.proceed())
                return false;
            const auto want = std::min<std::int64_t>(2048, frames - pos);
            if (mono)
            {
                const auto n = mono->read((want + 1) / 2, samples.data());
                if (n <= 0)
                    break;
                if (scan)
                    scan->hear(pos / 2, samples.data(), n);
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
                if (scan)
                    scan->take(pos, stereo.data(), n);
                if (key)
                    key->add(n, [&](auto i) { return (stereo[i * 2] + stereo[i * 2 + 1]) / 65536.0f; });
                pos += n;
            }
            if (progress)
            {
                progress->store(0.98f * static_cast<float>(pos) / static_cast<float>(frames), std::memory_order_relaxed);
                continue; // the manual job always finishes the waveform, even with a confident intro
            }
            // Settle each field independently. A tagged or uncertain key must not change
            // which tempo we report. Wait for two fresh readings at least six seconds apart.
            if (pos >= check)
            {
                check += static_cast<std::int64_t>(rate * 6);
                if (scan && grid.read(found, serial))
                {
                    const double current = found.bpm(rate);
                    if (current > 0 && std::abs(current - lastTempo) <= 0.12)
                        finishTempo();
                    lastTempo = current;
                }
                if (key)
                {
                    const auto tone = key->result();
                    if (tone && tone == lastKey)
                    {
                        tags.key = tone;
                        tags.estimatedKey = true;
                        key.reset();
                    }
                    lastKey = tone;
                }
                if (! scan && ! key)
                    break;
            }
        }
        if (scan)
            finishTempo();
        if (key)
        {
            tags.key = key->result();
            tags.estimatedKey = tags.key != 0;
        }
        return true;
    }
};

SongIndex::SongIndex(std::shared_ptr<const AnalysisLoad> load) : load_(std::move(load)) {}
SongIndex::~SongIndex() = default;

void SongIndex::setStore(std::shared_ptr<const decks::SongStore> store)
{
    std::lock_guard lock(mutex_);
    store_ = std::move(store);
}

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
    paused_.reset();
    recent_.clear();
    cache_.clear();
    ++generation_;
}

base::SongTags SongIndex::read(const std::filesystem::path& file, bool analyse, const Cancel& stop)
try
{
    if (file.empty() || (stop && stop()) || held())
        return {};
    const base::SongTags unavailable {.checked = analyse};
    const auto generation = generation_.load(std::memory_order_relaxed);
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(file, ec);
    if (ec)
        return unavailable;
    const auto bytes = std::filesystem::file_size(file, ec);
    if (ec)
        return unavailable;
    base::SongTags tags;
    bool cached = false;
    std::unique_ptr<Analysis> scan;
    std::shared_ptr<const decks::SongStore> store;
    std::unique_lock slot(analysisMutex_, std::defer_lock);
    const bool acquired = analyse && slot.try_lock();
    {
        std::lock_guard lock(mutex_);
        if (generation != generation_)
            return {};
        if (paused_ && paused_->path == file && (paused_->modified != stamp || paused_->bytes != bytes))
            paused_.reset();
        if (auto it = cache_.find(file); it != cache_.end() &&
            it->second.modified == stamp && it->second.bytes == bytes)
        {
            recent_.splice(recent_.begin(), recent_, it->second.use);
            tags = it->second.tags;
            if (! analyse || tags.complete())
                return tags;
            cached = true;
        }
        if (analyse)
        {
            // FILES and BROWSE share one decoder budget. Do not queue workers
            // behind an active scan, including one that just resumed.
            if (! acquired)
                return tags;
            if (paused_ && paused_->path == file)
                scan = std::move(paused_);
            else
                paused_.reset();
            store = store_;
        }
    }
    if (! cached && ! scan)
    {
        if (held() || (stop && stop()))
            return {};
        const auto info = readSongInfo(file, false);
        tags = parse(info.bpm, info.key);
    }
    if (analyse && ! tags.complete())
    {
        if (! scan)
        {
            scan = std::make_unique<Analysis>();
            scan->path = file;
            scan->modified = stamp;
            scan->bytes = bytes;
            scan->tags = tags;
        }
        AnalysisPace pace(load_.get(), stop, generation_, generation);
        if (pace.proceed())
        {
            auto opened = FileSource::open(file);
            if (! opened)
                return unavailable;
            scan->file = std::move(opened.value());
            const bool known = store && ! scan->asked && scan->recall(*store, pace);
            if (known || (! pace.interrupted && scan->advance(pace)))
            {
                tags = scan->tags;
                tags.checked = true;
            }
        }
        if (! tags.checked)
        {
            if (pace.interrupted && (! stop || ! stop()))
            {
                scan->file.reset();
                std::lock_guard lock(mutex_);
                if (generation == generation_)
                    paused_ = std::move(scan);
            }
            return {};
        }
    }
    if (stop && stop())
        return {};
    std::lock_guard lock(mutex_);
    if (generation != generation_)
        return {};
    return remember(file, stamp, bytes, tags, false);
}
catch (const std::exception&)
{
    // Finish the row so a bad file cannot keep the sort worker retrying forever.
    return {.checked = analyse};
}

base::Result<base::SongTags> SongIndex::analyze(const std::filesystem::path& file, const std::string& alias,
                                               decks::SongStore* store, std::atomic<float>& progress,
                                               const Cancel& stop)
{
    using Result = base::Result<base::SongTags>;
    progress.store(0, std::memory_order_relaxed);
    const auto generation = generation_.load(std::memory_order_relaxed);
    AnalysisPace pace(load_.get(), stop, generation_, generation, true);
    std::unique_lock slot(analysisMutex_, std::defer_lock);
    while (! slot.try_lock())
    {
        if (! pace.proceed())
            return Result::failure("Analysis canceled");
        base::os::sleepForNs(5'000'000);
    }
    {
        std::lock_guard lock(mutex_);
        paused_.reset();
    }
    if (! pace.proceed())
        return Result::failure("Analysis canceled");
    constexpr auto reserve = SamplePool::kUnitReserve + (16ull << 20);
    if (const auto free = base::os::availableMemory(); free && free < reserve)
        return Result::failure("Not enough memory for analysis");
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(file, ec);
    if (ec)
        return Result::failure("Song not found");
    auto opened = FileSource::open(file);
    if (! opened)
        return opened.error();
    Analysis work;
    work.file = std::move(opened.value());
    work.input.paceBy(&pace);
    auto id = decks::songIdOf(work.input);
    if (! id)
        return id.error();
    if (! pace.proceed())
        return Result::failure("Analysis canceled");
    const auto info = readSongTags(work.input);
    const auto embedded = parse(info.bpm, info.key);
    if (! work.begin(true))
        return Result::failure("Cannot analyze this song");
    if (! work.advance(pace, &progress) || ! pace.proceed())
        return Result::failure("Analysis canceled");
    if (! work.pos || (work.mono ? work.mono->broken() : work.reader->broken()) ||
        work.frames - work.pos > static_cast<std::int64_t>(work.rate))
        return Result::failure("Could not read the entire song");
    const auto bytes = static_cast<std::uintmax_t>(work.input.size());
    if (std::filesystem::last_write_time(file, ec) != stamp || ec ||
        std::filesystem::file_size(file, ec) != bytes || ec)
        return Result::failure("Song changed during analysis");

    auto tags = work.tags;
    tags.checked = true;
    if (store)
    {
        decks::SongData data;
        data.name = file.stem().string();
        data.path = alias;
        data.frames = work.frames;
        data.sampleRate = work.rate;
        data.framesPerColumn = work.peaks->framesPerColumn();
        data.grid = work.found;
        data.music = tags;
        data.analysed = true;
        if (! pace.proceed())
            return Result::failure("Analysis canceled");
        if (auto saved = store->write(id.value(), data, work.peaks.get(), store->turn(),
                                      decks::SongStore::Save::Analysis); ! saved)
            return saved.error();
    }
    if (embedded.tempo)
    {
        tags.tempo = embedded.tempo;
        tags.estimatedTempo = false;
    }
    if (embedded.key)
    {
        tags.key = embedded.key;
        tags.estimatedKey = false;
    }
    std::lock_guard lock(mutex_);
    if (generation_ != generation)
        return Result::failure("Library changed during analysis");
    progress.store(1, std::memory_order_relaxed);
    return remember(file, stamp, bytes, tags, true);
}

base::SongTags SongIndex::remember(const std::filesystem::path& file, std::filesystem::file_time_type stamp,
                                   std::uintmax_t bytes, base::SongTags tags, bool full)
{
    // Updating the recency list also bounds the cost of eviction in large libraries.
    auto [it, inserted] = cache_.try_emplace(file);
    auto& entry = it->second;
    if (inserted)
    {
        recent_.push_front(&it->first);
        entry.use = recent_.begin();
    }
    else
    {
        // A tag-only lookup must not erase an estimate from a concurrent visible-row request.
        if (! full && entry.modified == stamp && entry.bytes == bytes && entry.tags.complete())
            return entry.tags;
        recent_.splice(recent_.begin(), recent_, entry.use);
    }
    entry.modified = stamp;
    entry.bytes = bytes;
    entry.tags = tags;
    if (cache_.size() > 4096)
    {
        const auto oldest = cache_.find(*recent_.back());
        recent_.pop_back();
        cache_.erase(oldest);
    }
    return tags;
}
} // namespace services::library
