/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#pragma once
#include "BS_thread_pool.hpp"
#include "helpers/concurrency.h"
#include "numeric_structs.h"
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <vector>

class WorldManager;
struct Chunk;
struct PlayerSession;

// Brings chunks into a world.
//
// Every tick, chunks that exist in WorldManager::chunks as Unloaded placeholders are started, nearest
// first around each player: loaded from disk if the region manager has them, otherwise generated on the
// worker pool. Finished chunks are integrated back on the main thread, and once a chunk and its +X, +Z and
// +X+Z neighbours are all present it is populated (trees, ores, structures), in the order chunks were
// requested so results are deterministic.
//
// Lives in WorldManager::chunkPipeline. Worlds that receive their chunks from elsewhere (the client) leave
// it disabled.
class ChunkPipeline {
public:
	explicit ChunkPipeline(WorldManager& _world) : world(_world) {}
	~ChunkPipeline();

	ChunkPipeline(const ChunkPipeline&) = delete;
	ChunkPipeline& operator=(const ChunkPipeline&) = delete;

	// Worker threads for terrain generation
	BS::thread_pool<> pool{ ThreadAmount::WORLD_GEN };

	// Start loading/generating Unloaded chunks around each player, up to a fixed budget per player.
	// With no players, every Unloaded chunk in the map is a candidate (spawn preparation).
	void Pump(const std::vector<std::shared_ptr<PlayerSession>>& _players);
	// Integrate chunks the worker threads have finished generating
	void DrainGenQueue();
	// Integrate chunks the region manager has finished loading. Does nothing without a region manager.
	void DrainLoadQueue();
	// Populate up to _maxPopulates chunks whose neighbours are ready, in request order
	void PopulateReady(int _maxPopulates);

	// One synchronous round: start everything that can start, wait for the workers and disk IO, then
	// integrate the results. With _populateAndLight it also populates everything ready and drains the light
	// queue. Used for spawn preparation, shutdown and tools that need chunks right now.
	void RunBlockingPass(bool _populateAndLight = true);

	// Whether the chunk at _pos is generated but not populated and its +X, +Z and +X+Z neighbours are generated
	bool CanPopulate(Int32_2 _pos) const;

private:
	WorldManager& world;

	// Finished chunks handed back from the worker pool
	std::mutex genDoneMutex;
	std::deque<std::shared_ptr<Chunk>> genDoneQueue;

	// Order in which chunks were requested; population follows it
	std::deque<Int32_2> requestOrder;
	// Chunks that have reached the front of requestOrder and are eligible to take part in population
	std::unordered_set<Int32_2> committed;
	size_t populatedCounter = 0;

	// Called from worker threads
	void PostGenResult(std::shared_ptr<Chunk> _chunk);
	void CommitChunk(Int32_2 _pos);
	void PopulateSingle(Int32_2 _pos);
};
