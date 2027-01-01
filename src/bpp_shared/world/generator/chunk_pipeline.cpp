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
#include "blocks/block_behaviors.h"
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
	populatorPool.wait();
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
		PopulateReady();
		// Run population and lighting to completion
		while (JobsPending()) {
			const size_t queued = requestedPopulation.size() + requestedLighting.size();
			TryPopulate();
			if (popInFlight == 0 && lightInFlight == 0 &&
			    requestedPopulation.size() + requestedLighting.size() == queued)
				break; // Rest is waiting on unloaded chunks
			populatorPool.wait();
		}
		TryPopulate();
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

	// Process chunks that loaded this tick
	regions->TakeLoads(&loaded);
	for (auto& chunk : loaded) {
		auto it = world.chunks.find(chunk->cpos);

		// Does this chunk still exist?
		if (it == world.chunks.end())
			continue;

		// Is this chunk still loading?
		if (it->second->state.load(std::memory_order_acquire) != ChunkState::Loading)
			continue;

		// Make sure we save whether this was a spawn chunk
		bool wasSpawnChunk = it->second->spawnChunk;

		// Move our new chunk over
		world.chunks[chunk->cpos] = chunk;
		chunk->spawnChunk = wasSpawnChunk;
		chunk->refreshLighting = false;

		// Register our tile entities
		world.RegisterChunkTileEntities(chunk.get());

		// Register our entities
		for (auto& entityTag : chunk->entityTags)
			world.entityManager->CreateEntityFromNbt(entityTag);
		chunk->entityTags.clear();
		chunk->entityTags.shrink_to_fit();
		
		// Check if this lets anything get lit
		if (chunk->isTerrainPopulated)
			QueueLightAround(chunk->cpos);
	}
	loaded.clear(); // This also clears loads that got dropped
}

void ChunkPipeline::PostPopResult(const Int32_2& _pos) {
	world.FlushBleedWrites();

	if (world.server) {
		bp_world_chunk_finished_event event{ .world = reinterpret_cast<bp_world*>(&world),
			                                 .chunkPos = bp_vec2i{ _pos.x, _pos.z } };
		world.server->GetAddonManager().Broadcast(&bp_addon_events::worldChunkFinished, event);
	}
}

template <typename F>
static void ForEachInRegion(Int32_2 _p, F&& _f) {
	for (int dx = -1; dx <= 1; dx++)
		for (int dz = -1; dz <= 1; dz++)
			_f(Int32_2{ _p.x + dx, _p.z + dz });
}

void ChunkPipeline::TryPopulate() {
	ProcessResults();
	StartPopulation();
	StartLighting();
}

void ChunkPipeline::FinishJobs() {
	while (popInFlight > 0 || lightInFlight > 0) {
		populatorPool.wait();
		ProcessResults();
	}
}

void ChunkPipeline::ApplyBleed(Int3 _pos, int _type, uint8_t _meta) {
	const Int32_2 cp{ _pos.x >> 4, _pos.z >> 4 };
	// Busy, retry later
	if (busy.contains(cp)) {
		deferredBleeds.push_back({ _pos, _type, _meta });
		return;
	}
	Chunk* chunk = world.GetChunkRaw(cp);
	if (!WorldManager::IsChunkValid(chunk)) {
		// Not generated yet, SetBlock holds onto it for us
		world.SetBlock(_pos, BlockType(_type), _meta);
		return;
	}
	const bool wasLit = chunk->state.load(std::memory_order_acquire) == ChunkState::Lit;
	world.SetBlockRaw(_pos, BlockType(_type), _meta);
	chunk->RelightColumn({ uint8_t(_pos.x & 15), uint8_t(_pos.z & 15) });
	if (wasLit)
		MarkNeedsRelight(cp);
}

void ChunkPipeline::ProcessResults() {
	std::vector<PopResult> done;
	std::vector<LightResult> lit;
	{
		std::lock_guard lk(popDoneMutex);
		done.swap(popDone);
		lit.swap(lightDone);
	}

	for (auto& r : done) {
		ForEachInRegion(r.pos, [&](Int32_2 c) { busy.erase(c); });
		--popInFlight;

		// Create pending Tile Entities
		for (auto& te : r.wrapper->createdTileEntities)
			world.tileEntityManager->InitializeTileEntity(te);

		// Apply any bleed writes
		for (auto& bleed : r.wrapper->bleedWrites)
			ApplyBleed(bleed.pos, int(bleed.type), bleed.meta);

		// Apply any ticks
		for (auto& ticked : r.wrapper->bleedTicks) {
			BlockType block = world.GetBlockType(ticked);
			if (auto func = Blocks::blockBehaviors[block].onTick) {
				func(world, ticked, world.GetBlockMeta(ticked), world.rand);
			}
		}

		// Update dirty chunks, already lit ones get relit
		for (int x = 0; x < 3; ++x)
			for (int z = 0; z < 3; ++z) {
				if (!r.wrapper->dirty[x][z])
					continue;
				const Int32_2 cp{ r.pos.x + x - 1, r.pos.z + z - 1 };
				Chunk* chunk = world.GetChunkRaw(cp);
				if (!chunk)
					continue;
				if (chunk->state.load(std::memory_order_acquire) == ChunkState::Lit)
					MarkNeedsRelight(cp);
				else
					chunk->GenerateSkylightMap(world.dimension->hasSky);
			}
		PostPopResult(r.pos);
		QueueLightAround(r.pos);
	}

	for (auto& r : lit) {
		ForEachInRegion(r.pos, [&](Int32_2 c) { busy.erase(c); });
		--lightInFlight;

		Chunk* chunk = world.GetChunkRaw(r.pos);
		if (chunk && chunk->state.load(std::memory_order_acquire) == ChunkState::Lighting)
			chunk->state.store(ChunkState::Lit, std::memory_order_release);

		// Save and resend anything we changed the light of
		for (int dx = -1; dx <= 1; ++dx)
			for (int dz = -1; dz <= 1; ++dz) {
				if (!(r.touched & (1u << ((dx + 1) * 3 + (dz + 1)))))
					continue;
				const Int32_2 cp{ r.pos.x + dx, r.pos.z + dz };
				if (Chunk* c = world.GetChunkRaw(cp))
					c->isModified = true;
				if (world.onChunkDirty)
					world.onChunkDirty(cp);
			}
	}

	// Retry busy bleed writes
	if (!deferredBleeds.empty()) {
		std::vector<PendingBleed> retry;
		retry.swap(deferredBleeds);
		for (auto& b : retry)
			ApplyBleed(b.pos, b.type, b.meta);
	}
}

void ChunkPipeline::StartPopulation() {
	constexpr int MAX_STARTS_PER_TICK = 16;
	constexpr int MAX_IN_FLIGHT = 32;
	blocked.clear();
	int started = 0;
	for (auto it = requestedPopulation.begin(); it != requestedPopulation.end();) {
		const Int32_2 pos = *it;

		// Unloaded, replaced by a new placeholder, or already populated since it was queued
		const Chunk* chunkPtr = world.GetChunkRaw(pos);
		if (!chunkPtr || chunkPtr->state.load(std::memory_order_acquire) != ChunkState::Generated || !CanPopulate(pos)) {
			it = requestedPopulation.erase(it);
			continue;
		}
		if (started >= MAX_STARTS_PER_TICK || popInFlight >= MAX_IN_FLIGHT)
			break;
		bool free = true;
		ForEachInRegion(pos, [&](Int32_2 cpos) {
			if (busy.contains(cpos) || blocked.contains(cpos))
				free = false;
		});

		if (free) {
			// The chunk may have been unloaded since it was requested
			auto cit = world.chunks.find(pos);
			std::shared_ptr<Chunk> chunk = cit->second;

			ForEachInRegion(pos, [&](Int32_2 cpos) { busy.insert(cpos); });
			chunk->state.store(ChunkState::Populating, std::memory_order_release);
			++popInFlight;
			++started;

			// Grab the 3x3 on the main thread, the wrapper holds shared_ptrs to them
			auto wrapper = std::make_shared<WorldWrapper>(world, pos);
			wrapper->GetChunkRegion();

			populatorPool.detach_task([this, pos, chunk, wrapper] {
				PopulateOnWorker(*wrapper, *chunk);
				std::lock_guard lk(popDoneMutex);
				popDone.push_back({ pos, wrapper });
			});
			it = requestedPopulation.erase(it);
		} else {
			if (orderAccuratePopulation)
				ForEachInRegion(pos, [&](Int32_2 cpos) { blocked.insert(cpos); });
			++it;
		}
	}
}

// Ready once we and our -X, -Z and -X-Z neighbors are populated
bool ChunkPipeline::LightReady(Int32_2 _pos) const {
	const Chunk* self = world.GetChunkRaw(_pos);
	if (!self || self->state.load(std::memory_order_acquire) != ChunkState::Populated)
		return false;
	static constexpr Int32_2 writers[] = { { -1, 0 }, { 0, -1 }, { -1, -1 } };
	for (const Int32_2& d : writers) {
		const Chunk* c = world.GetChunkRaw({ _pos.x + d.x, _pos.z + d.z });
		if (!c)
			return false;
		const ChunkState s = c->state.load(std::memory_order_acquire);
		if (s < ChunkState::Populated || s == ChunkState::Unloading)
			return false;
	}
	return true;
}

void ChunkPipeline::QueueLightIfReady(Int32_2 _pos) {
	if (lightQueued.contains(_pos) || !LightReady(_pos))
		return;
	lightQueued.insert(_pos);
	requestedLighting.push_back(_pos);
}

void ChunkPipeline::QueueLightAround(Int32_2 _pos) {
	QueueLightIfReady(_pos);
	QueueLightIfReady({ _pos.x + 1, _pos.z });
	QueueLightIfReady({ _pos.x, _pos.z + 1 });
	QueueLightIfReady({ _pos.x + 1, _pos.z + 1 });
}

void ChunkPipeline::MarkNeedsRelight(Int32_2 _pos) {
	Chunk* chunk = world.GetChunkRaw(_pos);
	if (!chunk || chunk->state.load(std::memory_order_acquire) != ChunkState::Lit)
		return;
	chunk->state.store(ChunkState::Populated, std::memory_order_release);
	QueueLightIfReady(_pos);
}

void ChunkPipeline::StartLighting() {
	constexpr int MAX_STARTS_PER_TICK = 32;
	constexpr int MAX_IN_FLIGHT = 32;
	int started = 0;
	for (auto it = requestedLighting.begin(); it != requestedLighting.end();) {
		if (started >= MAX_STARTS_PER_TICK || lightInFlight >= MAX_IN_FLIGHT)
			break;
		const Int32_2 p = *it;

		// No longer ready
		if (!LightReady(p)) {
			lightQueued.erase(p);
			it = requestedLighting.erase(it);
			continue;
		}

		bool free = true;
		ForEachInRegion(p, [&](Int32_2 c) {
			if (busy.contains(c))
				free = false;
		});
		if (!free) {
			++it;
			continue;
		}

		// Grab the 3x3 on the main thread
		auto region = std::make_shared<ChunkPtrRegion>();
		for (int dx = -1; dx <= 1; ++dx)
			for (int dz = -1; dz <= 1; ++dz) {
				auto c = world.GetChunk({ p.x + dx, p.z + dz });
				const ChunkState s = c ? c->state.load(std::memory_order_acquire) : ChunkState::Unloaded;
				region->chunks[dx + 1][dz + 1] = (s >= ChunkState::Generated && s != ChunkState::Unloading) ? c : nullptr;
			}

		ForEachInRegion(p, [&](Int32_2 c) { busy.insert(c); });
		region->chunks[1][1]->state.store(ChunkState::Lighting, std::memory_order_release);
		++lightInFlight;
		++started;
		lightQueued.erase(p);
		it = requestedLighting.erase(it);

		populatorPool.detach_task([this, p, region] {
			const uint16_t touched = LightOnWorker(p, *region);
			std::lock_guard lk(popDoneMutex);
			lightDone.push_back({ p, touched });
		});
	}
}

uint16_t ChunkPipeline::LightOnWorker(Int32_2 _pos, const ChunkPtrRegion& _region) {
	thread_local Lighter lighter;
	lighter.jobRegion = &_region;
	lighter.regionCenter = _pos;
	lighter.touched = 0;

	Chunk& chunk = *_region.GetChunk({ 0, 0 });
	// Fill our skylight, then seed and spread
	chunk.GenerateSkylightMap(world.dimension->hasSky);
	world.SeedChunkLighting(_pos, lighter);
	lighter.ProcessLightQueue(world);

	const uint16_t touched = uint16_t(lighter.touched | (1u << 4)); // Center always changes
	lighter.jobRegion = nullptr;
	return touched;
}

void ChunkPipeline::PopulateOnWorker(WorldWrapper& _wrapper, Chunk& _chunk) {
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

	populator.gen->PopulateChunk(_chunk, _wrapper);
	_chunk.isTerrainPopulated = true;
	_chunk.isModified = true;
	_chunk.state.store(ChunkState::Populated, std::memory_order_release);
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
			// Two extra rings so the edge can be populated and lit
			const int r = world.GetViewRadius() + 2;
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

	TryPopulate();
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
		this->requestedPopulation.push_back(p);
	};

	tryPopulate(_pos.x, _pos.z);
	tryPopulate(_pos.x - 1, _pos.z);
	tryPopulate(_pos.x, _pos.z - 1);
	tryPopulate(_pos.x - 1, _pos.z - 1);
}

void ChunkPipeline::PopulateReady() {
	while (!requestOrder.empty()) {
		const Int32_2 pos = requestOrder.front();
		auto it = world.chunks.find(pos);

		// Unloaded before it finished, or a failed load that fell back to Unloaded
		if (it == world.chunks.end() || it->second->state.load(std::memory_order_acquire) == ChunkState::Unloaded) {
			requestOrder.pop_front();
			continue;
		}

		// Still generating/loading
		if (it->second->state.load(std::memory_order_acquire) < ChunkState::Generated)
			break;

		requestOrder.pop_front();

		// Chunks loaded from disk that were already populated need no work,
		// but they still count as "added" for their neighbours.
		CommitChunk(pos);
	}
}
