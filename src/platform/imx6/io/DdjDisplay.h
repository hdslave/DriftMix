#pragma once

#include "base/threads/ThreadMap.h"
#include "hal/DdjDisplay.h"

#include <functional>

namespace platform::imx6::io
{
// Opener returns an owned, nonblocking hidraw descriptor or -1. Tests use a packet socket.
std::unique_ptr<hal::DdjDisplay> startDdjDisplay(const base::threads::ThreadMap& map,
                                                 std::function<int()> openDisplay = {});
} // namespace platform::imx6::io
