/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

// Lighter used by the main world.
#pragma once
#include "chunk.h"
#include "constants.h"
#include "tile_entities/tile_entity_base.h"
#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <numeric_structs.h>
#include <vector>

class WorldManager;
struct ChunkPtrRegion;

enum class LightType : uint8_t {
	Sky,
	Block
};

// A light update entry covering a 3-D axis-aligned region [min, max] inclusive.
struct LightRegion {
	Int3 min{ 0, 0, 0 };
	Int3 max{ 0, 0, 0 };
	LightType type;

	// Returns true if [x1,y1,z1]->[x2,y2,z2] is contained within (or close
	// enough to merge into) this region, expanding it in-place when the volume
	// grows by <=2
	bool TryMerge(int _x1, int _y1, int _z1, int _x2, int _y2, int _z2) {
		if (_x1 >= min.x && _y1 >= min.y && _z1 >= min.z && _x2 <= max.x && _y2 <= max.y && _z2 <= max.z)
			return true;

		if (_x1 < min.x - 1 || _y1 < min.y - 1 || _z1 < min.z - 1)
			return false;
		if (_x2 > max.x + 1 || _y2 > max.y + 1 || _z2 > max.z + 1)
			return false;

		int oldVol = (max.x - min.x + 1) * (max.y - min.y + 1) * (max.z - min.z + 1);
		int nx1 = std::min<int>(min.x, _x1), ny1 = std::min<int>(min.y, _y1), nz1 = std::min<int>(min.z, _z1);
		int nx2 = std::max<int>(max.x, _x2), ny2 = std::max<int>(max.y, _y2), nz2 = std::max<int>(max.z, _z2);
		int newVol = (nx2 - nx1 + 1) * (ny2 - ny1 + 1) * (nz2 - nz1 + 1);
		if (newVol - oldVol > 2)
			return false;

		min = { nx1, ny1, nz1 };
		max = { nx2, ny2, nz2 };
		return true;
	}
};

struct UnlightUpdate {
	Int3 pos{ 0, 0, 0 };
	LightType type;
	int val;
};

// 3x3 grid of chunk pointers centered on a chunk coordinate.
struct ChunkCache {
	Chunk* grid[3][3] = {};
	int cx = INT_MIN, cz = INT_MIN; // chunk coords of center (grid[1][1])

	// Claimed 3x3 for lighting jobs
	const ChunkPtrRegion* region = nullptr;
	Int2 regionCenter{ 0, 0 };

	// Fetch chunk at chunk-coord (tcx, tcz) from the grid.
	Chunk* Get(int _tcx, int _tcz) const {
		int dx = _tcx - cx, dz = _tcz - cz;
		if (dx < -1 || dx > 1 || dz < -1 || dz > 1)
			return nullptr;
		return grid[dx + 1][dz + 1];
	}

	// Refresh the entire 3x3 grid around (ncx, ncz) if the center has changed.
	// Returns false when the center didnt change
	bool Refresh(int _ncx, int _ncz, WorldManager& _world);
};

struct Lighter {
public:
	static constexpr size_t MAX_LIGHT_QUEUE = 1000000;
	static constexpr size_t MIN_LIGHT_QUEUE = 4096;

	Lighter() {
		lightQueue.reserve(MIN_LIGHT_QUEUE);
		unlightQueue.reserve(MIN_LIGHT_QUEUE);
		dLightQueue.reserve(MIN_LIGHT_QUEUE);
		dUnlightQueue.reserve(MIN_LIGHT_QUEUE);
	}

	void PropagateLightAt(int _x, int _y, int _z, LightType _type, WorldManager& _world, ChunkCache& _cache);
	void UnlightAt(int _x, int _y, int _z, LightType _type, WorldManager& _world, ChunkCache& _cache, int _light);

	// Process up to `maxIterations` light-queue entries this call.
	bool ProcessLightQueue(WorldManager& _world, int _maxIterations = INT_MAX);

	// Schedule a single-block update; bypasses merge (used for BFS fan-out).
	void ScheduleLightUpdate(Int3 _pos, LightType _type) {
		if (_pos.y < 0 || _pos.y >= CHUNK_HEIGHT)
			return;
		if (lightQueue.size() < MAX_LIGHT_QUEUE)
			lightQueue.push_back({ _pos, _pos, _type });
	}
	void ScheduleUnlightUpdate(Int3 _pos, LightType _type, int _light) {
		if (_pos.y < 0 || _pos.y >= CHUNK_HEIGHT)
			return;
		if (unlightQueue.size() < MAX_LIGHT_QUEUE)
			unlightQueue.push_back({ _pos, _type, _light });
	}

	// Schedule a region [mn, mx] update with merge/dedup
	void ScheduleLightRegion(Int3 _mn, Int3 _mx, LightType _type) {
		_mn.y = std::max<int>(_mn.y, 0);
		_mx.y = std::min<int>(_mx.y, CHUNK_HEIGHT - 1);
		if (_mn.y > _mx.y)
			return;

		size_t checkCount = std::min<size_t>(lightQueue.size(), size_t(5));
		for (size_t i = 0; i < checkCount; ++i) {
			LightRegion& r = lightQueue[size_t(lightQueue.size() - 1 - i)];
			if (r.type != _type)
				continue;
			if (r.TryMerge(_mn.x, _mn.y, _mn.z, _mx.x, _mx.y, _mx.z))
				return;
		}

		if (lightQueue.size() >= MAX_LIGHT_QUEUE)
			return;
		lightQueue.push_back({ _mn, _mx, _type });
	}

	// Claimed 3x3 for lighting jobs
	const ChunkPtrRegion* jobRegion = nullptr;
	Int2 regionCenter{ 0, 0 };
	// Which region chunks we changed
	uint16_t touched = 0;

	void PrepareCache(ChunkCache& _cache) const {
		_cache.region = jobRegion;
		_cache.regionCenter = regionCenter;
	}
	void MarkTouched(int _cx, int _cz) {
		if (!jobRegion)
			return;
		const int dx = _cx - regionCenter.x, dz = _cz - regionCenter.z;
		if (dx >= -1 && dx <= 1 && dz >= -1 && dz <= 1)
			touched |= uint16_t(1u << ((dx + 1) * 3 + (dz + 1)));
	}

private:
	std::vector<LightRegion> lightQueue;
	std::vector<UnlightUpdate> unlightQueue;
	std::vector<LightRegion> dLightQueue;
	std::vector<UnlightUpdate> dUnlightQueue;
	int processingDepth = 0;
};

namespace Lighting {
extern const float BrightnessArray[16];
} // namespace Lighting