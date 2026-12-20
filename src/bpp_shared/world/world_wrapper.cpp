/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "world_wrapper.h"
#include "blocks/block_behaviors.h"
#include "blocks/block_properties.h"
#include "blocks/materials.h"
#include "lighter.h"
#include "world.h"
#include <algorithm>
#include <atomic>
#include <functional>
#include <vector>

// Grab the 3x3 region. Any chunk that is already inUse is left as nullptr
// (writes to it will fall through to the deferred path via the manager).
void WorldWrapper::GetChunkRegion() {
	for (int dx = -1; dx <= 1; dx++) {
		for (int dz = -1; dz <= 1; dz++) {
			int ax = centerChunkPos.x + dx;
			int az = centerChunkPos.z + dz;
			auto c = manager.GetChunk({ ax, az });
			if (!c || c->inUse.load()) {
				chunkRegion.chunks[dx + 1][dz + 1] = nullptr;
			} else {
				chunkRegion.chunks[dx + 1][dz + 1] = c;
			}
		}
	}
}

int64_t WorldWrapper::GetSeed() const {
	return manager.seed;
}

// Convert a world-space position to a region-local chunk offset (-1..1, -1..1)
Int2 WorldWrapper::GetRegionChunkPos(const Int3 _wPos) const {
	return { (_wPos.x >> 4) - centerChunkPos.x, (_wPos.z >> 4) - centerChunkPos.z };
}

int WorldWrapper::FindTopSolidBlock(const Int2 _wpos) {
	auto chunk = chunkRegion.GetChunk(GetRegionChunkPos({ _wpos.x, 0, _wpos.z }));
	if (!chunk || chunk->state.load() < ChunkState::Generated)
		return -1;
	uint8_t lx = uint8_t(_wpos.x & 15);
	uint8_t lz = uint8_t(_wpos.z & 15);
	for (uint8_t y = CHUNK_HEIGHT - 1; y > 0; --y) {
		BlockType block = chunk->GetBlock({ lx, y, lz });
		if (block == BlockType::BLOCK_AIR)
			continue;
		Material mat = Blocks::blockProperties[block].material;
		if (mat.isSolid || mat.isLiquid)
			return y + 1;
	}
	return -1;
}

uint8_t WorldWrapper::GetHeightValue(const Int2 _wpos) {
	auto chunk = chunkRegion.GetChunk(GetRegionChunkPos({ _wpos.x, 0, _wpos.z }));
	if (!chunk || chunk->state.load() < ChunkState::Generated)
		return 0;
	return chunk->GetHeightValue({ uint8_t(_wpos.x & 15), uint8_t(_wpos.z & 15) });
}

double WorldWrapper::GetTemperatureAt(const Int2 _wpos) {
	auto chunk = chunkRegion.GetChunk(GetRegionChunkPos({ _wpos.x, 0, _wpos.z }));
	if (!chunk || chunk->state.load() < ChunkState::Generated)
		return 0.5;
	manager.EnsureClimate(*chunk);
	return double(chunk->GetTemperature({ uint8_t(_wpos.x & 15), uint8_t(_wpos.z & 15) }));
}

double WorldWrapper::GetHumidityAt(const Int2 _wpos) {
	auto chunk = chunkRegion.GetChunk(GetRegionChunkPos({ _wpos.x, 0, _wpos.z }));
	if (!chunk || chunk->state.load() < ChunkState::Generated)
		return 0.5;
	manager.EnsureClimate(*chunk);
	return double(chunk->GetHumidity({ uint8_t(_wpos.x & 15), uint8_t(_wpos.z & 15) }));
}

BlockType WorldWrapper::GetBlockId(const Int3 _wpos) {
	if (!InBounds(_wpos.y))
		return BlockType::BLOCK_AIR;
	auto chunk = chunkRegion.GetChunk(GetRegionChunkPos(_wpos));
	if (!chunk)
		return BLOCK_AIR;
	if (chunk->state.load() < ChunkState::Generated)
		return BlockType::BLOCK_AIR;
	return chunk->GetBlock({ uint8_t(_wpos.x & 15), uint8_t(_wpos.y), uint8_t(_wpos.z & 15) });
}

void WorldWrapper::SetBlock(const Int3 _wpos, const BlockType _type, const uint8_t _meta,
                            const bool /*_keepTileEntity*/, const bool /*_updateNeighbors*/) {
	if (!InBounds(_wpos.y))
		return;
	auto chunk = chunkRegion.GetChunk(GetRegionChunkPos(_wpos));
	if (!chunk || chunk->state.load() < ChunkState::Generated) {
		// Outside our locked region
		bleedWrites.push_back({ _type, _wpos, _meta });
		return;
	}

	// Get the local coordinates of this block within the chunk and set it
	const UInt8_2 localXz{ uint8_t(_wpos.x & 15), uint8_t(_wpos.z & 15) };
	const UInt8_3 local{ localXz.x, uint8_t(_wpos.y), localXz.z };
	const auto oldBlock = chunk->GetBlock(local);

	// Then finally set the new block
	chunk->SetBlockRaw(local, _type);
	chunk->SetMetaRaw(local, _meta);
	chunk->isModified = true;
	chunk->RelightColumn(localXz);

	// Mark the touched chunk dirty
	auto rp = GetRegionChunkPos(_wpos);
	dirty[rp.x + 1][rp.z + 1] = true;

	// Mark this block for ticking
	if (Blocks::blockProperties[oldBlock].ticksOnLoad) {
		bleedTicks.insert(_wpos);
	}
}

void WorldWrapper::CreateTileEntity(std::shared_ptr<TileEntity> _te) {
	Chunk* chunk = chunkRegion.GetChunk(GetRegionChunkPos(_te->position));
	if (!chunk) { // outside our claimed region
		return;
	}
	// The job owns this chunk exclusively, so touching its tile entity list is safe here
	_te->chunk = chunk;
	createdTileEntities.push_back(_te);
	chunk->tileEntities.push_back(std::move(_te));
}

uint8_t WorldWrapper::GetSkyLight(const Int3 _wpos) {
	if (!InBounds(_wpos.y))
		return 0;
	auto chunk = chunkRegion.GetChunk(GetRegionChunkPos(_wpos));
	if (!chunk || chunk->state.load() < ChunkState::Generated)
		return 0;
	return chunk->GetSkyLight({ uint8_t(_wpos.x & 15), uint8_t(_wpos.y), uint8_t(_wpos.z & 15) });
}

uint8_t WorldWrapper::GetBlockLightRaw(const Int3 _wpos) {
	if (!InBounds(_wpos.y))
		return 15;
	auto chunk = chunkRegion.GetChunk(GetRegionChunkPos(_wpos));
	if (!chunk || chunk->state.load() < ChunkState::Generated)
		return 15;
	UInt8_3 localPos = { uint8_t(_wpos.x & 15), uint8_t(_wpos.y), uint8_t(_wpos.z & 15) };
	uint8_t skylight = chunk->GetSkyLight(localPos);
	uint8_t blockLight = chunk->GetBlockLight(localPos);
	return blockLight > skylight ? blockLight : skylight;
}