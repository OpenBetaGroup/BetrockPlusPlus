/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 * Copyright (c) 2026, Tad Walter <spacethaddeus@gmail.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

// WorldManager core: module setup, ticking, chunk residency, saving and tile entities.
// Blocks, lighting, environment and collision live in the other world_*.cpp files.
#include "world.h"
#include "addon/addon_impl.h"
#include "addon/addon_manager.h"
#include "addon_api.h"
#include "entities/entity_item.h"
#include "enums/items.h"
#include "inventory/item_stack.h"
#include "logger.h"
#include "logstream.h"
#include "managers/redstone_manager.h"
#include "player/player_session.h"
#include "server.h"
#include <algorithm>
#include <chrono>
#include <format>

WorldManager::WorldManager(Server* _server, const WorldModules& _modules) : server(_server) {
	entityManager = std::make_unique<EntityManager>();
	entityManager->world = this;
	tileEntityManager = std::make_unique<TileEntityManager>();
	lightManager = std::make_unique<Lighter>();

	if (_modules.chunkPipeline)
		chunkPipeline = std::make_unique<ChunkPipeline>(*this);
	if (_modules.scheduledTicks) {
		tickScheduler = std::make_unique<TickScheduler>();
		tickScheduler->world = this;
	}
	if (_modules.randomTicks)
		randomTicker = std::make_unique<RandomTicker>(uint32_t(rand.NextInt()));
	if (_modules.mobSpawning)
		entitySpawner = std::make_unique<EntitySpawner>();
	if (_modules.weather)
		weatherSystem = std::make_unique<WeatherSystem>();
	this->manageChunks = _modules.manageChunks;
}

WorldManager::~WorldManager() {
	// Stop the generation workers first; they read the dimension and chunk state
	chunkPipeline.reset();
}

void WorldManager::Tick(const std::vector<std::shared_ptr<PlayerSession>>& _players, bool _advanceSimulation,
                        TickProfiler* _profiler) {
	// Runs _fn, charging its time to _task when profiling
	auto timed = [_profiler](TickTask _task, auto&& _fn) {
		if (!_profiler) {
			_fn();
			return;
		}
		const auto start = std::chrono::steady_clock::now();
		_fn();
		_profiler->Record(_task, std::chrono::steady_clock::now() - start);
	};

	if (_advanceSimulation && Gamerule::Get<bool>(Gamerule::Id::AdvanceTime)) {
		timed(TickTask::Environment, [&] {
			++elapsedTicks;
			UpdateSkylightOffset();
		});
	}

	// Update our occupancy map
	timed(TickTask::Occupancy, [&] { occupancyHandler.Update(_players); });

	// Integrate finished generation and loads before anything reads chunks
	if (chunkPipeline) {
		timed(TickTask::ChunkLoading, [&] {
			chunkPipeline->DrainGenQueue();
			chunkPipeline->DrainLoadQueue();
		});
	}

	if (_advanceSimulation) {
		timed(TickTask::BlockUpdates, [&] {
			ReplayDeferredUpdates();
			if (tickScheduler)
				tickScheduler->Tick();
		});
		if (entitySpawner)
			timed(TickTask::MobSpawning, [&] { entitySpawner->TrySpawnEntities(*this, &occupancyHandler); });
		if (randomTicker)
			timed(TickTask::RandomTicks, [&] { randomTicker->Tick(*this, &occupancyHandler); });
		timed(TickTask::EntityTicks,
		      [&] { entityManager->Tick(_profiler && _profiler->EntityProfilingEnabled() ? _profiler : nullptr); });
		timed(TickTask::BlockEntityTicks, [&] { tileEntityManager->TickTileEntities(*this); });
		if (weatherSystem && dimension->hasWeather)
			timed(TickTask::Environment, [&] { weatherSystem->Tick(rand); });
		if (regionManager && tickScheduler && tickScheduler->currentTick % 40 == 0)
			timed(TickTask::Autosave, [&] { AutosaveChunks(tickScheduler->currentTick % 600 == 0); });
	}

	timed(TickTask::ChunkUnloading, [&] {
		if (manageChunks)
			UpdateLoadRadius();
	});

	timed(TickTask::ChunkLoading, [&] {
		if (chunkPipeline)
			chunkPipeline->PopulateReady(Gamerule::Get<int32_t>(Gamerule::Id::PopulationPerTick));
		lightManager->ProcessLightQueue(*this, Gamerule::Get<int32_t>(Gamerule::Id::LightUpdatesPerTick));
		if (regionManager)
			regionManager->PumpPipeline();
		// Start new loads/generation for the chunks players now want
		if (chunkPipeline)
			chunkPipeline->Pump(_players);
	});
}

void WorldManager::ReplayDeferredUpdates() {
	replayingDeferred = true;
	while (!deferredUpdates.empty()) {
		auto update = deferredUpdates.front();
		deferredUpdates.pop_front();
		if (update.type == DeferredUpdateType::Neighbors)
			NotifyNeighborsOfUpdate(update.position, update.block);
		else
			RedstoneManager::TriggerRedstoneUpdate(*this, update.position, update.block, update.oldBlock);
	}
	replayingDeferred = false;
}

bool WorldManager::ShouldSaveChunk(const Int32_2 _pos, const Chunk& _chunk, const bool _saveIfEntities) {
	ChunkState s = _chunk.state.load();
	if (s < ChunkState::Generated)
		return false;
	// Worker owns it, save later
	if (chunkPipeline && chunkPipeline->IsBusy(_pos))
		return false;
	return _chunk.isModified || (_saveIfEntities && entityManager->ChunkHasEntities(_pos));
}

void WorldManager::AutosaveChunks(const bool _saveIfEntities) {
	if (!regionManager)
		return;

	// Remember entity saves until the next refill
	if (_saveIfEntities)
		saveEntitiesPending = true;

	// Queue is empty, so start a new lap
	if (saveQueue.empty()) {
		for (auto& [pos, chunk] : chunks)
			if (ShouldSaveChunk(pos, *chunk, saveEntitiesPending))
				saveQueue.push_back(pos);
		saveEntitiesPending = false;
	}

	size_t saved = 0;
	size_t checks = saveQueue.size(); // so busy chunks can't loop us forever
	while (!saveQueue.empty() && saved < MAX_AUTOSAVE_CHUNKS && checks-- > 0) {
		const Int32_2 pos = saveQueue.front();
		saveQueue.pop_front();

		// Unloaded since it was queued (unloading saves it)
		auto it = chunks.find(pos);
		if (it == chunks.end())
			continue;

		// Busy chunks go to the back of the line
		if (chunkPipeline && chunkPipeline->IsBusy(pos)) {
			saveQueue.push_back(pos);
			continue;
		}

		// Already saved, or nothing to save anymore
		if (!ShouldSaveChunk(pos, *it->second, true))
			continue;

		regionManager->SaveChunk(it->second, false);
		it->second->isModified = false;
		++saved;
	}
}

void WorldManager::SaveChunks(const bool _saveIfEntities, const bool _deleteEntities) {
	if (!regionManager)
		return;
	for (auto& [pos, chunk] : chunks) {
		ChunkState s = chunk->state.load();
		if (s < ChunkState::Generated)
			continue;
		if (s == ChunkState::Generating || s == ChunkState::Loading)
			continue;
		// Worker owns it, save later
		if (chunkPipeline && chunkPipeline->IsBusy(pos))
			continue;
		if (chunk->isModified || (entityManager->ChunkHasEntities(pos) && _saveIfEntities))
			regionManager->SaveChunk(chunk, _deleteEntities);
		chunk->isModified = false;
	}
}

void WorldManager::Shutdown() {
	if (!regionManager)
		return;
	Logger::Info << "Saving chunks for level " << int(dimension->id) << "...\n";

	// Finish running jobs
	if (chunkPipeline)
		chunkPipeline->FinishJobs();

	// Make sure lighting is up to date
	lightManager->ProcessLightQueue(*this);

	// Save
	SaveChunks(/*SaveIfEntities=*/true, /*Delete Entities On Save=*/true);

	// For every position that still has pending bleed writes, forceload or forcegenerate the chunk, apply the
	// writes, then save it. Without a pipeline there's no way to bring those chunks in, so they're dropped.
	while (chunkPipeline && !pendingBleedWrites.empty()) {
		Int32_2 cpos = pendingBleedWrites.begin()->first;

		// Insert a placeholder if not already in the map
		if (!chunks.contains(cpos)) {
			auto c = std::make_shared<Chunk>();
			c->cpos = cpos;
			chunks.emplace(cpos, std::move(c));
		}

		// Wait until the chunk is ready
		while (chunks[cpos]->state.load() < ChunkState::Generated)
			chunkPipeline->RunBlockingPass(/*_populateAndLight=*/false);

		// Apply the pending writes
		FlushBleedWrites();

		// Make sure lighting is up to date
		lightManager->ProcessLightQueue(*this);

		// Save it
		auto& chunk = chunks[cpos];
		if (chunk->isModified) {
			regionManager->SaveChunk(chunk);
			chunk->isModified = false;
		}
	}

	// Flush everything to disk and wait for IO to finish
	regionManager->FlushAll();
}

void WorldManager::UpdateLoadRadius() {
	const auto unloadStart = std::chrono::steady_clock::now();
	size_t unloadedNow = 0;
	auto& wanted = this->occupancyHandler.GetRender();

	// Add placeholders for chunks we want
	for (const auto& pos : wanted) {
		if (!chunks.contains(pos)) {
			auto c = std::make_shared<Chunk>();
			c->cpos = pos;
			chunks.emplace(pos, std::move(c));
		}
	}

	// Remove chunks we don't want, At most UNLOAD_BUDGET of main-thread time per tick
	constexpr auto UNLOAD_BUDGET = std::chrono::milliseconds(4);
	for (auto it = chunks.begin(); it != chunks.end();) {
		if (unloadedNow && (unloadedNow & 15) == 0 && std::chrono::steady_clock::now() - unloadStart > UNLOAD_BUDGET)
			break;
		if (wanted.contains(it->first) || it->second->spawnChunk) {
			++it;
			continue;
		}

		// Worker owns it, unload later
		if (chunkPipeline && chunkPipeline->IsBusy(it->first)) {
			++it;
			continue;
		}

		ChunkState s = it->second->state.load();
		if (s < ChunkState::Generated) {
			if (regionManager)
				regionManager->DiscardChunk(it->first);
			entityManager->PruneEmptyContainer(it->first);
			if (chunkPipeline)
				chunkPipeline->Forget(it->first);
			it = chunks.erase(it);
			InvalidateChunkCache();
			continue;
		}

		// This chunk is actually leaving simulation so force unload entities
		if (regionManager && (it->second->isModified || entityManager->ChunkHasEntities(it->second->cpos))) {
			regionManager->SaveChunk(it->second, /*unloadingEntities=*/true, /*leavingMemory=*/true);
			it->second->isModified = false;
		}

		entityManager->EraseContainer(it->first);
		if (chunkPipeline)
			chunkPipeline->Forget(it->first);
		if (server) {
			bp_world_chunk_unloaded_event event{ .world = reinterpret_cast<bp_world*>(this),
				                                 .chunkPos = bp_vec2i{ it->first.x, it->first.z } };
			server->GetAddonManager().Broadcast(&bp_addon_events::worldChunkUnloaded, event);
		}
		it = chunks.erase(it);
		++unloadedNow;
	}
	InvalidateChunkCache();
}

void WorldManager::InitSpawn() {
	if (!chunkPipeline) {
		spawnPoint = { 0, 64, 0 };
		return;
	}

	auto canCoordinateBeSpawn = [&](int _x, int _z) -> bool {
		if (GetFirstUncoveredBlock(_x, _z) == BlockType::BLOCK_INVALID) {
			// Force generate this chunk so we can check the block type.
			auto pos = Int32_2{ _x >> 4, _z >> 4 };
			auto chunk = std::make_shared<Chunk>();
			chunk->cpos = pos;
			chunks[pos] = std::move(chunk);
			InvalidateChunkCache();
			while (GetFirstUncoveredBlock(_x, _z) == BlockType::BLOCK_INVALID)
				chunkPipeline->RunBlockingPass(/*_populateAndLight=*/false);
		}
		return GetFirstUncoveredBlock(_x, _z) == BlockType::BLOCK_SAND;
	};

	int sx = 0;
	int sz = 0;
	int tries = 0;
	for (; !canCoordinateBeSpawn(sx, sz); sz += rand.NextInt(64) - rand.NextInt(64)) {
		sx += rand.NextInt(64) - rand.NextInt(64);
		if (tries > 1000) {
			sx = 0;
			sz = 0;
			break;
		}
		tries++;
	}
	spawnPoint = { sx, 64, sz };
	chunks.clear(); // Clear all chunks so we can start fresh from the spawn area
	InvalidateChunkCache();
}

void WorldManager::InitWorldSeed(int64_t _seed) {
	seed = _seed;
	// Update the dimension with this seed
	dimension->UpdateSeed(_seed);
}

void WorldManager::SetViewRadius(int _viewRadius) {
	int newViewRadius = std::max(3, _viewRadius);
	viewRadius = newViewRadius;
	simulationRadius = std::min(9, newViewRadius);
	occupancyHandler.SetOccupancyDistance(simulationRadius, viewRadius);
}

Int3 WorldManager::GetSpawnPoint(bool _adjust) {
	if (!_adjust)
		return spawnPoint;
	int sx = spawnPoint.x;
	int sz = spawnPoint.z;
	const int32_t radius = Gamerule::Get<int32_t>(Gamerule::Id::RespawnRadius);
	if (radius > 0) {
		sx += rand.NextInt(radius * 2) - radius;
		sz += rand.NextInt(radius * 2) - radius;
	}
	int sy = FindTopSolidBlock({ sx, sz });
	return { sx, sy, sz };
}

bool WorldManager::AABBinValidChunks(const AABB& _collider) {
	int minCX = MathHelper::FloorDouble(_collider.minX) >> 4;
	int maxCX = MathHelper::FloorDouble(_collider.maxX + 1.0) >> 4;
	int minCZ = MathHelper::FloorDouble(_collider.minZ) >> 4;
	int maxCZ = MathHelper::FloorDouble(_collider.maxZ + 1.0) >> 4;

	for (int cx = minCX; cx <= maxCX; cx++) {
		for (int cz = minCZ; cz <= maxCZ; cz++) {
			if (!IsChunkValid(GetChunkRaw({ cx, cz })))
				return false;
		}
	}
	return true;
}

// ---- Tile entities ----

std::shared_ptr<TileEntity>* WorldManager::FindTileEntity(Int3 _pos) {
	Chunk* chunk = GetChunkRaw({ _pos.x >> 4, _pos.z >> 4 });
	if (!chunk)
		return nullptr;
	for (auto& te : chunk->tileEntities) {
		if (te && te->position == _pos)
			return &te;
	}
	return nullptr;
}

void WorldManager::CreateTileEntity(std::shared_ptr<TileEntity> _tileEntity) {
	Int32_2 cpos{ _tileEntity->position.x >> 4, _tileEntity->position.z >> 4 };
	Chunk* chunk = GetChunkRaw(cpos);
	if (!chunk)
		return;
	_tileEntity->chunk = chunk;
	tileEntityManager->InitializeTileEntity(_tileEntity);  // weak_ptr added if canTick
	chunk->tileEntities.push_back(std::move(_tileEntity)); // chunk takes ownership
}

void WorldManager::RegisterChunkTileEntities(Chunk* _chunk) {
	for (auto& te : _chunk->tileEntities) {
		if (te) {
			tileEntityManager->InitializeTileEntity(te);
			te->chunk = _chunk;
		}
	}
}

void WorldManager::RemoveTileEntity(Int3 _pos) {
	Chunk* chunk = GetChunkRaw({ _pos.x >> 4, _pos.z >> 4 });
	if (!chunk)
		return;
	auto& tes = chunk->tileEntities;
	tes.erase(std::remove_if(tes.begin(), tes.end(),
	                         [&](const std::shared_ptr<TileEntity>& _te) { return _te && _te->position == _pos; }),
	          tes.end());
}

// ---- Gameplay helpers ----

void WorldManager::DoExplosion(Entity* _exploder, Vec3 _position, float _size, bool _doFire) {
	auto result = Explosion::DoExplosion(*this, _exploder, _position, _size, _doFire);
	if (onExplosion)
		onExplosion(_position, _size, result, _exploder);
}

void WorldManager::DropInventory(Inventory& _inventory, Int3 _wpos) {
	// Drop an inventory at a given block coordinate
	for (auto& stack : _inventory.slots) {
		if (stack.id == Items::INVALID)
			continue;

		float offsetX = rand.NextFloat() * 0.8f + 0.1f;
		float offsetY = rand.NextFloat() * 0.8f + 0.1f;
		float offsetZ = rand.NextFloat() * 0.8f + 0.1f;

		while (stack.count > 0) {
			int countDecrement = rand.NextInt(21) + 10;
			countDecrement = std::min(countDecrement, int(stack.count));
			stack.count -= countDecrement;

			Vec3 spawnPos = { _wpos.x + offsetX, _wpos.y + offsetY, _wpos.z + offsetZ };

			std::shared_ptr<ItemEntity> newItem = std::make_shared<ItemEntity>(spawnPos);
			newItem->itemStack = { .id = stack.id, .count = ItemAmount(countDecrement), .data = stack.data };

			// Random velocity
			float velocity = 0.05f;
			newItem->velocity.x = rand.NextDouble() * velocity;
			newItem->velocity.y = rand.NextDouble() * velocity + 0.2f;
			newItem->velocity.z = rand.NextDouble() * velocity;
			entityManager->AddEntity(newItem);
		}

		// Clear this stack
		stack = {};
	}
}