/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include "lighter.h"
#include "blocks.h"
#include "blocks/block_properties.h"
#include "constants.h"
#include "world.h"
#include "world/dimension/dimension.h"
#include "world/generator/chunk_pipeline.h"
#include "world/world_wrapper.h"
#include <atomic>
#include <cassert>
#include <memory>

namespace Lighting {
const float BrightnessArray[16] = { 0.035f, 0.044f, 0.055f, 0.069f, 0.086f, 0.107f, 0.134f, 0.168f,
	                                0.21f,  0.262f, 0.328f, 0.41f,  0.512f, 0.64f,  0.8f,   1.0f };
} // namespace Lighting

// ChunkCache so we don't have to do map lookups for every neighbor access during light propagation.
bool ChunkCache::Refresh(int _ncx, int _ncz, WorldManager& _world) {
	if (_ncx == cx && _ncz == cz)
		return true;
	for (int dx = -1; dx <= 1; ++dx) {
		for (int dz = -1; dz <= 1; ++dz) {
			int tcx = _ncx + dx, tcz = _ncz + dz;
			Chunk* c = nullptr;
			if (region) {
				// Only our claimed chunks
				c = region->GetChunk({ tcx - regionCenter.x, tcz - regionCenter.z });
			} else {
				// Skip chunks a worker owns
				Chunk* fetched = _world.GetChunkRaw({ tcx, tcz });
				bool isBusy = _world.chunkPipeline && _world.chunkPipeline->IsBusy({ tcx, tcz });
				if (fetched && fetched->state.load(std::memory_order_acquire) >= ChunkState::Generated && !isBusy) {
					c = fetched;
				} else if (isBusy) {
					cx = cz = INT_MIN;
					return false;
				}
			}
			grid[dx + 1][dz + 1] = c;
		}
	}
	cx = _ncx;
	cz = _ncz;
	return true;
}

static inline int GetLightDirect(Chunk* _chunk, uint8_t _lx, int _y, uint8_t _lz, LightType _type) {
	if (!_chunk || _y < 0 || _y >= CHUNK_HEIGHT)
		return 0;
	return (_type == LightType::Sky) ? _chunk->GetSkyLight({ _lx, uint8_t(_y), _lz }) : _chunk->GetBlockLight({ _lx, uint8_t(_y), _lz });
}

void Lighter::PropagateLightAt(int _x, int _y, int _z, LightType _type, WorldManager& _world, ChunkCache& _cache) {
	if (_y < 0 || _y >= CHUNK_HEIGHT)
		return;

	if (!_world.dimension->hasSky && _type == LightType::Sky)
		return;

	int cx = _x >> 4, cz = _z >> 4;

	// Refresh the 3x3 cache only when we cross a chunk boundary.
	bool checkBusy = !_cache.Refresh(cx, cz, _world);
	if (checkBusy) {
		// Requeue
		dLightQueue.insert(dLightQueue.begin(), { { _x, _y, _z }, { _x, _y, _z }, _type });
		return;
	}

	Chunk* chunk = _cache.grid[1][1]; // Center
	if (!chunk)
		return;

	const uint8_t lx = uint8_t(_x & 15);
	const uint8_t lz = uint8_t(_z & 15);
	BlockType blockType = chunk->GetBlockType({ lx, uint8_t(_y), lz });
	int opacity = Blocks::blockProperties[blockType].lightOpacity;
	if (opacity == 0)
		opacity = 1;

	// Pick neighbor chunk pointers
	Chunk* cxn = (lx == 0) ? _cache.grid[0][1] : chunk;
	Chunk* cxp = (lx == 15) ? _cache.grid[2][1] : chunk;
	Chunk* czn = (lz == 0) ? _cache.grid[1][0] : chunk;
	Chunk* czp = (lz == 15) ? _cache.grid[1][2] : chunk;

	int lxn = (lx == 0) ? 15 : lx - 1;
	int lxp = (lx == 15) ? 0 : lx + 1;
	int lzn = (lz == 0) ? 15 : lz - 1;
	int lzp = (lz == 15) ? 0 : lz + 1;

	// Cache each neighbor's light value the first time it's read so the later
	// propagation check below doesn't have to re-query the same cell.
	// Order: -x, +x, -y, +y, -z, +z
	int neighborLight[6] = {};
	bool haveNeighbor[6] = { false, false, false, false, false, false };

	auto neighbor = [&](int _i, Chunk* _nc, int _nlx, int _ny, int _nlz) -> int {
		if (!haveNeighbor[_i]) {
			neighborLight[_i] = GetLightDirect(_nc, _nlx, _ny, _nlz, _type);
			haveNeighbor[_i] = true;
		}
		return neighborLight[_i];
	};

	auto scanBest = [&]() -> int {
		int best = 0;
		best = std::max<int>(best, neighbor(0, cxn, lxn, _y, lz));
		best = std::max<int>(best, neighbor(1, cxp, lxp, _y, lz));
		best = std::max<int>(best, neighbor(2, chunk, lx, _y - 1, lz));
		best = std::max<int>(best, neighbor(3, chunk, lx, _y + 1, lz));
		best = std::max<int>(best, neighbor(4, czn, lx, _y, lzn));
		best = std::max<int>(best, neighbor(5, czp, lx, _y, lzp));
		return best;
	};

	int newVal = 0;

	if (_type == LightType::Sky) {
		if (chunk->CanBlockSeeSky({ lx, uint8_t(_y), lz })) {
			newVal = 15;
		} else if (opacity < 15) {
			newVal = std::max<int>(0, scanBest() - opacity);
		}
		int oldVal = chunk->GetSkyLight({ lx, uint8_t(_y), lz });
		if (oldVal == newVal)
			return;
		chunk->SetSkyLight({ lx, uint8_t(_y), lz }, uint8_t(newVal));
		MarkTouched(cx, cz);
	} else {
		int emitted = Blocks::blockProperties[blockType].lightEmission;
		// When we are working within a specific job region, we don't want to treat emmitters in chunks that haven't been lit
		// yet as as actual emmitters. Their light could try and spill into chunks that don't exist yet, so skip them
		// They will be properly lit later
		if (jobRegion && chunk->state.load(std::memory_order_acquire) < ChunkState::Lighting)
			emitted = 0;
		if (opacity < 15) {
			newVal = std::max<int>(emitted, scanBest() - opacity);
		} else {
			newVal = emitted;
		}
		int oldVal = chunk->GetBlockLight({ lx, uint8_t(_y), lz });
		if (oldVal == newVal)
			return;
		chunk->SetBlockLight({ lx, uint8_t(_y), lz }, uint8_t(newVal));
		MarkTouched(cx, cz);
	}

	// Propagate to neighbors. Reuses the cached reads from scanBest() above
	// when it ran (the common opacity < 15 case), so most neighbors here cost
	// zero extra chunk-array lookups instead of a second GetLightDirect call.
	auto maybeQueue = [&](int _nx, int _ny, int _nz, Chunk* _nc, int _nlx, int _nlz, int _i) {
		if (_ny < 0 || _ny >= CHUNK_HEIGHT || !_nc)
			return;
		int expected = std::max<int>(0, newVal - 1);
		if (neighbor(_i, _nc, _nlx, _ny, _nlz) < expected && lightQueue.size() < MAX_LIGHT_QUEUE)
			lightQueue.push_back({ { _nx, _ny, _nz }, { _nx, _ny, _nz }, _type });
	};

	maybeQueue(_x - 1, _y, _z, cxn, lxn, lz, 0);
	maybeQueue(_x + 1, _y, _z, cxp, lxp, lz, 1);
	maybeQueue(_x, _y - 1, _z, chunk, lx, lz, 2);
	maybeQueue(_x, _y + 1, _z, chunk, lx, lz, 3);
	maybeQueue(_x, _y, _z - 1, czn, lx, lzn, 4);
	maybeQueue(_x, _y, _z + 1, czp, lx, lzp, 5);
}

void Lighter::UnlightAt(int _x, int _y, int _z, LightType _type, WorldManager& _world, ChunkCache& _cache, int _light) {
	// Separate function for this since beta's lighting engine can't decrease light values in place
	if (_y < 0 || _y >= CHUNK_HEIGHT)
		return;

	int cx = _x >> 4, cz = _z >> 4;
	bool checkBusy = !_cache.Refresh(cx, cz, _world);
	if (checkBusy) {
		// Requeue
		dUnlightQueue.insert(dUnlightQueue.begin(), { { _x, _y, _z }, _type, _light});
		return;
	}

	Chunk* chunk = _cache.grid[1][1];
	if (!chunk)
		return;

	const uint8_t lx = uint8_t(_x & 15);
	const uint8_t lz = uint8_t(_z & 15);
	if (_light == 0)
		return;

	if (_type == LightType::Sky)
		chunk->SetSkyLight({ lx, uint8_t(_y), lz }, 0);
	else
		chunk->SetBlockLight({ lx, uint8_t(_y), lz }, 0);

	const int ndx[] = { -1, 1, 0, 0, 0, 0 };
	const int ndy[] = { 0, 0, -1, 1, 0, 0 };
	const int ndz[] = { 0, 0, 0, 0, -1, 1 };
	for (int i = 0; i < 6; ++i) {
		int nx = _x + ndx[i];
		int ny = _y + ndy[i];
		int nz = _z + ndz[i];
		if (ny < 0 || ny >= CHUNK_HEIGHT)
			continue;

		int ncx = nx >> 4, ncz = nz >> 4;
		uint8_t nlx = uint8_t(nx & 15), nlz = uint8_t(nz & 15);
		int dx = ncx - _cache.cx, dz = ncz - _cache.cz;
		// unlightCache was just refreshed to pos's chunk, and (nx,ny,nz) is
		// only one block away from pos, so the neighbor chunk is always
		// within the refreshed 3x3 grid; no map-lookup fallback needed.
		assert(dx >= -1 && dx <= 1 && dz >= -1 && dz <= 1);
		Chunk* nc = _cache.grid[dx + 1][dz + 1];
		if (!nc)
			continue;

		const UInt8_3 localPos{nlx, uint8_t(ny), nlz};
		int nVal = (_type == LightType::Sky) ? nc->GetSkyLight(localPos) : nc->GetBlockLight(localPos);
		if (nVal == 0)
			continue;

		if (nVal < _light) {
			if (_type == LightType::Sky)
				nc->SetSkyLight(localPos, 0);
			else
				nc->SetBlockLight(localPos, 0);
			unlightQueue.push_back({ { nx, ny, nz }, _type, nVal });
			// Always re-queue for re-light
			ScheduleLightUpdate({ nx, ny, nz }, _type);
		} else {
			// Neighbor is at least as bright
			ScheduleLightUpdate({ nx, ny, nz }, _type);
		}
	}
}

bool Lighter::ProcessLightQueue(WorldManager& _world, int _maxIterations) {
	if (processingDepth >= 50)
		return !lightQueue.empty();
	++processingDepth;
	// Setup
	ChunkCache cache;
	PrepareCache(cache);
	int iters = 0;
	
	// Unlight updates first
	while (!unlightQueue.empty() && iters < _maxIterations) {
		UnlightUpdate update = unlightQueue.back();
		unlightQueue.pop_back();
		++iters;

		UnlightAt(update.pos.x, update.pos.y, update.pos.z, update.type, _world, cache, update.val);
	}

	// Lighting updates
	PrepareCache(cache);
	iters = 0;
	while (!lightQueue.empty() && iters < _maxIterations) {
		LightRegion region = lightQueue.back();
		lightQueue.pop_back();
		++iters;

		int dx = region.max.x - region.min.x + 1;
		int dy = region.max.y - region.min.y + 1;
		int dz = region.max.z - region.min.z + 1;
		if (dx * dy * dz > 32768)
			continue;

		region.min.y = std::max<int>(region.min.y, 0);
		region.max.y = std::min<int>(region.max.y, CHUNK_HEIGHT - 1);

		for (int x = region.min.x; x <= region.max.x; ++x)
			for (int z = region.min.z; z <= region.max.z; ++z)
				for (int y = region.min.y; y <= region.max.y; ++y)
					PropagateLightAt(x, y, z, region.type, _world, cache);
	}

	--processingDepth;

	// Resize to minimum bound
	// this is ugly...
	if (lightQueue.empty() && lightQueue.capacity() > MIN_LIGHT_QUEUE * 4) {
		std::vector<LightRegion> fresh;
		fresh.reserve(MIN_LIGHT_QUEUE);
		lightQueue.swap(fresh);
	}
	if (unlightQueue.empty() && unlightQueue.capacity() > MIN_LIGHT_QUEUE * 4) {
		std::vector<UnlightUpdate> fresh;
		fresh.reserve(MIN_LIGHT_QUEUE);
		unlightQueue.swap(fresh);
	}
	if (dLightQueue.empty() && dLightQueue.capacity() > MIN_LIGHT_QUEUE * 4) {
		std::vector<LightRegion> fresh;
		fresh.reserve(MIN_LIGHT_QUEUE);
		dLightQueue.swap(fresh);
	}
	if (dUnlightQueue.empty() && dUnlightQueue.capacity() > MIN_LIGHT_QUEUE * 4) {
		std::vector<UnlightUpdate> fresh;
		fresh.reserve(MIN_LIGHT_QUEUE);
		dUnlightQueue.swap(fresh);
	}

	// Add our updates back here
	if (dLightQueue.size() > 0) 
		lightQueue.insert(lightQueue.end(), dLightQueue.begin(), dLightQueue.end());
	if (dUnlightQueue.size() > 0)
		unlightQueue.insert(unlightQueue.end(), dUnlightQueue.begin(), dUnlightQueue.end());
	dLightQueue.clear();
	dUnlightQueue.clear();

	return !lightQueue.empty();
}