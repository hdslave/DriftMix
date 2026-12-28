#pragma once

#include "base/SongInfo.h"

#include <filesystem>

namespace services::library
{
// Worker only. With pictures disabled, skip covers and sidecars while indexing the library.
base::SongInfo readSongInfo(const std::filesystem::path& file, bool pictures = true);
} // namespace services::library
