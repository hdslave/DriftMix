#pragma once

#include "services/library/CompressedAudio.h"

namespace services::library
{
// A decoder over caller-owned bytes. No file paths or protocols are opened by the demuxer.
base::Result<std::unique_ptr<CompressedAudio>> openFileAudio(ByteSource&, AudioContainer, bool countFrames,
                                                            std::int64_t dataOffset, const AudioFileInfo* known);
} // namespace services::library
