/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include "random_ticker.h"
#include "blocks/block_behaviors.h"
#include "entities/entity_lightning_bolt.h"
#include "helpers/prefetch.h"
#include "occupancy.h"
#include "player/player_session.h"
#include "world/world.h"
#include <array>
#include <cmath>
#include <unordered_map>

static std::array<bool, 256> BuildTickFlags() {
	std::array<bool, 256> flags{};
	for (int i = 0; i < BLOCK_MAX; i++)
		flags[size_t(uint8_t(i))] = Blocks::blockProperties[i].ticksOnLoad;
	return flags;
}

static bool HasTickable(const SubChunk& _section, const std::array<bool, 256>& _flags) {
	if (!_section.blocks)
		return _flags[uint8_t(_section.blockFill)];
	for (int i = 0; i < BLOCK_MAX; i++)
		if (_flags[size_t(i)] && _section.blocks->counts[size_t(i)])
			return true;
	return false;
}

void RandomTicker::Tick(WorldManager& _world, OccupancyHandler* _occ) {
	static const std::array<bool, 256> tickFlags = BuildTickFlags();

	// Build our wanted set, sized by the simulation distance
	this->wanted.clear();
	for (auto& chunkPos : _occ->GetOccupied()) {
		auto chunk = _world.GetChunkRaw(chunkPos.first);
		if (chunk && chunk->state.load() == ChunkState::Lit)
			wanted.push_back(chunk);
	}

	const WeatherSystem* weather = _world.weatherSystem.get();
	auto& rand = _world.rand;

	for (auto& chunk : wanted) {
		const Int2 chunkOrigin = { chunk->cpos.x * 16, chunk->cpos.z * 16 };

		// Lightning
		if (weather && weather->IsRaining() && weather->IsThundering() && rand.NextInt(100000) == 0) {
			uint32_t r = NextHash();
			const Int2 column = { chunkOrigin.x + int(r & 15), chunkOrigin.z + int((r >> 8) & 15) };
			const int y = _world.FindTopSolidBlock(column);
			if (_world.CanRainHitSpot({ column.x, y, column.z })) {
				_world.entityManager->AddEntity(
				    std::make_shared<LightningEntity>(&_world, Vec3{ double(column.x), double(y), double(column.z) }));
			}
		}

		// Snowfall and freezing
		if (_world.dimension->hasWeather && rand.NextInt(16) == 0) {
			uint32_t r = NextHash();
			uint8_t lx = uint8_t(r & 15);
			uint8_t lz = uint8_t((r >> 8) & 15);
			Int2 column = { chunkOrigin.x + lx, chunkOrigin.z + lz };
			// Check if column can even have snow first, skip otherwise
			if (_world.dimension->biomeGetter->BiomeHasSnow(_world.GetBiome(column))) {
				// y is the block above the top block
				int y = _world.FindTopSolidBlock(column);
				if ((y >= 0 && y < CHUNK_HEIGHT) && chunk->GetBlockLight({ lx, uint8_t(y), lz }) < 10) {
					const Int3 top = { column.x, uint8_t(y), column.z };
					const Int3 below = { column.x, uint8_t(y - 1), column.z };
					const BlockType atType = chunk->GetBlockType({ lx, uint8_t(y), lz });
					const BlockType belowType = chunk->GetBlockType({ lx, uint8_t(y - 1), lz });
					const auto& belowProps = Blocks::blockProperties[belowType];
					const bool raining = weather && weather->IsRaining();

					if (raining && atType == BLOCK_AIR && belowType != BLOCK_AIR && belowType != BLOCK_ICE &&
					    belowProps.isOpaqueCube && belowProps.material.isSolid)
						_world.SetBlock(top, BLOCK_SNOW_LAYER);

					if (belowType == BLOCK_WATER_STILL && chunk->GetBlockMeta({ lx, uint8_t(y - 1), lz }) == 0)
						_world.SetBlock(below, BLOCK_ICE);
				}
			}
		}

		constexpr int TICKS_PER_CHUNK = 80;
		uint8_t picksX[TICKS_PER_CHUNK] = {}, picksY[TICKS_PER_CHUNK] = {}, picksZ[TICKS_PER_CHUNK] = {};

		int pickCount = 0;

		for (SubChunk& section : chunk->subChunks)
			if (section.tickState == SubChunk::TickState::Unknown)
				section.tickState = HasTickable(section, tickFlags) ? SubChunk::TickState::Yes
				                                                    : SubChunk::TickState::No;

		// Start loading things into the cpu cache
		// And pick our block positions
		for (int i = 0; i < TICKS_PER_CHUNK; i++) {
			uint32_t randomBlockPos = NextHash();
			const uint8_t posY = uint8_t((randomBlockPos >> 16) & 127);
			const SubChunk& section = chunk->subChunks[size_t(posY >> 4)];
			if (section.tickState == SubChunk::TickState::No)
				continue;
			picksX[pickCount] = uint8_t(randomBlockPos & 15);
			picksZ[pickCount] = uint8_t((randomBlockPos >> 8) & 15);
			picksY[pickCount] = posY;
			if (section.blocks)
				Prefetch(&section.blocks->types[size_t(
				    SubChunk::LocalIndex({ picksX[pickCount], picksY[pickCount], picksZ[pickCount] }))]);
			pickCount++;
		}

		// Tick our picks
		for (int i = 0; i < pickCount; i++) {
			const uint8_t posX = picksX[i], posY = picksY[i], posZ = picksZ[i];
			BlockType block = chunk->GetBlockType({ posX, posY, posZ });
			if (!tickFlags[uint8_t(block)])
				continue;
			if (auto func = Blocks::blockBehaviors[block].onTick) {
				Int3 worldPos = { chunkOrigin.x + posX, posY, chunkOrigin.z + posZ };
				func(_world, worldPos, chunk->GetBlockMeta({ posX, posY, posZ }), rand);
			}
		}
	}
}