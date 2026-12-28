#include "services/library/SongArtwork.h"

#include "services/library/AudioFile.h"
#include "services/library/Thumbnail.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <exception>
#include <string_view>

namespace services::library
{
namespace
{
using Bytes = std::span<const unsigned char>;
using Buffer = std::vector<unsigned char>;
constexpr std::size_t kTagLimit = kPictureLimit + 65536;
constexpr int kMaxChunks = 128;

std::uint32_t be(const unsigned char* p)
{
    return (std::uint32_t{p[0]} << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

std::uint32_t le(const unsigned char* p)
{
    return (std::uint32_t{p[3]} << 24) | (p[2] << 16) | (p[1] << 8) | p[0];
}

std::uint32_t syncSafe(const unsigned char* p)
{
    if ((be(p) & 0x80808080u) != 0)
        return UINT32_MAX;
    return (p[0] << 21) | (p[1] << 14) | (p[2] << 7) | p[3];
}

std::string_view chars(Bytes bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

Buffer read(ByteSource& source, std::int64_t at, std::size_t n)
{
    if (n == 0 || n > kTagLimit || source.size() - at < static_cast<std::int64_t>(n))
        return {};
    Buffer data(n);
    if (source.read(at, data.data(), n) != n)
        return {};
    return data;
}

// Text fields are only labels. Keep the first value and limit the work even for a huge comment.
std::string text(Bytes data, int encoding)
{
    std::string out;
    if (encoding < 0 || encoding > 3)
        return out;
    bool little = false;
    if (encoding == 1 && data.size() >= 2 && ((data[0] == 255 && data[1] == 254) ||
                                               (data[0] == 254 && data[1] == 255)))
    {
        little = data[0] == 255;
        data = data.subspan(2);
    }
    while (! data.empty() && out.size() < 192)
    {
        unsigned c = data.front();
        if (encoding == 1 || encoding == 2)
        {
            if (data.size() < 2)
                break;
            c = little ? data[0] + 256u * data[1] : data[1] + 256u * data[0];
            data = data.subspan(2);
            if (c >= 0xd800 && c <= 0xdfff)
                c = '?';
        }
        else
            data = data.subspan(1);
        if (! c)
            break;
        if (c < 32 || c == 127)
            c = ' ';
        if (c < 128)
            out += static_cast<char>(c);
        else if (encoding == 3)
        {
            const unsigned extra = c >= 240 ? 3 : c >= 224 ? 2 : 1;
            if (c < 194 || c > 244 || data.size() < extra ||
                ! std::ranges::all_of(data.first(extra), [](unsigned char b) { return (b & 192) == 128; }))
                break;
            out += static_cast<char>(c);
            out += chars(data.first(extra));
            data = data.subspan(extra);
        }
        else
        {
            if (c >= 2048)
                out += static_cast<char>(224 | (c >> 12));
            out += static_cast<char>((c < 2048 ? 192 : 128) | ((c >> 6) & 63));
            out += static_cast<char>(128 | (c & 63));
        }
    }
    return out;
}

void field(base::SongInfo& song, std::string_view name, Bytes value, int encoding)
{
    if (name == "TIT2" || name == "TITLE")
        song.title = text(value, encoding);
    else if (name == "TPE1" || name == "ARTIST")
        song.artist = text(value, encoding);
    else if (name == "TALB" || name == "ALBUM")
        song.album = text(value, encoding);
    else if (name == "TBPM" || name == "BPM")
    {
        const auto bpm = text(value, encoding);
        if (bpm.size() <= 12 && bpm.find_first_not_of("0123456789. \t") == std::string::npos)
            song.bpm = bpm;
    }
    else if (name == "TKEY" || name == "INITIALKEY" || name == "KEY")
    {
        const auto key = text(value, encoding);
        if (key.size() <= 24)
            song.key = key;
    }
}

Bytes attachedPicture(Bytes frame)
{
    const auto mimeEnd = chars(frame).find('\0', 1);
    if (mimeEnd == std::string_view::npos || mimeEnd + 2 >= frame.size())
        return {};
    const bool wide = frame[0] == 1 || frame[0] == 2;
    for (auto i = mimeEnd + 2; i + (wide ? 1 : 0) < frame.size(); i += wide ? 2 : 1)
        if (! frame[i] && (! wide || ! frame[i + 1]))
            return frame.subspan(i + (wide ? 2 : 1));
    return {};
}

void id3(ByteSource& source, std::int64_t at, std::int64_t space, base::SongInfo& song, bool pictures)
{
    const auto header = read(source, at, 10);
    if (header.empty() || ! chars(header).starts_with("ID3") || (header[3] != 3 && header[3] != 4))
        return;
    const auto size = syncSafe(header.data() + 6);
    if (size > space - 10)
        return;
    const bool modern = header[3] == 4;
    at += 10;
    const auto end = at + size;
    if (header[5] & 64)
    {
        const auto ext = read(source, at, 4);
        if (ext.empty())
            return;
        at += modern ? syncSafe(ext.data()) : 4LL + be(ext.data());
    }
    // Walk frame headers by offset. A sort never reads or decodes an attached picture.
    std::int64_t image = 0;
    std::size_t imageSize = 0;
    for (int i = 0; i < kMaxChunks && at + 10 <= end; ++i)
    {
        const auto head = read(source, at, 10);
        if (head.empty() || ! head[0])
            break;
        const auto name = chars(head).substr(0, 4);
        const auto length = modern ? syncSafe(head.data() + 4) : be(head.data() + 4);
        at += 10;
        if (length > end - at)
            break;
        if (! head[9] && name == "APIC" && pictures && length <= kTagLimit)
        {
            const auto prefix = read(source, at, std::min(length, 128u));
            const auto mime = chars(prefix).find('\0', 1);
            if (! imageSize || (mime != std::string_view::npos && mime + 1 < prefix.size() && prefix[mime + 1] == 3))
            {
                image = at;
                imageSize = length;
            }
        }
        if (! head[9] && (name == "TBPM" || name == "TKEY" ||
                         (pictures && (name == "TIT2" || name == "TALB" || name == "TPE1"))))
        {
            const auto frame = read(source, at, std::min(length, 512u));
            if (! frame.empty())
                field(song, name, Bytes(frame).subspan(1), frame[0]);
        }
        at += length;
    }
    if (imageSize)
    {
        const auto frame = read(source, image, imageSize);
        if (! frame.empty())
            thumbnail(attachedPicture(frame), song);
    }
}

bool stringBlock(Bytes& data, Bytes& result, bool little)
{
    if (data.size() < 4)
        return false;
    const auto size = little ? le(data.data()) : be(data.data());
    if (size > data.size() - 4)
        return false;
    result = data.subspan(4, size);
    data = data.subspan(4 + size);
    return true;
}

void comments(Bytes data, base::SongInfo& song)
{
    Bytes item;
    if (! stringBlock(data, item, true) || data.size() < 4)
        return;
    const auto count = std::min<unsigned>(le(data.data()), kMaxChunks);
    data = data.subspan(4);
    for (unsigned i = 0; i < count && stringBlock(data, item, true); ++i)
    {
        const auto split = chars(item).find('=');
        if (split > 32)
            continue;
        std::string key(chars(item.first(split)));
        for (auto& c : key)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        field(song, key, item.subspan(split + 1), 3);
    }
}

void flac(ByteSource& source, base::SongInfo& song, bool pictures)
{
    constexpr int kVorbisComment = 4;
    constexpr int kPicture = 6;
    constexpr std::size_t kPictureFieldsBytes = 4 * sizeof(std::uint32_t); // width, height, depth, palette size
    std::int64_t at = 4;
    std::size_t budget = kTagLimit;
    bool front = false;
    for (int i = 0; i < kMaxChunks; ++i)
    {
        const auto head = read(source, at, 4);
        if (head.empty())
            break;
        const auto length = be(head.data()) & 0xffffff;
        const int type = head[0] & 127;
        if ((type == kVorbisComment || (pictures && type == kPicture && ! front)) && length <= budget)
        {
            const auto block = read(source, at + 4, length);
            budget -= length;
            if (type == kVorbisComment)
                comments(block, song);
            else if (block.size() >= 4)
            {
                const bool cover = be(block.data()) == 3;
                Bytes data = Bytes(block).subspan(4), item;
                if ((cover || song.pixels.empty()) && stringBlock(data, item, false) &&
                    stringBlock(data, item, false) && data.size() >= kPictureFieldsBytes)
                {
                    data = data.subspan(kPictureFieldsBytes);
                    if (stringBlock(data, item, false) && thumbnail(item, song))
                        front = cover;
                }
            }
        }
        if (head[0] & 128)
            break;
        at += 4 + length;
    }
}

void tags(ByteSource& source, base::SongInfo& song, bool pictures)
{
    const auto start = read(source, 0, 12);
    if (start.empty())
        return;
    const auto type = chars(start).substr(0, 4);
    if (type.starts_with("ID3"))
        id3(source, 0, source.size(), song, pictures);
    else if (type == "fLaC")
        flac(source, song, pictures);
    else if (type == "RIFF" || type == "FORM")
    {
        std::int64_t at = 12;
        for (int i = 0; i < kMaxChunks; ++i)
        {
            const auto head = read(source, at, 8);
            if (head.empty())
                break;
            const std::int64_t n = type == "RIFF" ? le(head.data() + 4) : be(head.data() + 4);
            if (n > source.size() - at - 8)
                break;
            if (chars(head).starts_with("ID3 ") || chars(head).starts_with("id3 "))
            {
                id3(source, at + 8, n, song, pictures);
                break;
            }
            at += 8 + n + (n % 2); // seek over sample data
        }
    }
}
} // namespace

base::SongInfo readSongTags(ByteSource& source)
{
    base::SongInfo song;
    tags(source, song, false);
    return song;
}

base::SongInfo readSongInfo(const std::filesystem::path& file, bool pictures)
try
{
    base::SongInfo song;
    auto source = FileSource::open(file);
    if (! source)
        return song;
    tags(*source.value(), song, pictures);
    if (pictures && song.pixels.empty())
    {
        const auto dir = file.parent_path();
        const auto name = file.stem().string();
        for (const auto& path : {dir / (name + ".jpg"), dir / (name + ".png"), dir / "cover.jpg",
                                dir / "cover.png", dir / "folder.jpg", dir / "folder.png"})
        {
            auto art = FileSource::open(path);
            if (art && art.value()->size() > 0 && art.value()->size() <= static_cast<std::int64_t>(kPictureLimit))
            {
                const auto data = read(*art.value(), 0, static_cast<std::size_t>(art.value()->size()));
                if (thumbnail(data, song))
                    break;
            }
        }
    }
    return song;
}
catch (const std::exception&)
{
    return {}; // A failed optional cover or tag leaves the filename visible.
}
} // namespace services::library
