#pragma once

#include "base/FileOrder.h"
#include "base/SongTags.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace app
{
// Read sort metadata on the listing worker, outside the comparison.
struct FileOrderKey
{
    std::string name;
    bool folder = false;
    std::uint32_t plays = 0;
    std::optional<std::filesystem::file_time_type> written;
    std::optional<std::uintmax_t> bytes;
    std::shared_ptr<base::SongTags> music {};

    void prepare(const std::filesystem::path& file)
    {
        if (file.empty())
            return;
        std::error_code ec;
        const auto when = std::filesystem::last_write_time(file, ec);
        if (! ec)
            written = when;
        if (! folder)
        {
            const auto size = std::filesystem::file_size(file, ec);
            if (! ec)
                bytes = size;
        }
    }

    int compare(const FileOrderKey& other, base::FileOrder order) const
    {
        if (folder != other.folder)
            return folder ? -1 : 1;
        if ((order == base::FileOrder::Smallest || order == base::FileOrder::Largest) && bytes != other.bytes)
        {
            if (! bytes || ! other.bytes)
                return bytes ? -1 : 1;
            return (*bytes < *other.bytes) == (order == base::FileOrder::Smallest) ? -1 : 1;
        }
        if (! folder && base::playOrder(order) && plays != other.plays)
            return (plays < other.plays) == (order == base::FileOrder::PlaysUp) ? -1 : 1;
        if (! folder && base::musicOrder(order))
        {
            const bool tempo = base::tempoOrder(order);
            const bool descending = order == base::FileOrder::BpmDown || order == base::FileOrder::KeyDown;
            const int a = music ? (tempo ? music->tempo : music->key) : 0;
            const int b = other.music ? (tempo ? other.music->tempo : other.music->key) : 0;
            if (a != b)
            {
                if (! a || ! b)
                    return a ? -1 : 1;
                return (a < b) != descending ? -1 : 1;
            }
        }
        if (order == base::FileOrder::Sequence && written != other.written)
            return written > other.written ? -1 : 1;
        return order == base::FileOrder::ZToA ? base::compareNatural(other.name, name)
                                             : base::compareNatural(name, other.name);
    }
};
} // namespace app
