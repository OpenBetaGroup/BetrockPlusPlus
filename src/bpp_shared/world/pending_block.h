/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include "base_structs.h"
#include "blocks.h"
#include "numeric_structs.h"

struct PendingBlock {
	Block block{ BLOCK_AIR, 0 };
	Int3 blockPos{ 0, 0, 0 };
	Int2 light{ 0, 15 }; // block light, sky light
};
