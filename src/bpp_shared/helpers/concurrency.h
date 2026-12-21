/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#pragma once
#include <algorithm>
#include <thread>
#include "gamerules.h"

namespace ThreadAmount {
    inline const unsigned int HARDWARE_THREADS = std::max(1U, std::thread::hardware_concurrency());

    inline const unsigned int CHUNK_SENDER = std::max(1U, HARDWARE_THREADS / 4);

    inline const unsigned int WORLD_GEN = std::max(1U, HARDWARE_THREADS / 4);

    inline const unsigned int REGION_MANAGER = std::max(1U, HARDWARE_THREADS / 4);

    inline const unsigned int POPULATOR = Gamerule::Get<bool>("threaded_population") ? std::max(1U, HARDWARE_THREADS / 4) : 1U;

#ifdef ONLINE_MODE_AUTHENTICATION
    inline const unsigned int ONLINE_AUTH = 1U;
#endif
}