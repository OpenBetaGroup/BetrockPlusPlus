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
#include "gamerules.h"
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <vector>

class WorldManager;
struct Chunk;
struct PlayerSession;
struct ChunkPtrRegion;
class WorldWrapper;

class ChunkPipeline {
public:
	bool orderAccuratePopulation = !Gamerule::Get<bool>("threaded_population");
	explicit ChunkPipeline(WorldManager& _world) : world(_world) {}
	~ChunkPipeline();

	ChunkPipeline(const ChunkPipeline&) = delete;
	ChunkPipeline& operator=(const ChunkPipeline&) = delete;

	// Worker threads for terrain generation
	BS::thread_pool<> pool{ ThreadAmount::WORLD_GEN };
	BS::thread_pool<> populatorPool{ ThreadAmount::POPULATOR };

	// Start loading/generating Unloaded chunks around each player, up to a fixed budget per player.
	// With no players, every Unloaded chunk in the map is a candidate (spawn preparation).
	void Pump(const std::vector<std::shared_ptr<PlayerSession>>& _players);
	// Integrate chunks the worker threads have finished generating
	void DrainGenQueue();
	// Integrate chunks the region manager has finished loading. Does nothing without a region manager.
	void DrainLoadQueue();
	// Handle finished jobs then start new ones
	void TryPopulate();
	// Wait for running jobs to finish
	void FinishJobs();
	// Any population or lighting queued or running
	bool JobsPending() const {
		return !requestedPopulation.empty() || !requestedLighting.empty() || popInFlight > 0 || lightInFlight > 0;
	}
	// Claimed by a worker job
	bool IsBusy(Int32_2 _pos) const {
		return busy.contains(_pos);
	}
	// Drop a lit chunk back to populated and relight it
	void MarkNeedsRelight(Int32_2 _pos);
	// Queue lighting for _pos, +X, +Z and +X+Z if ready
	void QueueLightAround(Int32_2 _pos);
	void PopulateReady();
	void RunBlockingPass(bool _populateAndLight = true);
	void Forget(const Int32_2 _pos) {
		committed.erase(_pos);
	}

	// Whether the chunk at _pos is generated but not populated and its +X, +Z and +X+Z neighbours are generated
	bool CanPopulate(Int32_2 _pos) const;

private:
	WorldManager& world;

	// Finished chunks handed back from the worker pool
	std::mutex genDoneMutex;
	std::deque<std::shared_ptr<Chunk>> genDoneQueue;

	// Chunks that are finished loading
	std::vector<std::shared_ptr<Chunk>> loaded;
	// Order in which chunks were requested; population follows it
	std::deque<Int32_2> requestOrder;
	// Chunks that have reached the front of requestOrder and are eligible to take part in population
	std::unordered_set<Int32_2> committed;
	// Chunks to populate this tick
	std::deque<Int32_2> requestedPopulation;
	std::unordered_set<Int32_2> busy;    // chunks claimed by running jobs (main thread only)
	std::unordered_set<Int32_2> blocked; // scratch, reused every tick
	std::mutex popDoneMutex;
	struct PopResult {
		Int32_2 pos;
		std::shared_ptr<WorldWrapper> wrapper;
	};
	std::vector<PopResult> popDone;

	int popInFlight = 0;

	// Chunks waiting to be lit
	std::deque<Int32_2> requestedLighting;
	std::unordered_set<Int32_2> lightQueued;
	struct LightResult {
		Int32_2 pos;
		uint16_t touched;
	};
	std::vector<LightResult> lightDone;
	int lightInFlight = 0;

	// Bleed writes into busy chunks
	struct PendingBleed {
		Int3 pos;
		int type;
		uint8_t meta;
	};
	std::vector<PendingBleed> deferredBleeds;

	// Called from worker threads
	void PostGenResult(std::shared_ptr<Chunk> _chunk);
	void PostPopResult(const Int32_2& _pos);
	void CommitChunk(Int32_2 _pos);
	void PopulateOnWorker(WorldWrapper& _wrapper, Chunk& _chunk);

	void ProcessResults();
	void StartPopulation();
	void StartLighting();
	void ApplyBleed(Int3 _pos, int _type, uint8_t _meta);
	bool LightReady(Int32_2 _pos) const;
	void QueueLightIfReady(Int32_2 _pos);
	uint16_t LightOnWorker(Int32_2 _pos, const ChunkPtrRegion& _region);
};
