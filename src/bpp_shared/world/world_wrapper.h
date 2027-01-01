/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#pragma once
#include "blocks.h"
#include "chunk.h"
#include "constants.h"
#include "numeric_structs.h"
#include "tile_entities/tile_entity_base.h"
#include "world_access.h"
#include <cstdint>
#include <memory>
#include <unordered_set>

// 3x3 region of chunk pointers, centered on the chunk being populated
struct ChunkPtrRegion {
	std::shared_ptr<Chunk> chunks[3][3];

	Chunk* GetChunk(Int2 _pos) const {
		if (_pos.x < -1 || _pos.x > 1 || _pos.z < -1 || _pos.z > 1)
			return nullptr;
		return chunks[_pos.x + 1][_pos.z + 1].get();
	}
};


// Wrapper for world access during chunk population.
// Holds a 3x3 region of chunk pointers centered on the chunk being populated.
// Chunks are marked inUse on acquire and released on free.
class WorldWrapper : public WorldAccess {
public:
	struct BleedWrite {
		BlockType type;
		Int3 pos;
		uint8_t meta;
	};
	bool dirty[3][3] = {};
	WorldManager& manager;
	ChunkPtrRegion chunkRegion;
	Int2 centerChunkPos;
	std::vector<std::shared_ptr<TileEntity>> createdTileEntities;
	std::vector<BleedWrite> bleedWrites;
	std::unordered_set<Int3> bleedTicks;

	WorldWrapper(WorldManager& _manager, Int2 _centerChunkPos) : manager(_manager), centerChunkPos(_centerChunkPos) {}

	// Grab the 3x3 region. Any chunk that is already inUse is left as nullptr
	// (writes to it will fall through to the deferred path via the manager).
	void GetChunkRegion();
	// Convert a world-space position to a region-local chunk offset (-1..1, -1..1)
	Int2 GetRegionChunkPos(const Int3 _wPos) const;

	int FindTopSolidBlock(const Int2 _wpos) override;
	uint8_t GetHeightValue(const Int2 _wpos) override;
	double GetTemperatureAt(const Int2 _wpos) override;

	double GetHumidityAt(const Int2 _wpos) override;
	BlockType GetBlockType(const Int3 _wpos) override;
	void SetBlock(const Int3 _wpos, const BlockType _type, const uint8_t _meta = 0, const bool _keepTileEntity = false,
	              const bool _updateNeighbors = true) override;
	uint8_t GetSkyLight(const Int3 _wpos) override;
	uint8_t GetBlockLightRaw(const Int3 _wpos) override;

	int64_t GetSeed() const;

	bool CanBlockSeeSky(const Int3 _pos) override {
		auto chunk = chunkRegion.GetChunk(GetRegionChunkPos(_pos));
		if (!chunk)
			return false;
		UInt8_3 localPos = {
			static_cast<uint8_t>(_pos.x & 15),
			static_cast<uint8_t>(_pos.y),
			static_cast<uint8_t>(_pos.z & 15)
		};

		return chunk->CanBlockSeeSky(localPos);
	}

	// Returns true when the world-space Y is within valid chunk bounds.
	static constexpr bool InBounds(int _y) {
		return _y >= 0 && _y < CHUNK_HEIGHT;
	}

	void CreateTileEntity(std::shared_ptr<TileEntity> _tileEntity) override;
};