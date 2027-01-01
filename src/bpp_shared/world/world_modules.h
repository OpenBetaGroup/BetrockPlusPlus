/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#pragma once

// Selects which optional modules a WorldManager creates
struct WorldModules {
	// Whether the world will manage the load radius of chunks for unloading
	bool manageChunks = true;
	// Loads chunks from disk, generates missing ones on a worker pool and populates them (ChunkPipeline)
	bool chunkPipeline = true;
	// Delayed block updates such as fluids, redstone and falling blocks (TickScheduler)
	bool scheduledTicks = true;
	// Random block ticks, snowfall/freezing and lightning strikes (RandomTicker)
	bool randomTicks = true;
	// Natural mob spawning (EntitySpawner)
	bool mobSpawning = true;
	// Rain and thunder simulation (WeatherSystem)
	bool weather = true;

	// A world that simulates itself
	static constexpr WorldModules Authoritative() {
		return {};
	}

	static constexpr WorldModules Mirrored() {
		return { .manageChunks = false,
			     .chunkPipeline = false,
			     .scheduledTicks = false,
			     .randomTicks = false,
			     .mobSpawning = false,
			     .weather = false };
	}
};
