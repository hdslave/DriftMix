// The BROWSE preview feed (PreviewService.h).
#include "services/library/PreviewService.h"

#include "base/os/Memory.h"
#include "base/os/Time.h"
#include "services/decks/SongReader.h"
#include "services/library/BrowserRead.h"
#include "services/library/CompressedAudio.h"
#include "services/library/Decoder.h"
#include "services/library/Locations.h"

#include <algorithm>
#include <array>
#include <optional>
#include <cctype>
#include <exception>
#include <new>

namespace services::library
{
namespace fs = std::filesystem;

struct PreviewSeek
{
    fs::path path;
    fs::file_time_type stamp;
    std::string song;
    AudioFileInfo info;
    std::shared_ptr<const decks::Mp3Index> index;
};

namespace
{
// Worker only. Follow the decks even during a long seek. A sustained overload
// rejects a preview rather than starting it unexpectedly much later.
class PreviewPace
{
public:
    PreviewPace(const AnalysisLoad* load, const std::atomic<bool>& stop) : load_(load), stop_(stop) {}

    bool proceed()
    {
        if (stop_.load(std::memory_order_relaxed) || busy)
            return false;
        while (load_ && load_->playbackBusy())
        {
            if (++waits_ > 150)
            {
                busy = true;
                return false;
            }
            base::os::sleepForNs(5'000'000);
            if (stop_.load(std::memory_order_relaxed))
                return false;
        }
        const bool active = load_ && load_->active();
        if (! scope_ || active_ != active)
        {
            scope_.reset();
            active_ = active;
            pace_.emplace(active ? store::Pace::Rate {500'000, 1'000'000, 64 * 1024}
                                 : store::Pace::Rate {1'000'000, 250'000, 192 * 1024});
            scope_.emplace(*pace_);
        }
        return true;
    }

    bool busy = false;

private:
    const AnalysisLoad* load_;
    const std::atomic<bool>& stop_;
    int waits_ = 0;
    bool active_ = false;
    std::optional<store::Pace> pace_;
    std::optional<store::Pace::Scope> scope_;
};

// A later touch can cancel even a compressed file's seek-index scan. The handle lives only
// on the library worker. No extra decoder, disk request or lock is added to the deck callback.
class SectionSource final : public ByteSource
{
public:
    SectionSource(std::unique_ptr<FileSource> file, PreviewPace& pace)
        : file_(std::move(file)), pace_(pace)
    {
    }
    std::int64_t size() const noexcept override { return file_->size(); }
    std::size_t read(std::int64_t at, void* dst, std::size_t n) noexcept override
    {
        return browserRead(*file_, at, dst, n, [this] { return pace_.proceed(); });
    }

private:
    std::unique_ptr<FileSource> file_;
    PreviewPace& pace_;
};

bool streamedPreview(const fs::path& path, bool mp3Only)
{
    auto ext = path.extension().string();
    for (auto& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".mp3" || (! mp3Only && (ext == ".aac" || ext == ".m4a" || ext == ".wma" ||
                                            ext == ".ogg" || ext == ".oga" || ext == ".opus"));
}

base::Result<DecodedAudio> readSection(const fs::path& path, int position, PreviewPace& pace,
                                      std::shared_ptr<const PreviewSeek>& cached)
{
    using Result = base::Result<DecodedAudio>;
    auto source = FileSource::open(path);
    if (! source)
        return source.error();
    auto input = std::make_unique<SectionSource>(std::move(source.value()), pace);
    // FAT timestamps alone cannot identify a replacement. Use the same bounded
    // fingerprint as a deck. It costs at most 192 KiB even for a long recording.
    std::error_code ec;
    const auto stamp = fs::last_write_time(path, ec);
    std::string id;
    if (! ec && streamedPreview(path, true))
    {
        auto songId = decks::songIdOf(*input);
        if (! songId)
            return songId.error();
        id = std::move(songId).value();
    }
    const bool reuse = cached && ! id.empty() && cached->path == path && cached->stamp == stamp && cached->song == id;
    auto reader = reuse ? decks::SongReader::openAgain(std::move(input), cached->info) :
                          decks::SongReader::open(std::move(input));
    if (! reader)
        return reader.error();
    auto& song = *reader.value();
    if (! reuse || ! song.restoreMp3Index(*cached->index))
    {
        cached.reset();
        if (! id.empty())
            if (auto table = song.mp3Index())
                cached = std::make_shared<PreviewSeek>(PreviewSeek {path, stamp, std::move(id), song.info(),
                                                                  std::move(table)});
    }
    const auto start = (song.frames() / 1000) * position + (song.frames() % 1000) * position / 1000;
    if (! pace.proceed() || ! song.seek(start))
        return Result::failure("Cannot seek to the preview section");
    // At most 5.5 MiB even on high-rate files. The preview voice resamples on the mixer clock.
    const auto frames =
        std::min({song.frames() - start, static_cast<std::int64_t>(song.sampleRate() * 30), std::int64_t{1440000}});
    SampleBufferPtr buffer(dsp::allocateSampleBuffer(frames, 2, song.sampleRate(), dsp::SampleFormat::Int16));
    if (! buffer)
        return Result::failure("Cannot allocate the preview section");
    auto* left = dsp::writableInt16(buffer.get(), 0);
    auto* right = dsp::writableInt16(buffer.get(), 1);
    constexpr std::int64_t chunk = 1024;
    std::array<std::int16_t, chunk * 2> stereo{};
    for (std::int64_t i = 0; i < frames;)
    {
        if (! pace.proceed())
            return Result::failure("Preview cancelled");
        const auto n = song.read(std::min(chunk, frames - i), stereo.data());
        if (n <= 0 || song.broken())
            return Result::failure("Cannot read the preview section");
        for (std::int64_t j = 0; j < n; ++j)
        {
            const auto k = static_cast<std::size_t>(2 * j);
            left[i + j] = stereo[k];
            right[i + j] = stereo[k + 1];
        }
        i += n;
    }
    DecodedAudio result;
    result.buffer = std::move(buffer);
    return result;
}

// A CBR song without a duration tag would normally need a whole-song scan before the first sample.
// Read its opening just once, at native rate. The cue voice already resamples on the mixer clock.
base::Result<DecodedAudio> readStart(const fs::path& path, double rate, const std::atomic<bool>& cancel,
                                    PreviewPace& pace, std::int64_t limit)
{
    using Result = base::Result<DecodedAudio>;
    auto file = FileSource::open(path);
    if (! file)
        return file.error();
    SectionSource source(std::move(file.value()), pace);
    if (streamedPreview(path, false))
    {
        std::unique_ptr<CompressedAudio> reader;
        auto probed = probeAudio(source, &reader);
        if (! probed)
            return probed.error();
        if (reader)
        {
            const auto& info = reader->info();
            const auto capacity = static_cast<std::int64_t>(info.sampleRate * PreviewService::kMaxSeconds);
            if (capacity <= 0 || capacity > 1440000)
                return Result::failure("Unsupported preview sample rate");
            DecodedAudio clip;
            clip.buffer.reset(dsp::allocateSampleBuffer(capacity, info.channels, info.sampleRate, dsp::SampleFormat::Int16));
            if (! clip.buffer)
                return Result::failure("Cannot allocate audio preview");
            constexpr std::int64_t chunk = 1024;
            std::array<float, chunk * 2> samples {};
            std::int64_t written = 0;
            while (written < capacity && pace.proceed())
            {
                const auto n = reader->read(std::min(chunk, capacity - written), samples.data());
                if (n <= 0)
                    break;
                for (int c = 0; c < info.channels; ++c)
                {
                    auto* out = dsp::writableInt16(clip.buffer.get(), c) + written;
                    for (std::int64_t i = 0; i < n; ++i)
                    {
                        const auto value = samples[static_cast<std::size_t>(i * info.channels + c)] * 32768.0f;
                        out[i] = static_cast<std::int16_t>(std::clamp(value, -32768.0f, 32767.0f));
                    }
                }
                written += n;
                store::Pace::point();
            }
            const auto expected = std::min(capacity, info.frames);
            if (! written || reader->broken() || cancel.load() ||
                expected - written > static_cast<std::int64_t>(info.sampleRate))
                return Result::failure("Cannot read audio preview");
            clip.buffer->frames = written;
            return clip;
        }
    }
    DecodeReport report;
    DecodeOptions options;
    options.maxSeconds = PreviewService::kMaxSeconds;
    options.cancel = &cancel;
    options.limitBytes = limit;
    auto clip = Decoder::decode(source, rate, report, options);
    if (clip && report.truncated)
        return Result::failure("Incomplete audio file");
    return clip;
}
} // namespace

PreviewService::PreviewService(SamplePool& pool, Workers& workers, double engineRate, Clock clock)
    : pool_(pool), workers_(workers), rate_(engineRate), clock_(std::move(clock))
{
}

PreviewService::~PreviewService()
{
    *alive_ = false;
    supersede();
    // Buffers the engine still holds are released by it later; only spent ones are freed here.
    for (const auto* b : owned_)
        if (b->refs.load(std::memory_order_acquire) == 0)
            dsp::freeSampleBuffer(b);
}

double PreviewService::now() const
{
    return clock_ ? clock_() : static_cast<double>(base::os::monotonicNs()) / 1.0e6;
}

struct PreviewService::Read
{
    std::string path;
    std::atomic<bool> cancel {false};
    std::shared_ptr<const PreviewSeek> seek;
    std::optional<base::Result<DecodedAudio>> decoded;
};

bool PreviewService::suspendForAnalysis(const std::shared_ptr<const fs::path>& file)
{
    if (! file || suspended() || ! stop())
        return false;
    offline_ = file;
    focused_.clear();
    return true;
}

bool PreviewService::loadingFrom(std::string_view root) const noexcept
{
    if (auto file = offline_.lock(); file && sampleUnderRoot(file->native(), root))
        return true;
    for (const auto& read : reads_)
        if (sampleUnderRoot(read->path, root))
            return true;
    return false;
}

void PreviewService::supersede() noexcept
{
    pendingSection_ = -1;
    if (! reads_.empty()) // only the newest request can still play
        reads_.back()->cancel.store(true);
}

void PreviewService::focus(const fs::path& file, bool memoryOnly)
{
    memoryOnly_ = memoryOnly;
    if (file == focused_ && pending_)
        return;
    if (file != focused_ && ! playing_.empty())
        stop(); // fade out the previous song immediately, even during fast scrolling
    focused_ = file;
    supersede();
    pending_ = enabled_ && ! suspended() && ! file.empty();
    focusAt_ = now();
    if (! pending_ && ! playing_.empty())
        stop(); // focus on a folder or a missing file: moving away stops the old preview
}

void PreviewService::setEnabled(bool on)
{
    if (on == enabled_)
        return;
    enabled_ = on;
    if (! on)
    {
        stop();
        return;
    }
    if (! suspended() && ! focused_.empty())
    {
        pending_ = false;
        start(focused_); // LIB-011: switching on plays the focused file once, at once
    }
}

bool PreviewService::stop()
{
    supersede();
    pending_ = false;
    if (onPlay && ! onPlay(nullptr))
        return false;
    playing_.clear();
    paused_ = false;
    return true;
}

void PreviewService::tick()
{
    if (pendingSection_ >= 0 && now() - focusAt_ >= kDebounceMs)
    {
        const int position = pendingSection_;
        pendingSection_ = -1;
        start(focused_, position == 0 ? -1 : position);
    }
    if (pending_ && now() - focusAt_ >= kDebounceMs)
    {
        pending_ = false;
        start(focused_);
    }
    std::erase_if(owned_, [](const dsp::SampleBuffer* b) {
        if (b->refs.load(std::memory_order_acquire) != 0)
            return false;
        dsp::freeSampleBuffer(b);
        return true;
    });
}

void PreviewService::publish(const fs::path& file, const dsp::SampleBuffer* buffer)
{
    if (! suspended() && onPlay && onPlay(buffer))
    {
        playing_ = file;
        paused_ = false;
        const double rate = buffer->sampleRate > 0 ? buffer->sampleRate : rate_;
        playingUntil_ = now() + 1000.0 * static_cast<double>(buffer->frames) / rate;
    }
}

void PreviewService::playClip(const fs::path& file, SampleBufferPtr clip)
{
    if (suspended() || ! clip)
        return;
    supersede();
    pending_ = false;
    const auto* buffer = clip.get();
    owned_.push_back(buffer);
    clip.release();
    publish(file, buffer);
}

bool PreviewService::audition(const fs::path& file, const dsp::SampleBuffer* buffer, std::int64_t from, std::int64_t to,
                              bool loop, bool restart)
{
    if (suspended() || buffer == nullptr || ! onAudition)
        return false;
    if (restart) // a moved edge leaves a preview on its way alone
    {
        supersede();
        pending_ = false;
    }
    if (! onAudition(buffer, from, to, loop, restart))
        return false;
    if (restart)
        playing_ = file;
    return true;
}

bool PreviewService::playFile(const fs::path& file, bool memoryOnly, int position)
{
    if (suspended() || file.empty() || position < -1 || position >= 1000)
        return false;
    stop();
    focused_ = file;
    memoryOnly_ = memoryOnly;
    start(file, position);
    return true;
}

bool PreviewService::previewing(const fs::path& file) const
{
    if (file.empty() || file != focused_)
        return false;
    if (pendingSection_ >= 0)
        return true;
    if (file == playing_)
        return ! paused_ && (onActive ? onActive() : now() < playingUntil_);
    return std::any_of(reads_.begin(), reads_.end(), [](const auto& read) { return ! read->cancel.load(); });
}

bool PreviewService::paused(const fs::path& file) const
{
    return paused_ && file == focused_ && file == playing_ && (! onActive || onActive());
}

bool PreviewService::transport(const fs::path& file, bool play, bool memoryOnly)
{
    if (suspended() || file.empty())
        return false;
    if (play && ! paused(file))
        return previewing(file) || playFile(file, memoryOnly);
    if (! play)
    {
        if (! previewing(file))
            return false;
        if (file != playing_)
        {
            stop(); // No audio yet. Cancel the pending read before it can start later.
            return true;
        }
    }
    if (! onPause || ! onPause(! play))
        return false;
    paused_ = ! play;
    // Standalone clients without a voice status callback use the remaining duration.
    playingUntil_ = play ? now() + playingUntil_ : std::max(0.0, playingUntil_ - now());
    return true;
}

bool PreviewService::seekPlaying(const fs::path& file, int position)
{
    if (suspended() || position < 0 || position >= 1000 || ! previewing(file))
        return false;
    if (pendingSection_ < 0)
        stop();
    pendingSection_ = position;
    focusAt_ = now();
    return true;
}

bool PreviewService::section(int position)
{
    if (suspended() || ! enabled_ || focused_.empty() || position < 0 || position >= 1000)
        return false;
    stop();
    start(focused_, position);
    return true;
}

void PreviewService::start(const fs::path& file, int position)
{
    if (position < 0)
        if (const dsp::SampleBuffer* resident = pool_.find(file, rate_);
            resident && (! memoryOnly_ || ! resident->streamed()))
        {
            publish(file, resident);
            return;
        }
    // Workers::run falls back to the caller if no worker could start. Never
    // open or decode a preview synchronously on the control thread.
    if (! workers_.threads())
    {
        if (onError)
            onError({"Preview reader unavailable"});
        return;
    }
    auto read = std::make_shared<Read>();
    read->path = file.lexically_normal().string();
    if (position >= 0 && lastSeek_ && lastSeek_->path == file)
        read->seek = lastSeek_;
    reads_.push_back(read);
    std::weak_ptr<bool> alive = alive_;
    workers_.run(
        [file, rate = rate_, read, position, load = load_]
        {
            using Result = base::Result<DecodedAudio>;
            try
            {
                PreviewPace pace(load.get(), read->cancel);
                if (pace.proceed())
                {
                    constexpr auto reserve = SamplePool::kUnitReserve + (16ull << 20);
                    const auto free = base::os::availableMemory();
                    if (free && free < reserve)
                        read->decoded.emplace(Result::failure("Not enough memory for preview"));
                    else if (position >= 0)
                        read->decoded.emplace(readSection(file, position, pace, read->seek));
                    else
                    {
                        const auto limit = free ? std::min<std::uint64_t>(kLimitBytes, free - SamplePool::kUnitReserve)
                                                : static_cast<std::uint64_t>(kLimitBytes);
                        read->decoded.emplace(readStart(file, rate, read->cancel, pace, static_cast<std::int64_t>(limit)));
                    }
                }
                if (pace.busy)
                    read->decoded.emplace(Result::failure("Playback busy. Try preview again."));
            }
            catch (const std::bad_alloc&)
            {
                read->decoded.emplace(Result::failure("Not enough memory for preview"));
            }
            catch (const std::exception&)
            {
                read->decoded.emplace(Result::failure("Cannot preview this song"));
            }
        },
        [this, alive, file, read]
        {
            if (alive.expired())
                return;
            std::erase(reads_, read);
            if (read->cancel.load() || ! read->decoded)
                return; // a superseded buffer was never published
            auto& r = *read->decoded;
            if (! r)
            {
                if (onError)
                    onError(r.error());
                return;
            }
            if (read->seek)
                lastSeek_ = read->seek;
            playClip(file, std::move(r.value().buffer));
        });
}
} // namespace services::library
