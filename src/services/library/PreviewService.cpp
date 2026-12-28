// The BROWSE preview feed (PreviewService.h).
#include "services/library/PreviewService.h"

#include "base/os/Time.h"
#include "services/decks/SongReader.h"
#include "services/library/CompressedAudio.h"
#include "services/library/Decoder.h"
#include "services/library/Locations.h"

#include <algorithm>
#include <array>
#include <optional>
#include <cctype>

namespace services::library
{
namespace fs = std::filesystem;

namespace
{
// A later touch can cancel even a compressed file's seek-index scan. The handle lives only
// on the library worker. No extra decoder, disk request or lock is added to the deck callback.
class SectionSource final : public ByteSource
{
public:
    SectionSource(std::unique_ptr<FileSource> file, const std::atomic<bool>& cancel)
        : file_(std::move(file)), cancel_(cancel)
    {
    }
    std::int64_t size() const noexcept override { return file_->size(); }
    std::size_t read(std::int64_t at, void* dst, std::size_t n) noexcept override
    {
        return cancel_.load(std::memory_order_relaxed) ? 0 : file_->read(at, dst, n);
    }

private:
    std::unique_ptr<FileSource> file_;
    const std::atomic<bool>& cancel_;
};

base::Result<DecodedAudio> readSection(const fs::path& path, int position, const std::atomic<bool>& cancel)
{
    using Result = base::Result<DecodedAudio>;
    auto source = FileSource::open(path);
    if (! source)
        return source.error();
    auto reader = decks::SongReader::open(std::make_unique<SectionSource>(std::move(source.value()), cancel));
    if (! reader)
        return reader.error();
    auto& song = *reader.value();
    const auto start = (song.frames() / 1000) * position + (song.frames() % 1000) * position / 1000;
    if (cancel.load() || ! song.seek(start))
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
        if (cancel.load())
            return Result::failure("Preview cancelled");
        const auto n = song.read(std::min(chunk, frames - i), stereo.data());
        if (n <= 0)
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
base::Result<DecodedAudio> readStart(const fs::path& path, double rate, const std::atomic<bool>& cancel)
{
    using Result = base::Result<DecodedAudio>;
    auto file = FileSource::open(path);
    if (! file)
        return file.error();
    SectionSource source(std::move(file.value()), cancel);
    auto ext = path.extension().string();
    for (auto& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".mp3")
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
                return Result::failure("Unsupported MP3 sample rate");
            DecodedAudio clip;
            clip.buffer.reset(dsp::allocateSampleBuffer(capacity, info.channels, info.sampleRate, dsp::SampleFormat::Int16));
            if (! clip.buffer)
                return Result::failure("Cannot allocate MP3 preview");
            constexpr std::int64_t chunk = 1024;
            std::array<float, chunk * 2> samples {};
            std::int64_t written = 0;
            while (written < capacity && ! cancel.load(std::memory_order_relaxed))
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
            }
            if (! written || cancel.load())
                return Result::failure("Cannot read MP3 preview");
            clip.buffer->frames = written;
            return clip;
        }
    }
    DecodeReport report;
    DecodeOptions options;
    options.maxSeconds = PreviewService::kMaxSeconds;
    options.cancel = &cancel;
    options.limitBytes = PreviewService::kLimitBytes;
    return Decoder::decode(source, rate, report, options);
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
    std::optional<base::Result<DecodedAudio>> decoded;
};

bool PreviewService::loadingFrom(std::string_view root) const noexcept
{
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
    pending_ = enabled_ && ! file.empty();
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
    if (! focused_.empty())
    {
        pending_ = false;
        start(focused_); // LIB-011: switching on plays the focused file once, at once
    }
}

void PreviewService::stop()
{
    supersede();
    pending_ = false;
    playing_.clear();
    paused_ = false;
    if (onPlay)
        onPlay(nullptr);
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
    if (onPlay && onPlay(buffer))
    {
        playing_ = file;
        paused_ = false;
        const double rate = buffer->sampleRate > 0 ? buffer->sampleRate : rate_;
        playingUntil_ = now() + 1000.0 * static_cast<double>(buffer->frames) / rate;
    }
}

void PreviewService::playClip(const fs::path& file, SampleBufferPtr clip)
{
    if (! clip)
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
    if (buffer == nullptr || ! onAudition)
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
    if (file.empty() || position < -1 || position >= 1000)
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
    if (file.empty())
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
    if (position < 0 || position >= 1000 || ! previewing(file))
        return false;
    if (pendingSection_ < 0)
        stop();
    pendingSection_ = position;
    focusAt_ = now();
    return true;
}

bool PreviewService::section(int position)
{
    if (! enabled_ || focused_.empty() || position < 0 || position >= 1000)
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
    auto read = std::make_shared<Read>();
    read->path = file.lexically_normal().string();
    reads_.push_back(read);
    std::weak_ptr<bool> alive = alive_;
    workers_.run(
        [file, rate = rate_, read, position]
        {
            if (read->cancel.load())
                return;
            if (position >= 0)
            {
                read->decoded.emplace(readSection(file, position, read->cancel));
                return;
            }
            read->decoded.emplace(readStart(file, rate, read->cancel));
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
            playClip(file, std::move(r.value().buffer));
        });
}
} // namespace services::library
