#include "services/library/FileAudio.h"

#include "services/library/StreamCursor.h"
#include "services/store/Pace.h"

extern "C"
{
#include <libavcodec/avcodec.h> // lint-ok: bundled FFmpeg codec API
#include <libavformat/avformat.h> // lint-ok: bundled FFmpeg demuxer API
#include <libavutil/samplefmt.h> // lint-ok: bundled FFmpeg sample formats
}

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

namespace services::library
{
// Raw ADTS has no sample table. Entries point to the start of every 32nd
// access unit. Never scan the file for a browser estimate or a preview.
struct AdtsIndex
{
    static constexpr int stride = 32;
    int samples = 0;
    std::vector<std::int64_t> offsets;
};

namespace
{
const char* formatName(AudioContainer type)
{
    switch (type)
    {
    case AudioContainer::M4a: return "mov";
    case AudioContainer::Wma: return "asf";
    case AudioContainer::Ogg: return "ogg";
    case AudioContainer::Aac: return "aac";
    default: return nullptr;
    }
}

bool supported(AudioContainer type, AVCodecID codec)
{
    switch (type)
    {
    case AudioContainer::M4a: return codec == AV_CODEC_ID_AAC || codec == AV_CODEC_ID_ALAC;
    case AudioContainer::Aac: return codec == AV_CODEC_ID_AAC;
    case AudioContainer::Ogg: return codec == AV_CODEC_ID_VORBIS || codec == AV_CODEC_ID_OPUS;
    case AudioContainer::Wma:
        return codec == AV_CODEC_ID_WMAV1 || codec == AV_CODEC_ID_WMAV2 || codec == AV_CODEC_ID_WMAPRO ||
               codec == AV_CODEC_ID_WMALOSSLESS;
    default: return false;
    }
}

int receive(void* opaque, std::uint8_t* dst, int count)
{
    auto& input = *static_cast<StreamCursor*>(opaque);
    if (count <= 0)
        return AVERROR(EINVAL);
    const auto got = StreamCursor::read(opaque, dst, static_cast<std::size_t>(count));
    if (input.broken)
        return AVERROR(EIO);
    return got ? static_cast<int>(got) : AVERROR_EOF;
}

std::int64_t reposition(void* opaque, std::int64_t delta, int origin)
{
    auto& input = *static_cast<StreamCursor*>(opaque);
    origin &= ~AVSEEK_FORCE;
    if (origin == AVSEEK_SIZE)
        return input.size();
    if (input.broken || (origin != SEEK_SET && origin != SEEK_CUR && origin != SEEK_END))
        return AVERROR(EINVAL);
    const auto base = origin == SEEK_CUR ? input.position : origin == SEEK_END ? input.size() : 0;
    if (delta < -base || delta > input.size() - base)
        return AVERROR(EINVAL);
    input.position = base + delta;
    return input.position;
}

class FileAudio final : public CompressedAudio
{
public:
    FileAudio(ByteSource& source, std::int64_t start) : input_{source, start} {}
    ~FileAudio() override
    {
        av_packet_free(&packet_);
        av_frame_free(&block_);
        avcodec_free_context(&decoder_);
        avformat_close_input(&format_);
        if (io_)
            av_freep(&io_->buffer);
        avio_context_free(&io_);
    }

    bool open(AudioContainer type, bool count, const AudioFileInfo* known)
    {
        const char* name = formatName(type);
        const auto* demux = name ? av_find_input_format(name) : nullptr;
        if (! demux)
            return false;
        constexpr int bytes = 32768;
        auto* buffer = static_cast<unsigned char*>(av_malloc(bytes));
        if (! buffer)
            return false;
        io_ = avio_alloc_context(buffer, bytes, 0, &input_, receive, nullptr, reposition);
        if (! io_)
        {
            av_free(buffer);
            return false;
        }

        input_.remaining = StreamCursor::kSeek;
        format_ = avformat_alloc_context();
        if (! format_)
            return false;
        format_->pb = io_;
        format_->flags |= AVFMT_FLAG_CUSTOM_IO;
        format_->io_open = [](AVFormatContext*, AVIOContext**, const char*, int, AVDictionary**) { return AVERROR(EACCES); };
        format_->max_streams = 8;
        format_->max_index_size = 2 * 1024 * 1024;
        format_->probesize = 128 * 1024;
        format_->max_analyze_duration = AV_TIME_BASE / 4;
        if (avformat_open_input(&format_, nullptr, demux, nullptr) < 0 || input_.broken)
            return false;
        if (av_dict_get(format_->metadata, "ASF_Protection_Type", nullptr, 0) ||
            av_dict_get(format_->metadata, "encryption", nullptr, 0))
            return false;
        // ADTS declares its configuration in the packets. Container streams
        // normally already have their configuration and sample count here.
        if (type == AudioContainer::Aac && avformat_find_stream_info(format_, nullptr) < 0)
            return false;
        for (unsigned i = 0; i < format_->nb_streams; ++i)
        {
            auto* stream = format_->streams[i];
            if (stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && supported(type, stream->codecpar->codec_id))
            {
                stream_ = stream;
                break;
            }
        }
        if (! stream_ || input_.broken || stream_->time_base.num <= 0 || stream_->time_base.den <= 0)
            return false;
        const auto* params = stream_->codecpar;
        if (params->ch_layout.nb_channels > 2 || params->sample_rate > 192000 || params->extradata_size > 256 * 1024)
            return false;
        const auto* codec = avcodec_find_decoder(params->codec_id);
        if (! codec)
            return false;
        decoder_ = avcodec_alloc_context3(codec);
        block_ = av_frame_alloc();
        packet_ = av_packet_alloc();
        if (! decoder_ || ! block_ || ! packet_ || avcodec_parameters_to_context(decoder_, params) < 0)
            return false;
        decoder_->pkt_timebase = stream_->time_base;
        decoder_->thread_count = 1;
        if (avcodec_open2(decoder_, codec, nullptr) < 0 || ! next())
            return false;
        if (params->codec_id == AV_CODEC_ID_WMAV1 || params->codec_id == AV_CODEC_ID_WMAV2)
            wmaBlock_ = block_->nb_samples;
        rate_ = block_->sample_rate;
        const auto channels = block_->ch_layout.nb_channels;
        if (rate_ < 4000 || rate_ > 192000 || channels < 1 || channels > 2)
            return false;
        info_.container = type;
        info_.channels = channels;
        info_.sampleRate = rate_;
        info_.bitsPerSample = params->bits_per_raw_sample;
        info_.encoding = PcmEncoding::F32;
        info_.bytesPerFrame = channels * static_cast<int>(sizeof(float));
        first_ = block_->best_effort_timestamp;
        if (first_ == AV_NOPTS_VALUE)
            first_ = 0;

        if (type == AudioContainer::Aac)
        {
            if (known && known->adts)
            {
                if (known->adts->samples != block_->nb_samples)
                    return false;
                info_.adts = known->adts;
                info_.frames = known->frames;
            }
            else if (count && ! indexAdts())
                return false;
        }
        else
        {
            if (stream_->duration > 0)
                info_.frames = toFrames(stream_->duration);
            else if (format_->duration > 0)
                info_.frames = av_rescale(format_->duration, rate_, AV_TIME_BASE);
            if (type == AudioContainer::Ogg && info_.frames > 0)
            {
                if (params->codec_id == AV_CODEC_ID_OPUS)
                    info_.frames -= params->initial_padding;
                else if (first_ > 0)
                    info_.frames -= toFrames(first_);
            }
        }
        if (broken() || info_.frames < 0 || info_.frames / 8192 > input_.size() ||
            info_.frames > static_cast<std::int64_t>(rate_) * 60 * 60 * 24)
            return false;
        // ASF reports a duration in milliseconds, including codec delay.
        // Measure the end once on the loader. Browser probes keep the estimate.
        if (type == AudioContainer::Wma && count && info_.frames > 0)
        {
            const auto tail = std::max<std::int64_t>(0, info_.frames - rate_);
            if (! seek(tail))
                return false;
            const auto n = read(2LL * rate_, nullptr);
            if (broken() || ! n || n == 2LL * rate_)
                return false;
            info_.frames = tail + n;
        }
        return ! count || info_.frames > 0;
    }

    bool broken() const noexcept override { return input_.broken; }

    bool seek(std::int64_t frame) noexcept override
    {
        if (broken() || frame < 0 || (info_.frames && frame >= info_.frames))
            return false;
        if (frame == position_)
            return true;
        // Small forward moves within the current packet are free.
        if (frame > position_ && frame - position_ <= available())
        {
            offset_ += static_cast<int>(frame - position_);
            position_ = frame;
            return true;
        }
        input_.remaining = StreamCursor::kSeek;
        std::int64_t from = 0;
        if (info_.container == AudioContainer::Aac)
        {
            const auto* index = info_.adts.get();
            if (! index)
                return false;
            const auto interval = index->samples * AdtsIndex::stride;
            const auto entry = static_cast<std::size_t>(std::max<std::int64_t>(0, frame - index->samples) / interval);
            if (entry >= index->offsets.size() ||
                av_seek_frame(format_, -1, index->offsets[entry], AVSEEK_FLAG_BYTE) < 0)
                return false;
            from = static_cast<std::int64_t>(entry) * interval;
        }
        else
        {
            // M4A often starts with a negative timestamp. Seek back to
            // the priming packet too so the first overlap is reconstructed.
            const auto earliest = info_.container == AudioContainer::M4a &&
                                  decoder_->codec_id == AV_CODEC_ID_AAC ? -rate_ / 2 : 0;
            // A final Ogg page carries a trimmed granule. Start on
            // an earlier page so its padding cannot shift a cue backwards.
            const bool tail = info_.container == AudioContainer::Ogg && info_.frames - frame < 2LL * rate_;
            const auto preroll = std::max<std::int64_t>(earliest, frame - (tail ? 2 * rate_ : rate_ / 2));
            const auto target = av_rescale_q(preroll, AVRational {1, rate_}, stream_->time_base);
            if (av_seek_frame(format_, stream_->index, target, AVSEEK_FLAG_BACKWARD) < 0)
                return false;
        }
        avcodec_flush_buffers(decoder_);
        av_frame_unref(block_);
        offset_ = 0;
        ended_ = false;
        if (! next())
            return false;
        if (info_.container != AudioContainer::Aac)
        {
            const auto ts = block_->best_effort_timestamp;
            if (ts == AV_NOPTS_VALUE || (first_ > 0 && ts < std::numeric_limits<std::int64_t>::min() + first_) ||
                (first_ < 0 && ts > std::numeric_limits<std::int64_t>::max() + first_))
                return false;
            from = toFrames(ts - first_);
            if (from < -rate_ || from > info_.frames + rate_)
                return false;
            // Fixed-length WMA frames have an exact sample grid. Undo
            // rounding to the nearest ASF tick before skipping samples.
            if (wmaBlock_ && from >= 0)
                from = ((from + wmaBlock_ / 2) / wmaBlock_) * wmaBlock_;
        }
        if (from < -rate_ || from > frame || frame - from > 8LL * rate_)
            return false;
        position_ = from;
        const auto skip = frame - from;
        return read(skip, nullptr) == skip;
    }

    std::int64_t read(std::int64_t frames, float* out) noexcept override
    {
        std::int64_t done = 0;
        while (done < frames && ! broken())
        {
            if (! available() && ! next())
                break;
            const auto n = static_cast<int>(std::min<std::int64_t>(frames - done, available()));
            if (out)
            {
                unpack(out, n);
                out += n * info_.channels;
            }
            done += n;
            offset_ += n;
            position_ += n;
        }
        return done;
    }

private:
    int available() const noexcept { return block_->nb_samples - offset_; }
    std::int64_t toFrames(std::int64_t units) const noexcept
    {
        return av_rescale_q(units, stream_->time_base, AVRational {1, rate_});
    }

    bool next() noexcept
    {
        offset_ = 0;
        input_.remaining = StreamCursor::kFlacBlock;
        for (int packets = 0; packets < 128; ++packets)
        {
            const int rc = avcodec_receive_frame(decoder_, block_);
            if (rc == 0)
            {
                const auto kind = av_get_packed_sample_fmt(static_cast<AVSampleFormat>(block_->format));
                if (block_->nb_samples > 0 && block_->nb_samples <= 65536 &&
                    (kind == AV_SAMPLE_FMT_FLT || kind == AV_SAMPLE_FMT_S16 || kind == AV_SAMPLE_FMT_S32) &&
                    (! rate_ || (rate_ == block_->sample_rate && info_.channels == block_->ch_layout.nb_channels)))
                    return true;
                break;
            }
            if (rc == AVERROR_EOF)
                return false;
            if (rc != AVERROR(EAGAIN) || ended_)
                break;
            const auto got = av_read_frame(format_, packet_);
            if (got < 0)
            {
                if (got != AVERROR_EOF || input_.broken || avcodec_send_packet(decoder_, nullptr) < 0)
                    break;
                ended_ = true;
                continue;
            }
            const bool ok = packet_->stream_index != stream_->index ||
                            (packet_->size <= 4 * 1024 * 1024 && avcodec_send_packet(decoder_, packet_) >= 0);
            av_packet_unref(packet_);
            if (! ok || input_.broken)
                break;
        }
        input_.broken = true;
        return false;
    }

    template<class T> void convert(float* dst, int n, bool planar, float gain) const noexcept
    {
        const auto channels = info_.channels;
        const int stride = planar ? 1 : channels;
        for (int c = 0; c < channels; ++c)
        {
            // AVFrame audio planes are aligned for their declared format.
            const void* plane = block_->extended_data[planar ? c : 0];
            const auto* p = static_cast<const T*>(plane) + offset_ * stride + (planar ? 0 : c);
            for (int i = 0; i < n; ++i)
            {
                const auto sample = static_cast<float>(p[i * stride]) * gain;
                dst[i * channels + c] = std::isfinite(sample) ? sample : 0.0f;
            }
        }
    }

    void unpack(float* out, int n) const noexcept
    {
        const auto fmt = static_cast<AVSampleFormat>(block_->format);
        const bool planar = av_sample_fmt_is_planar(fmt) != 0;
        switch (av_get_packed_sample_fmt(fmt))
        {
        case AV_SAMPLE_FMT_FLT: convert<float>(out, n, planar, 1.0f); break;
        case AV_SAMPLE_FMT_S16: convert<std::int16_t>(out, n, planar, 1.0f / 32768.0f); break;
        case AV_SAMPLE_FMT_S32: convert<std::int32_t>(out, n, planar, 1.0f / 2147483648.0f); break;
        default: break;
        }
    }

    bool indexAdts()
    {
        auto index = std::make_shared<AdtsIndex>();
        index->samples = block_->nb_samples;
        auto buffer = std::make_unique<std::uint8_t[]>(32768);
        std::int64_t start = 0, at = 0;
        std::size_t size = 0;
        const auto length = input_.size();
        int units = 0;
        while (at < length)
        {
            if (at - start > static_cast<std::int64_t>(size) - 7)
            {
                start = at;
                const auto want = static_cast<std::size_t>(std::min<std::int64_t>(32768, length - at));
                size = input_.source.read(input_.start + at, buffer.get(), want);
                store::Pace::point(size);
                if (size != want || size < 7)
                    return false;
            }
            const auto* h = buffer.get() + (at - start);
            if (length - at == 128 && std::memcmp(h, "TAG", 3) == 0)
                break;
            if (h[0] != 0xff || (h[1] & 0xf6) != 0xf0 || (h[6] & 3) != 0) // lint-ok: ADTS raw block count
                return false;
            const auto bytes = ((h[3] & 3) << 11) | (h[4] << 3) | (h[5] >> 5);
            if (bytes < 7 || bytes > length - at || units >= 4 * 1024 * 1024)
                return false;
            if (units % AdtsIndex::stride == 0)
                index->offsets.push_back(at);
            ++units;
            at += bytes;
        }
        info_.frames = static_cast<std::int64_t>(units) * index->samples;
        info_.adts = std::move(index);
        return units > 0;
    }

    StreamCursor input_;
    AVIOContext* io_ = nullptr;
    AVFormatContext* format_ = nullptr;
    AVStream* stream_ = nullptr;
    AVCodecContext* decoder_ = nullptr;
    AVFrame* block_ = nullptr;
    AVPacket* packet_ = nullptr;
    int rate_ = 0, offset_ = 0, wmaBlock_ = 0;
    std::int64_t first_ = 0, position_ = 0;
    bool ended_ = false;
};
} // namespace

base::Result<std::unique_ptr<CompressedAudio>> openFileAudio(ByteSource& source, AudioContainer type, bool countFrames,
                                                            std::int64_t dataOffset, const AudioFileInfo* known)
{
    auto reader = std::make_unique<FileAudio>(source, dataOffset);
    if (! reader->open(type, countFrames, known))
        return base::Error {"Cannot decode this audio stream"};
    return std::unique_ptr<CompressedAudio>(std::move(reader));
}
} // namespace services::library
