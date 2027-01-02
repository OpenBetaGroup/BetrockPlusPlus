/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

// WorldManager: light queries and seeding light for newly arrived chunks.
// Propagation itself is done by the Lighter module (lighter.h).

#include "world.h"
#include "world_wrapper.h"
#include <algorithm>
#include <array>

// Brighter of the sky light (dimmed by _skyOffset) and the block light at a chunk-local position
static uint8_t ComboLight(const Chunk& _chunk, UInt8_3 _local, uint8_t _skyOffset) {
	return uint8_t(std::max(int(_chunk.GetSkyLight(_local)) - int(_skyOffset), int(_chunk.GetBlockLight(_local))));
}

uint8_t WorldManager::GetComboLightValue(Int3 _wpos, bool _offsetNonFullBlocks) {
	if (_offsetNonFullBlocks) {
		BlockType blockType = GetBlockType(_wpos);
		if (blockType == BLOCK_SLAB || blockType == BLOCK_FARMLAND || blockType == BLOCK_STAIRS_WOOD ||
		    blockType == BLOCK_STAIRS_COBBLESTONE) {
			return std::max({ GetComboLightValue(_wpos.WithOffset(Cardinal::Value::Up), false),
			                  GetComboLightValue(_wpos.WithOffset(Cardinal::Value::East), false),
			                  GetComboLightValue(_wpos.WithOffset(Cardinal::Value::West), false),
			                  GetComboLightValue(_wpos.WithOffset(Cardinal::Value::South), false),
			                  GetComboLightValue(_wpos.WithOffset(Cardinal::Value::North), false) });
		}
	}

	if (_wpos.y < 0)
		return 0;
	if (_wpos.y >= CHUNK_HEIGHT)
		_wpos.y = CHUNK_HEIGHT - 1;
	auto* chunk = GetChunkRaw({ _wpos.x >> 4, _wpos.z >> 4 });
	if (!chunk)
		return 15;
	return ComboLight(*chunk, { uint8_t(_wpos.x & 15), uint8_t(_wpos.y), uint8_t(_wpos.z & 15) }, skylightOffset);
}

float WorldManager::GetLightBrightness(Int3 _wpos) {
	static const auto makeTable = [](float _floor) {
		std::array<float, 16> table{};
		for (int i = 0; i <= 15; i++) {
			const float dark = 1.0f - float(i) / 15.0f;
			table[size_t(i)] = (1.0f - dark) / (dark * 3.0f + 1.0f) * (1.0f - _floor) + _floor;
		}
		return table;
	};
	static const std::array<float, 16> overworld = makeTable(0.05f), nether = makeTable(0.1f);
	const auto& table = (dimension && !dimension->hasSky) ? nether : overworld;
	return table[std::min<size_t>(15, GetComboLightValue(_wpos))];
}

uint8_t WorldManager::GetComboLight(const Int3 _wpos) {
	auto* chunk = GetChunkRaw({ _wpos.x >> 4, _wpos.z >> 4 });
	if (!chunk)
		return 15;
	return ComboLight(*chunk, { uint8_t(_wpos.x & 15), uint8_t(_wpos.y), uint8_t(_wpos.z & 15) }, 0);
}

uint8_t WorldManager::GetSkyLight(const Int3 _pos) {
	if (!InBounds(_pos.y))
		return 0;
	auto* chunk = GetChunkRaw({ _pos.x >> 4, _pos.z >> 4 });
	if (!IsChunkValid(chunk))
		return 0;
	return chunk->GetSkyLight({ uint8_t(_pos.x & 15), uint8_t(_pos.y), uint8_t(_pos.z & 15) });
}

uint8_t WorldManager::GetBlockLight(const Int3 _pos) {
	if (!InBounds(_pos.y))
		return 0;
	auto* chunk = GetChunkRaw({ _pos.x >> 4, _pos.z >> 4 });
	if (!IsChunkValid(chunk))
		return 0;
	return chunk->GetBlockLight({ uint8_t(_pos.x & 15), uint8_t(_pos.y), uint8_t(_pos.z & 15) });
}

bool WorldManager::CanBlockSeeSky(const Int3 _pos) {
	auto* chunk = GetChunkRaw({ _pos.x >> 4, _pos.z >> 4 });
	if (!chunk)
		return false;
	return chunk->CanBlockSeeSky({ uint8_t(_pos.x & 15), uint8_t(_pos.y), uint8_t(_pos.z & 15) });
}

// Use the lighter's claimed region if it has one
static Chunk* LightLookup(WorldManager& _world, const Lighter& _lighter, Int32_2 _cpos) {
	if (_lighter.jobRegion)
		return _lighter.jobRegion->GetChunk({ _cpos.x - _lighter.regionCenter.x, _cpos.z - _lighter.regionCenter.z });
	return _world.GetChunkRaw(_cpos);
}

void WorldManager::SeedChunkLighting(Int32_2 _pos, Lighter& _lighter) {
	auto* chunk = LightLookup(*this, _lighter, _pos);
	if (!chunk)
		return;

	// We check each column in the chunk's height against its neighbors, if they differ then we schedule light
	// updates for the vertical column between them.
	// This works like 99% of the time but can miss some edge cases; its fast though!
	if (dimension->hasSky) {
		int bx = _pos.x * CHUNK_WIDTH;
		int bz = _pos.z * CHUNK_WIDTH;
		for (uint8_t x = 0; x < CHUNK_WIDTH; ++x) {
			for (uint8_t z = 0; z < CHUNK_WIDTH; ++z) {
				int wx = bx + x, wz = bz + z;
				int thisH = chunk->GetHeightValue({ x, z });
				const int ndx[] = { -1, 1, 0, 0 };
				const int ndz[] = { 0, 0, -1, 1 };
				for (int i = 0; i < 4; ++i) {
					int nx = wx + ndx[i], nz = wz + ndz[i];
					const Chunk* nchunk = (nx >> 4) == _pos.x && (nz >> 4) == _pos.z
					                          ? chunk
					                          : LightLookup(*this, _lighter, { nx >> 4, nz >> 4 });
					if (!nchunk)
						continue;
					// This fixes a dumb edge cases with not full opaque blocks like leaves and water
					// Water under an overhang next to water exposed to open air would previously fail to spread
					// its light sideways to the water under the overhang, so this fixes it
					for (int y = thisH - 1; y >= 0; --y) {
						const int ours = chunk->GetSkyLight({ x, uint8_t(y), z });
						if (ours <= 1)
							break;
						if (nchunk->GetSkyLight({ uint8_t(nx & 15), uint8_t(y), uint8_t(nz & 15) }) < ours - 1)
							_lighter.ScheduleLightUpdate({ nx, y, nz }, LightType::Sky);
					}
					int neighborH = nchunk->GetHeightValue({ uint8_t(nx & 15), uint8_t(nz & 15) });
					if (neighborH == thisH)
						continue;
					int minY = std::min<int>(thisH, neighborH);
					int maxY = std::max<int>(thisH, neighborH);
					_lighter.ScheduleLightRegion({ nx, minY, nz }, { nx, maxY, nz }, LightType::Sky);
				}
			}
		}
	}

	// Determine Block light emitters
	const int bx = _pos.x * CHUNK_WIDTH;
	const int bz = _pos.z * CHUNK_WIDTH;
	for (int8_t i = BLOCK_AIR; i < BLOCK_MAX; ++i) {
		if (Blocks::blockProperties[i].lightEmission <= 0)
			continue;
		if (!chunk->HasBlockType(BlockType(i)))
			continue;
		// Schedule light updates for all of those
		for (const auto& pos : chunk->FindBlockTypes(BlockType(i)))
			_lighter.ScheduleLightUpdate({ bx + pos.x, pos.y, bz + pos.z }, LightType::Block);
	}
	PropagateChunkLightBorders(_pos, _lighter);
}

void WorldManager::PropagateChunkLightBorders(Int32_2 _cpos, Lighter& _lighter) {
	// Iterate through our chunk borders
	const Cardinal::Value dirs[4] = { Cardinal::Value::West, Cardinal::Value::East, Cardinal::Value::North,
		                              Cardinal::Value::South };
	const Int32_2 bpos = _cpos * CHUNK_WIDTH;
	const Chunk* chunk = LightLookup(*this, _lighter, _cpos);
	if (!chunk)
		return;
	for (auto dir : dirs) {
		Chunk* neighborChunk = LightLookup(*this, _lighter, _cpos.WithOffset(dir));
		if (!neighborChunk)
			continue;

		// Walk the border edge of this chunk that faces the neighbor
		for (int t = 0; t < CHUNK_WIDTH; ++t) {
			// Pick the border column of this chunk (l) and the touching column of the neighbour (n)
			int lx, lz, nx, nz;
			switch (dir) {
			case Cardinal::Value::West:
				lx = 0;
				lz = t;
				nx = CHUNK_WIDTH - 1;
				nz = t;
				break;
			case Cardinal::Value::East:
				lx = CHUNK_WIDTH - 1;
				lz = t;
				nx = 0;
				nz = t;
				break;
			case Cardinal::Value::North:
				lx = t;
				lz = 0;
				nx = t;
				nz = CHUNK_WIDTH - 1;
				break;
			case Cardinal::Value::South:
			default:
				lx = t;
				lz = CHUNK_WIDTH - 1;
				nx = t;
				nz = 0;
				break;
			}

			for (uint8_t y = 0; y < CHUNK_HEIGHT; ++y) {
				// Does our neighbor block have a block light > 0 or sky light > 0?
				// If so, schedule a light update for the block on our side of the border.
				const UInt8_3 lightUpdatePos = { uint8_t(nx), y, uint8_t(nz) };
				if (neighborChunk->GetBlockLight(lightUpdatePos))
					_lighter.ScheduleLightUpdate({ bpos.x + lx, y, bpos.z + lz }, LightType::Block);
				if (neighborChunk->GetSkyLight(lightUpdatePos) > 0 && dimension->hasSky)
					_lighter.ScheduleLightUpdate({ bpos.x + lx, y, bpos.z + lz }, LightType::Sky);

				// Can we spread our light to our neighboring chunk?
				const Int3 outside = Int3{ bpos.x + lx, y, bpos.z + lz }.WithOffset(dir);
				if (neighborChunk->GetBlockLight(lightUpdatePos) + 1 < chunk->GetBlockLight({ uint8_t(lx), y, uint8_t(lz) }))
					_lighter.ScheduleLightUpdate(outside, LightType::Block);
			}
		}
	}
}