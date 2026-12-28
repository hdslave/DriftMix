// Worker-only reads for BROWSE. Bound individual requests even when a codec asks
// for a whole seek table. Keep the decoder's exact read semantics across chunks.
#pragma once

#include "services/library/AudioFile.h"
#include "services/store/Pace.h"

#include <algorithm>
#include <cstddef>

namespace services::library
{
template<class Proceed>
std::size_t browserRead(ByteSource& source, std::int64_t offset, void* dst, std::size_t bytes,
                        const Proceed& proceed) noexcept
{
    constexpr std::size_t kChunk = 32 * 1024;
    std::size_t done = 0;
    while (done < bytes && proceed())
    {
        const auto want = std::min(kChunk, bytes - done);
        const auto got = source.read(offset + static_cast<std::int64_t>(done), static_cast<std::byte*>(dst) + done, want);
        done += got;
        store::Pace::point(got);
        if (got < want)
            break;
    }
    return done;
}
} // namespace services::library
