#pragma once

#include "base/SongInfo.h"

#include <filesystem>

namespace services::library
{
// Worker only. Malformed or oversized pictures fall back to sidecars, then the normal file icon.
base::SongInfo readSongInfo(const std::filesystem::path& file);
} // namespace services::library
