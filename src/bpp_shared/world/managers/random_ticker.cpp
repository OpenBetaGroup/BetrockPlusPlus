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
#include "player/player_session.h"
#include "world/world.h"
#include <cmath>
#include <unordered_map>

void RandomTicker::Tick(WorldManager& _world, const std::vector<std::shared_ptr<PlayerSession>>& _players) {
	// Build our active set, sized by the simulation distance
	const int simulationDist = _world.GetSimulationDistance();
	const int simulationWidth = (simulationDist * 2) + 1;
	std::unordered_map<Int2, Chunk*> wanted;
	wanted.reserve(_players.size() * int64_t(simulationWidth * simulationWidth));
	for (auto& player : _players) {
		Int2 anchor = { int(std::floor(player->position.x)) >> 4, int(std::floor(player->position.z)) >> 4 };
		for (int dx = -simulationDist; dx <= simulationDist; dx++) {
			for (int dz = -simulationDist; dz <= simulationDist; dz++) {
				Int2 chunkPos = { dx + anchor.x, dz + anchor.z };
				auto chunk = _world.GetChunkRaw(chunkPos);
				if (chunk && chunk->state.load() == ChunkState::Populated)
					wanted[chunkPos] = chunk;
			}
		}
	}

	const WeatherSystem* weather = _world.weatherSystem.get();
	auto& rand = _world.rand;

	for (auto& [cpos, chunk] : wanted) {
		Int2 chunkOrigin = { cpos.x * 16, cpos.z * 16 };

		// Lightning
		if (rand.NextInt(100000) == 0 && weather && weather->IsRaining() && weather->IsThundering()) {
			uint32_t r = NextHash();
			const Int2 column = { chunkOrigin.x + int(r & 15), chunkOrigin.z + int((r >> 8) & 15) };
			const int y = _world.FindTopSolidBlock(column);
			if (_world.CanRainHitSpot({ column.x, y, column.z })) {
				_world.entityManager->AddEntity(std::make_shared<LightningEntity>(
				    &_world, Vec3{ double(column.x), double(y), double(column.z) }));
			}
		}

		// Snowfall and freezing
		if (_world.dimension->hasWeather && rand.NextInt(16) == 0) {
			uint32_t r = NextHash();
			uint8_t lx = uint8_t(r & 15);
			uint8_t lz = uint8_t((r >> 8) & 15);
			Int2 column = { chunkOrigin.x + lx, chunkOrigin.z + lz };

			// y is the block above the top block
			int y = _world.FindTopSolidBlock(column);
			if (y >= 0 && y < CHUNK_HEIGHT && _world.dimension->biomeGetter->BiomeHasSnow(_world.GetBiome(column)) &&
			    chunk->GetBlockLight({ lx, uint8_t(y), lz }) < 10) {
				Int3 top = { column.x, uint8_t(y), column.z };
				Int3 below = { column.x, uint8_t(y- 1), column.z };
				BlockType atId = chunk->GetBlock({ lx, uint8_t(y), lz });
				BlockType belowId = chunk->GetBlock({ lx, uint8_t(y- 1), lz });
				const auto& belowProps = Blocks::blockProperties[belowId];
				const bool raining = weather && weather->IsRaining();

				if (raining && atId == BLOCK_AIR && belowId != BLOCK_AIR && belowId != BLOCK_ICE &&
				    belowProps.isOpaqueCube && belowProps.material.isSolid)
					_world.SetBlock(top, BLOCK_SNOW_LAYER);

				if (belowId == BLOCK_WATER_STILL && chunk->GetMeta({ lx, uint8_t(y - 1), lz }) == 0)
					_world.SetBlock(below, BLOCK_ICE);
			}
		}

		// 80 random block ticks
		for (int i = 0; i < 80; i++) {
			uint32_t randomBlockPos = NextHash();
			uint8_t posX = uint8_t(randomBlockPos & 15);
			uint8_t posZ = uint8_t((randomBlockPos >> 8) & 15);
			uint8_t posY = uint8_t((randomBlockPos >> 16) & 127);
			auto block = chunk->GetBlock({ posX, posY, posZ });
			if (!Blocks::blockProperties[block].ticksOnLoad)
				continue;
			if (auto func = Blocks::blockBehaviors[block].onTick) {
				Int3 worldPos = { chunkOrigin.x + posX, posY, chunkOrigin.z + posZ };
				func(_world, worldPos, chunk->GetMeta({ posX, posY, posZ }), rand);
			}
		}
	}
}
