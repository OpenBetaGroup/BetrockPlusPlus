/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

class WorldManager;
struct PlayerSession;
struct OccupancyHandler;
struct Chunk;

// Random per-chunk events in the simulation distance around players: 80 random block ticks per chunk
// (crops, leaves, fire, ...), snowfall and freezing, and lightning strikes during thunderstorms.
struct RandomTicker {
	explicit RandomTicker(uint32_t _seed) : hashCounter(_seed) {}

	void Tick(WorldManager& _world, OccupancyHandler* _occ);

private:
	// Cheap LCG used to pick positions inside a chunk
	uint32_t hashCounter = 0;
	uint32_t NextHash() {
		hashCounter = hashCounter * 3 + 1013904223;
		return hashCounter >> 2;
	}
	std::vector<Chunk*> wanted;
};
