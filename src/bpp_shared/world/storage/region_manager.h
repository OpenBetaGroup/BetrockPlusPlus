/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include "BS_thread_pool.hpp"
#include "chunk.h"
#include "helpers/concurrency.h"
#include "nbt/nbt_tag.h"
#include "numeric_structs.h"
#include "region.h"
#include "tile_entities/tile_entity_base.h"
#include <atomic>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct SnapshotContainer {
	std::shared_ptr<Chunk> chunkSnapshot;
	std::shared_ptr<const std::vector<Tag>> entitySnapshot;
	std::shared_ptr<const std::vector<Tag>> tileEntitySnapshot;
	uint64_t seq = 0; // order of SaveChunk calls
};

enum class ChunkPresence : uint8_t {
	Missing, // never saved: generate it
	Present, // load it
	Error    // couldn't tell
};

class WorldManager;

struct RegionManager {
	std::function<void()> onIoError;

	BS::thread_pool<> iopool{ ThreadAmount::REGION_MANAGER };

	static constexpr size_t MAX_PENDING_REGIONS = 32;

	std::mutex saveQueueMutex;
	std::vector<SnapshotContainer> saveQueue;
	// Index of each chunk's entry in saveQueue
	std::unordered_map<Int32_2, size_t> saveQueueIndex;

	std::mutex outChunksMutex;
	std::unordered_map<Int32_2, std::shared_ptr<Chunk>> outChunks;

	// Positions whose async/sync load could not produce a chunk (retry as Unloaded).
	std::mutex failedLoadsMutex;
	std::unordered_set<Int32_2> failedLoads;

	// As much as I hate to do this it makes my job easier
	WorldManager* world = nullptr;

	~RegionManager();

	bool Initialize(const std::string& _folderPath);
	bool Release();

	// Does this region file exist on the disk?
	bool RegionExistsOnDisk(const Int32_2 _rpos);

	// Does this region exist in memory or on the disk?
	bool RegionExists(const Int32_2 _rpos);

	// Has this chunk been saved?
	ChunkPresence QueryChunk(const Int32_2 _cpos);
	bool ChunkExists(const Int32_2 _cpos) {
		return QueryChunk(_cpos) == ChunkPresence::Present;
	}

	// Creates a new region file
	bool CreateRegion(const Int32_2 _rpos);

	// Serialize and save a chunk to a region
	// _leavingMemory will shallow copy instead of deep copy, only use this flag if you are freeing the chunk beforehand!
	void SaveChunk(const std::shared_ptr<Chunk> _chunk, bool _unloadEntities = false, bool _leavingMemory = false);

	// Queue a chunk to be loaded
	void LoadChunk(const Int32_2 _cpos);

	// Adds the pointers to chunks that are done loading to the 
	// vector pointer assigned to _out
	void TakeLoads(std::vector<std::shared_ptr<Chunk>>* _out);

	// Drop a pending/finished load result
	void DiscardChunk(const Int32_2 _cpos);

	// Pop and clear any load failures since the last call
	std::vector<Int32_2> TakeFailedLoads();

	void PumpPipeline();

	// Flush all pending saves synchronously
	void FlushAll();

	// Loads a region into cache, creating the file if needed
	enum LoadState : uint8_t {
		FAILED,
		CACHE_BUSY,
		SUCCESS
	};
	std::shared_ptr<Region> LoadRegion(const Int32_2 _rpos, LoadState& _state);

	void FatalIo(const std::string& _what, Int32_2 _cpos);
	bool HasFatalIo() const {
		return ioFatal.load();
	}

private:
	bool TryMergePendingRegion(std::shared_ptr<Region>& _region);
	std::optional<SnapshotContainer> FindQueuedSave(const Int32_2 _cpos);
	bool SaveInFlight(const Int32_2 _cpos);
	void SetPresence(const Int32_2 _cpos, bool _present);
	bool CreateRegionOnCache(const Int2 _rpos);
	void MarkLoadFailed(const Int32_2 _cpos);

	std::atomic<bool> ioFatal{ false };

	std::atomic<uint64_t> nextSaveSeq{ 0 };

	// Saves handed to the IO pool and not finished yet, per chunk (a chunk can have two in flight)
	std::mutex inFlightMutex;
	std::unordered_map<Int32_2, uint32_t> inFlightSaves;

	// Presence index
	static constexpr size_t MAX_PRESENCE_REGIONS = 1024;
	struct PresenceEntry {
		std::bitset<1024> bits;
		std::list<Int32_2>::iterator lru; // position in presenceLru
	};
	std::mutex presenceMutex;
	std::unordered_map<Int32_2, PresenceEntry> presence;
	std::list<Int32_2> presenceLru; // most recently touched first

	std::vector<std::shared_ptr<Region>> pendingRegions;
	std::shared_ptr<Region> regionCache[8];
	std::string mFolderPath; // Path to where all the regions get dumped
};