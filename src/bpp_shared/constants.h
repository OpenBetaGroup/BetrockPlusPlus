/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 * 
*/

#define CHUNK_HEIGHT 128
#define CHUNK_WIDTH 16
#define CHUNK_AREA (CHUNK_WIDTH * CHUNK_WIDTH)
#define CHUNK_VOLUME (CHUNK_WIDTH * CHUNK_WIDTH * CHUNK_HEIGHT)

#define SUB_CHUNK_SIZE 16
#define SUB_CHUNK_VOLUME (SUB_CHUNK_SIZE * SUB_CHUNK_SIZE * SUB_CHUNK_SIZE)
#define SUB_CHUNK_COUNT (CHUNK_HEIGHT / SUB_CHUNK_SIZE)

#define WATER_LEVEL 64
#define NETHER_LAVA_LEVEL 32
// NOTE: Notch just copy-pasted the code for the overworld generator when making the Nether,
// so some values got wrongfully duplicated in the process.
#define NETHER_BIOME_LAVA_LEVEL 64 // Comes about due to a copy-paste error by notch

// Position stored for a player who has never joined
#define NEW_PLAYER_POS_X -1.0
#define NEW_PLAYER_POS_Y -1000000.0
#define NEW_PLAYER_POS_Z -1.0

#define PLAYER_EYE_HEIGHT 1.62
#define MAXIMUM_PLACEMENT_REACH 6.0