#pragma once

#include "base/SongInfo.h"

#include <cstddef>
#include <span>

namespace services::library
{
inline constexpr std::size_t kPictureLimit = 2u << 20;
bool thumbnail(std::span<const unsigned char> bytes, base::SongInfo& info);
} // namespace services::library
