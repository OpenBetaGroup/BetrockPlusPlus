/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "chunk_pipeline.h"
#include "addon/addon_impl.h"
#include "addon/addon_manager.h"
#include "addon_api.h"
#include "chunk.h"
#include "player/player_session.h"
#include "server.h"
#include "world/dimension/dimension.h"
#include "world/generator/generator.h"
#include "world/storage/region_manager.h"
#include "world/world.h"
#include "world/world_wrapper.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <limits>
#include <unordered_map>

// Offsets in a square spiral around the origin, nearest ring first
static const std::vector<Int2>& SpiralOffsets(int _radius) {
	static std::unordered_map<int, std::vector<Int2>> cache;
	auto it = cache.find(_radius);
	if (it != cache.end())
		return it->second;

	static constexpr int dirs[4][2] = { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 } };
	std::vector<Int2> out;
	out.reserve(size_t((_radius * 2 + 1) * (_radius * 2 + 1)));
	out.push_back({ 0, 0 });
	int x = 0, z = 0, d = 0;
	for (int len = 1; len <= _radius * 2; ++len) {
		for (int leg = 0; leg < 2; ++leg) {
			const int* dir = dirs[d++ % 4];
			for (int i = 0; i < len; ++i) {
				x += dir[0];
				z += dir[1];
				out.push_back({ x, z });
			}
		}
	}
	d %= 4;
	for (int i = 0; i < _radius * 2; ++i) {
		x += dirs[d][0];
		z += dirs[d][1];
		out.push_back({ x, z });
	}
	return cache.emplace(_radius, std::move(out)).first->second;
}

ChunkPipeline::~ChunkPipeline() {
	// Workers reference the world and this object, so they must finish before either goes away
	pool.wait();
}

void ChunkPipeline::PostGenResult(std::shared_ptr<Chunk> _chunk) {
	std::lock_guard lk(genDoneMutex);
	genDoneQueue.push_back(std::move(_chunk));
}

bool ChunkPipeline::CanPopulate(Int32_2 _pos) const {
	auto* chunk = world.GetChunkRaw(_pos);
	if (!WorldManager::IsChunkValid(chunk) || chunk->isTerrainPopulated)
		return false;
	return WorldManager::IsChunkValid(world.GetChunkRaw({ _pos.x + 1, _pos.z })) &&
	       WorldManager::IsChunkValid(world.GetChunkRaw({ _pos.x, _pos.z + 1 })) &&
	       WorldManager::IsChunkValid(world.GetChunkRaw({ _pos.x + 1, _pos.z + 1 }));
}

void ChunkPipeline::RunBlockingPass(bool _populateAndLight) {
	Pump({});
	pool.wait();
	DrainGenQueue();
	if (world.regionManager) {
		world.regionManager->iopool.wait();
		DrainLoadQueue();
	}
	if (_populateAndLight) {
		PopulateReady(INT_MAX);
		world.lightManager->ProcessLightQueue(world);
	}
}

void ChunkPipeline::DrainGenQueue() {
	std::deque<std::shared_ptr<Chunk>> ready;
	{
		std::lock_guard lk(genDoneMutex);
		ready.swap(genDoneQueue);
	}
	for (auto& c : ready) {
		Int32_2 pos = c->cpos;
		auto it = world.chunks.find(pos);

		// Chunk was unloaded while generating, or placeholder was replaced
		if (it == world.chunks.end() || !it->second)
			continue;

		// Something overwrote our placeholder
		if (it->second->state.load(std::memory_order_acquire) != ChunkState::Generating)
			continue;

		bool wasSpawnChunk = it->second->spawnChunk;
		it->second = std::move(c);
		it->second->spawnChunk = wasSpawnChunk;

		// Replay any writes that arrived while this chunk was unloaded.
		world.ReplayBleedWrites(pos);

		if (world.dimension->hasSky)
			it->second->GenerateSkylightMap(); // Regen our skylight map
		else
			it->second->GenerateHeightMap();
		world.SeedChunkLighting(pos); // Reseed our lighting
	}
}

void ChunkPipeline::DrainLoadQueue() {
	auto* regions = world.regionManager.get();
	if (!regions)
		return;

	// Recover chunks whose load never produced a result (stuck Loading).
	for (const Int32_2& pos : regions->TakeFailedLoads()) {
		auto it = world.chunks.find(pos);
		if (it == world.chunks.end())
			continue;
		if (it->second->state.load(std::memory_order_acquire) == ChunkState::Loading)
			it->second->state.store(ChunkState::Unloaded, std::memory_order_release);
	}

	for (auto& [pos, chunk] : world.chunks) {
		if (chunk->state.load(std::memory_order_acquire) != ChunkState::Loading)
			continue;
		auto loaded = regions->GetChunk(pos);
		if (!loaded)
			continue;

		bool wasSpawnChunk = chunk->spawnChunk;
		chunk = std::move(loaded);
		chunk->spawnChunk = wasSpawnChunk;

		bool needsLightingRefresh = chunk->refreshLighting;
		chunk->refreshLighting = false;

		// Replay any writes that arrived while this chunk was loading.
		world.ReplayBleedWrites(pos);

		// Register our tile entities
		world.RegisterChunkTileEntities(chunk.get());

		// Register our entities
		for (auto& entityTag : chunk->entityTags)
			world.entityManager->CreateEntityFromNbt(entityTag);
		chunk->entityTags.clear();
		chunk->entityTags.shrink_to_fit();

		// If we need a lighting update then do so
		if (needsLightingRefresh) {
			chunk->GenerateSkylightMap();
			world.SeedChunkLighting(chunk->cpos);
			chunk->isModified = true;
		}
	}
}

void ChunkPipeline::Pump(const std::vector<std::shared_ptr<PlayerSession>>& _players) {
	const int playerCount = int(_players.size());
	const int slicePerPlayer = 16;
	auto& chunks = world.chunks;

	auto isUnloaded = [&](const Int32_2& _p) {
		auto it = chunks.find(_p);
		return it != chunks.end() && it->second->state.load(std::memory_order_acquire) == ChunkState::Unloaded;
	};

	// One candidate list per player, nearest-first in spiral order around THAT player.
	std::vector<std::vector<Int32_2>> candidates(size_t(std::max(playerCount, 1)));

	if (playerCount == 0) {
		// Spawn preparation (no players yet). Vanilla loads this area x-outer / z-inner
		for (auto& [pos, chunk] : chunks)
			if (chunk->state.load(std::memory_order_acquire) == ChunkState::Unloaded)
				candidates[0].push_back(pos);
		std::sort(candidates[0].begin(), candidates[0].end(),
		          [](const Int32_2& _a, const Int32_2& _b) { return _a.x != _b.x ? _a.x < _b.x : _a.z < _b.z; });
	} else {
		for (int i = 0; i < playerCount; ++i) {
			const auto& pl = _players[size_t(i)];
			const int cx = int(std::floor(pl->position.x)) >> 4;
			const int cz = int(std::floor(pl->position.z)) >> 4;
			const int r = pl->viewDistanceOverride ? pl->viewDistanceOverride : world.GetViewRadius();
			for (const Int2& o : SpiralOffsets(r)) {
				Int32_2 p{ cx + o.x, cz + o.z };
				if (isUnloaded(p))
					candidates[size_t(i)].push_back(p);
			}
		}
	}

	std::unordered_set<Int32_2> startedThisTick;

	auto startLoading = [&](const Int32_2& _pos) -> bool {
		if (startedThisTick.contains(_pos) || !isUnloaded(_pos))
			return false;
		chunks.find(_pos)->second->state.store(ChunkState::Loading, std::memory_order_release);
		world.regionManager->LoadChunk(_pos);
		startedThisTick.insert(_pos);
		requestOrder.push_back(_pos); // remember request order for CommitChunk
		return true;
	};

	auto startGeneration = [&](const Int32_2& _pos) -> bool {
		if (startedThisTick.contains(_pos) || !isUnloaded(_pos))
			return false;
		chunks.find(_pos)->second->state.store(ChunkState::Generating, std::memory_order_release);
		pool.detach_task([_pos, this]() {
			auto chunk = std::make_shared<Chunk>();
			chunk->cpos = _pos;
			const int64_t genSeed = world.seed;
			thread_local std::unique_ptr<Generator> tlGen;
			thread_local int64_t tlGenSeed = 0;
			if (!tlGen || tlGenSeed != genSeed) {
				tlGen = world.dimension->GetNewGenerator();
				tlGenSeed = genSeed;
			}
			tlGen->GenerateChunk(*chunk);
			chunk->isModified = true;
			chunk->GenerateSkylightMap(world.dimension->hasSky);
			chunk->state.store(ChunkState::Generated, std::memory_order_release);
			PostGenResult(std::move(chunk));
		});
		startedThisTick.insert(_pos);
		requestOrder.push_back(_pos); // remember request order for CommitChunk
		return true;
	};

	auto startOne = [&](const Int32_2& _pos) -> bool {
		switch (world.regionManager ? world.regionManager->QueryChunk(_pos) : ChunkPresence::Error) {
		case ChunkPresence::Present:
			return startLoading(_pos);
		case ChunkPresence::Missing:
			return startGeneration(_pos);
		default:
			return false; // IO error
		}
	};

	// Round-robin so every player gets their slice each tick; each walks their own spiral.
	std::vector<size_t> cursors(candidates.size(), 0);
	const int lists = int(candidates.size());
	const int totalBudget = slicePerPlayer * lists;
	int totalStarted = 0;
	bool anyProgress = true;
	while (totalStarted < totalBudget && anyProgress) {
		anyProgress = false;
		for (int i = 0; i < lists && totalStarted < totalBudget; ++i) {
			auto& list = candidates[size_t(i)];
			size_t& cur = cursors[size_t(i)];
			int consumed = 0;
			while (consumed < slicePerPlayer && cur < list.size()) {
				if (startOne(list[cur++])) {
					++consumed;
					++totalStarted;
					anyProgress = true;
				}
			}
		}
	}
}

void ChunkPipeline::CommitChunk(Int32_2 _pos) {
	committed.insert(_pos);

	auto tryPopulate = [&](int _x, int _z) {
		Int32_2 p{ _x, _z };
		if (!committed.contains(p) || !committed.contains({ _x + 1, _z }) || !committed.contains({ _x, _z + 1 }) ||
		    !committed.contains({ _x + 1, _z + 1 }))
			return;
		if (!CanPopulate(p)) // not already populated, and all four are at least Generated
			return;
		PopulateSingle(p);
	};

	tryPopulate(_pos.x, _pos.z);
	tryPopulate(_pos.x - 1, _pos.z);
	tryPopulate(_pos.x, _pos.z - 1);
	tryPopulate(_pos.x - 1, _pos.z - 1);
}

void ChunkPipeline::PopulateSingle(Int32_2 _pos) {
	// Reuse generators across chunks (PopulateChunk resets its RNG from the world seed)
	struct CachedPopulator {
		int64_t seed = std::numeric_limits<int64_t>::min();
		std::unique_ptr<Generator> gen;
	};
	thread_local std::unordered_map<int, CachedPopulator> tlPopulators;
	auto& populator = tlPopulators[int(world.dimension->id)];
	if (!populator.gen || populator.seed != world.seed) {
		populator.gen = world.dimension->GetNewGenerator();
		populator.seed = world.seed;
	}

	auto cit = world.chunks.find(_pos);
	if (cit == world.chunks.end())
		return;
	auto& chunk = cit->second;
	chunk->state.store(ChunkState::Populating, std::memory_order_release);
	WorldWrapper wrapper(world, _pos);
	wrapper.GetChunkRegion();
	populator.gen->PopulateChunk(*chunk, wrapper);
	chunk->isTerrainPopulated = true;
	chunk->isModified = true;
	chunk->state.store(ChunkState::Populated, std::memory_order_release);
	if (world.server) {
		bp_world_chunk_finished_event event{ .world = reinterpret_cast<bp_world*>(&world),
			                                 .chunkPos = bp_vec2i{ _pos.x, _pos.z } };
		world.server->GetAddonManager().Broadcast(&bp_addon_events::worldChunkFinished, event);
	}
	++populatedCounter;
	wrapper.FreeChunkRegion();
	world.FlushBleedWrites();
}

// TODO: Have _maxPopulates and budget be size_t :p
void ChunkPipeline::PopulateReady(int _maxPopulates) {
	int budget = _maxPopulates;
	while (!requestOrder.empty() && budget > 0) {
		const Int32_2 pos = requestOrder.front();
		auto it = world.chunks.find(pos);

		// Unloaded before it finished, or a failed load that fell back to Unloaded
		if (it == world.chunks.end() || it->second->state.load(std::memory_order_acquire) == ChunkState::Unloaded) {
			requestOrder.pop_front();
			continue;
		}

		// Still generating/loading: wait. Later chunks must not jump ahead of it.
		if (it->second->state.load(std::memory_order_acquire) < ChunkState::Generated)
			break;

		requestOrder.pop_front();

		// Chunks loaded from disk that were already populated need no work,
		// but they still count as "added" for their neighbours.
		const size_t before = populatedCounter;
		CommitChunk(pos);
		budget -= int(populatedCounter - before) > 0 ? int(populatedCounter - before) : 1;
	}
}
