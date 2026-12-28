/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include "region_manager.h"
#include "entities/entity_manager.h"
#include "gamerules.h"
#include "logger.h"
#include "logstream.h"
#include "managers/tick_scheduler.h"
#include "region.h"
#include "world/world.h" // Full WorldManager definition needed here for world->elapsed_ticks etc.
#include <algorithm>
#include <csignal>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>
#if defined(__linux__) || defined(__APPLE__) || defined(__HAIKU__)
#include <signal.h>
#include <unistd.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winsock2.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

RegionManager::~RegionManager() {
	Release();
}

void RegionManager::FatalIo(const std::string& _what, Int32_2 _cpos) {
	if (ioFatal.exchange(true))
		return; // Only report the first failure
	Logger::Error << "FATAL IO ERROR at chunk (" << _cpos.x << ", " << _cpos.z << "): " << _what
	              << "\nStopping server to prevent world corruption.\n";
	Logger::Flush();
#if defined(__linux__) || defined(__APPLE__) || defined(__HAIKU__)
	kill(getpid(), SIGTERM);
#else
	std::raise(SIGTERM);
#endif

	if (onIoError)
		onIoError();
}

bool RegionManager::Initialize(const std::string& _folderPath) {
	if (!std::filesystem::is_directory(_folderPath)) {
		Logger::Error << "Tried to initialize region manager with an invalid directory!\n";
		return false; // No region folder
	}
	mFolderPath = _folderPath;
	return true;
}

bool RegionManager::Release() {
	FlushAll();

	// Clear regions in cache
	for (int i = 0; i < 8; i++)
		regionCache[i].reset();

	// Drop any regions that couldn't fit in cache
	pendingRegions.clear();

	{
		std::lock_guard lk(outChunksMutex);
		outChunks.clear();
	}
	{
		std::lock_guard lk(failedLoadsMutex);
		failedLoads.clear();
	}
	{
		std::lock_guard lk(saveQueueMutex);
		saveQueue.clear();
		saveQueueIndex.clear();
	}
	{
		std::lock_guard lk(inFlightMutex);
		inFlightSaves.clear();
	}
	{
		std::lock_guard lk(presenceMutex);
		presence.clear();
		presenceLru.clear();
	}

	// Clear the folder path so the manager can't be accidentally reused
	mFolderPath.clear();

	world = nullptr;

	return true;
}

void RegionManager::MarkLoadFailed(const Int32_2 _cpos) {
	std::lock_guard lk(failedLoadsMutex);
	failedLoads.insert(_cpos);
}

std::vector<Int32_2> RegionManager::TakeFailedLoads() {
	std::lock_guard lk(failedLoadsMutex);
	std::vector<Int32_2> out(failedLoads.begin(), failedLoads.end());
	failedLoads.clear();
	return out;
}

void RegionManager::DiscardChunk(const Int32_2 _cpos) {
	{
		std::lock_guard lk(outChunksMutex);
		outChunks.erase(_cpos);
	}
	{
		std::lock_guard lk(failedLoadsMutex);
		failedLoads.erase(_cpos);
	}
}

bool RegionManager::RegionExistsOnDisk(const Int32_2 _rpos) {
	return std::filesystem::exists(mFolderPath + "/" + RegionPositionToFileName(_rpos));
}

bool RegionManager::RegionExists(const Int32_2 _rpos) {
	// Check regionCache first
	for (int i = 0; i < 8; i++) {
		if (regionCache[i] && regionCache[i]->rpos == _rpos)
			return true;
	}
	// Also check regions awaiting merge
	for (auto& pending : pendingRegions) {
		if (pending->rpos == _rpos)
			return true;
	}
	// Then check disk
	return RegionExistsOnDisk(_rpos);
}

std::optional<SnapshotContainer> RegionManager::FindQueuedSave(const Int32_2 _cpos) {
	std::lock_guard lk(saveQueueMutex);
	auto it = saveQueueIndex.find(_cpos);
	if (it == saveQueueIndex.end())
		return std::nullopt;
	return saveQueue[it->second];
}

bool RegionManager::SaveInFlight(const Int32_2 _cpos) {
	std::lock_guard lk(inFlightMutex);
	return inFlightSaves.contains(_cpos);
}

void RegionManager::SetPresence(const Int32_2 _cpos, bool _present) {
	std::lock_guard lk(presenceMutex);
	auto it = presence.find({ _cpos.x >> 5, _cpos.z >> 5 });
	if (it == presence.end()) // not indexed
		return;
	it->second.bits[size_t((_cpos.x & 31) + (_cpos.z & 31) * 32)] = _present;
	presenceLru.splice(presenceLru.begin(), presenceLru, it->second.lru); // touched
}

ChunkPresence RegionManager::QueryChunk(const Int32_2 _cpos) {
	// Saved but not on disk yet
	if (FindQueuedSave(_cpos) || SaveInFlight(_cpos))
		return ChunkPresence::Present;

	const Int32_2 rpos{ _cpos.x >> 5, _cpos.z >> 5 };
	const size_t bit = size_t((_cpos.x & 31) + (_cpos.z & 31) * 32);
	std::lock_guard lk(presenceMutex);
	auto it = presence.find(rpos);
	if (it == presence.end()) {
		std::bitset<1024> bits;
		std::shared_ptr<Region> open;
		for (int i = 0; i < 8 && !open; i++)
			if (regionCache[i] && regionCache[i]->rpos == rpos)
				open = regionCache[i];
		for (auto& pending : pendingRegions)
			if (!open && pending->rpos == rpos)
				open = pending;
		if (open) {
			// IO threads may be writing to it
			bits = open->PresenceSnapshot();
		} else if (!mFolderPath.empty() && RegionExistsOnDisk(rpos)) {
			// No Region object means nothing is writing to this file
			std::ifstream file(mFolderPath + "/" + RegionPositionToFileName(rpos), std::ios::binary);
			uint32_t entries[1024] = {};
			if (file)
				file.read(reinterpret_cast<char*>(entries), sizeof(entries));
			if (!file || file.gcount() != std::streamsize(sizeof(entries))) {
				FatalIo("region header unreadable while checking for chunk", _cpos);
				return ChunkPresence::Error;
			}
			for (size_t i = 0; i < 1024; i++) {
				const uint32_t entry = FromBigEndian(entries[i]);
				bits[i] = (entry & 0xFF) != 0 && (entry >> 8) != 0; // Region::ChunkExists
			}
		}
		presenceLru.push_front(rpos);
		it = presence.emplace(rpos, PresenceEntry{ bits, presenceLru.begin() }).first;
		while (presence.size() > MAX_PRESENCE_REGIONS) {
			presence.erase(presenceLru.back());
			presenceLru.pop_back();
		}
	} else {
		presenceLru.splice(presenceLru.begin(), presenceLru, it->second.lru); // touched
	}
	return it->second.bits[bit] ? ChunkPresence::Present : ChunkPresence::Missing;
}

bool RegionManager::CreateRegion(const Int32_2 _rpos) {
	std::string path = mFolderPath + "/" + RegionPositionToFileName(_rpos);
	std::filesystem::create_directories(mFolderPath);
	std::ofstream file(path, std::ios::binary);
	if (!file)
		return false;
	std::vector<char> zeros(8192, 0); // 2 sectors for the header
	file.write(zeros.data(), zeros.size());
	file.close();       // explicit close before FileHandle opens it
	return file.good(); // catch write failures too
}

void RegionManager::SaveChunk(const std::shared_ptr<Chunk> _chunk, bool _unloadEntities, bool _leavingMemory) {
	{
		std::lock_guard lk(outChunksMutex);
		outChunks.erase(_chunk->cpos);
	}

	const ChunkState state = _chunk->state.load(std::memory_order_acquire);
	// Relight on load if we weren't lit
	const bool refreshLighting = _chunk->refreshLighting || (_chunk->isTerrainPopulated && state != ChunkState::Lit);
	std::shared_ptr<Chunk> snapshot;
	if (_leavingMemory && _chunk.use_count() <= 2) {
		// Unloading
		snapshot = _chunk;
		snapshot->refreshLighting = refreshLighting;
		snapshot->inUse.store(false);
	} else {
		// Make a snapshot
		snapshot = std::make_shared<Chunk>();
		snapshot->cpos = _chunk->cpos;
		snapshot->isTerrainPopulated = _chunk->isTerrainPopulated;
		snapshot->isModified = _chunk->isModified;
		snapshot->spawnChunk = _chunk->spawnChunk;
		snapshot->refreshLighting = refreshLighting;
		snapshot->state.store(state);
		snapshot->inUse.store(false);
		snapshot->CopyStorageFrom(*_chunk);
		std::memcpy(snapshot->heightMap, _chunk->heightMap, sizeof(_chunk->heightMap));
		std::memcpy(snapshot->temperature, _chunk->temperature, sizeof(_chunk->temperature));
		std::memcpy(snapshot->humidity, _chunk->humidity, sizeof(_chunk->humidity));
	}

	// Entities
	std::shared_ptr<const std::vector<Tag>> entities = {};
	if (world)
		entities = std::make_shared<const std::vector<Tag>>(
		    world->entityManager->CollectEntitiesForSave(snapshot->cpos, _unloadEntities));

	// Tile entities
	std::shared_ptr<const std::vector<Tag>> tileEntities;
	std::vector<Tag> tags;
	for (auto& tileEntity : _chunk->tileEntities) {
		tags.push_back(tileEntity->Serialize());
	}
	tileEntities = std::make_shared<const std::vector<Tag>>(tags);
	SnapshotContainer container{ std::move(snapshot), std::move(entities), std::move(tileEntities), ++nextSaveSeq };

	std::lock_guard lk(saveQueueMutex);
	const Int32_2 cpos = container.chunkSnapshot->cpos;
	if (auto it = saveQueueIndex.find(cpos); it != saveQueueIndex.end()) {
		saveQueue[it->second] = std::move(container); // the newer save replaces the queued one
		return;
	}
	saveQueueIndex.emplace(cpos, saveQueue.size());
	saveQueue.push_back(std::move(container));
}

// Requests a chunk to be loaded
void RegionManager::LoadChunk(const Int32_2 _cpos) {
	// The newest copy of this chunk is a save still in the queue
	if (auto queued = FindQueuedSave(_cpos)) {
		iopool.detach_task([_cpos, saved = std::move(*queued), this]() {
			try {
				auto raw = Region::SerializeNbtData(saved.chunkSnapshot, 0, saved.entitySnapshot, saved.tileEntitySnapshot);
				auto chunk = Region::DecodeDecompressedNbtData(raw);
				if (!chunk) {
					FatalIo("rebuilding a chunk from its queued save failed", _cpos);
					return;
				}
				std::lock_guard lk(outChunksMutex);
				outChunks[_cpos] = std::move(chunk);
			} catch (const std::exception& e) {
				FatalIo(std::string("load from queued save threw: ") + e.what(), _cpos);
			} catch (...) {
				FatalIo("load from queued save threw unknown exception", _cpos);
			}
		});
		return;
	}
	// A save of it is being written right now
	if (SaveInFlight(_cpos)) {
		MarkLoadFailed(_cpos);
		return;
	}

	Int32_2 rpos{ _cpos.x >> 5, _cpos.z >> 5 };
	if (!RegionExists(rpos)) {
		MarkLoadFailed(_cpos);
		return;
	}
	LoadState state = LoadState::FAILED;
	auto region = LoadRegion(rpos, state); // shared_ptr keeps Region alive for the task
	if (!region) {
		MarkLoadFailed(_cpos);
		return;
	}

	bool regenChunk = Gamerule::Get<bool>("overwrite_data_corruption");

	iopool.detach_task([_cpos, region, regenChunk, this]() {
		try {
			Region::ReadStatus status = Region::ReadStatus::Error;
			auto chunk = region->GetChunk(_cpos, status);
			if (status == Region::ReadStatus::Missing) {
				if (regenChunk) {
					// Drop the bad header entry so the slot reads as "no chunk here"
					if (!region->InvalidateChunk(_cpos)) {
						FatalIo("InvalidateChunk failed", _cpos);
						return;
					}
					SetPresence(_cpos, false);
					Logger::Warning << "Chunk " << _cpos << " had corrupt data; it will be regenerated\n";
					MarkLoadFailed(_cpos);
					return;
				}
				FatalIo("GetChunk failed (missing chunk data)", _cpos);
				return;
			}
			if (status == Region::ReadStatus::Error || !chunk) {
				FatalIo("GetChunk failed", _cpos);
				return;
			}
			std::lock_guard lk(outChunksMutex);
			outChunks[_cpos] = std::move(chunk);
		} catch (const std::exception& e) {
			FatalIo(std::string("load threw: ") + e.what(), _cpos);
		} catch (...) {
			FatalIo("load threw unknown exception", _cpos);
		}
	});
}

void RegionManager::TakeLoads(std::vector<std::shared_ptr<Chunk>>* _out) {
	std::lock_guard lk(outChunksMutex);
	for (auto& it : outChunks) {
		_out->push_back(it.second);
	}
	outChunks.clear();
}

void RegionManager::PumpPipeline() {
	std::vector<SnapshotContainer> toSave;
	{
		std::lock_guard lk(saveQueueMutex);
		toSave.swap(saveQueue);
		saveQueueIndex.clear();
		if (saveQueue.empty())
			saveQueue.shrink_to_fit();
	}

	std::vector<SnapshotContainer> requeue;
	for (auto& snapshot : toSave) {
		auto& chunk = snapshot.chunkSnapshot;
		std::shared_ptr<const std::vector<Tag>> entitySnapshot = snapshot.entitySnapshot; // shared_ptr copy
		std::shared_ptr<const std::vector<Tag>> tileEntitySnapshot = snapshot.tileEntitySnapshot;
		Int32_2 rpos{ chunk->cpos.x >> 5, chunk->cpos.z >> 5 };
		if (!RegionExists(rpos))
			CreateRegion(rpos);
		LoadState state = LoadState::FAILED;
		auto region = LoadRegion(rpos, state); // shared_ptr keeps Region alive for the task
		if (!region) {
			if (state == LoadState::CACHE_BUSY) {
				requeue.push_back(std::move(snapshot)); // keep chunk + entities together
			} else {
				FatalIo("Region failed to load!", chunk->cpos);
			}
			continue;
		}
		auto currentTime = 0;
		if (world && world->tickScheduler)
			currentTime = world->tickScheduler->currentTick;
		const uint64_t seq = snapshot.seq;
		{
			std::lock_guard lk(inFlightMutex);
			inFlightSaves[chunk->cpos]++;
		}
		iopool.detach_task([chunk, region, currentTime, entitySnapshot, tileEntitySnapshot, seq, this]() {
			// No longer in flight once this returns
			struct Done {
				RegionManager* rm;
				Int32_2 cpos;
				~Done() {
					std::lock_guard lk(rm->inFlightMutex);
					auto it = rm->inFlightSaves.find(cpos);
					if (it != rm->inFlightSaves.end() && --it->second == 0)
						rm->inFlightSaves.erase(it);
				}
			} done{ this, chunk->cpos };
			try {
				if (ioFatal.load())
					return;
				if (!region->AddChunk(chunk, currentTime, entitySnapshot, seq, tileEntitySnapshot))
					FatalIo("AddChunk failed", chunk->cpos);
				else
					SetPresence(chunk->cpos, true);
			} catch (const std::exception& e) {
				FatalIo(std::string("save threw: ") + e.what(), chunk->cpos);
			} catch (...) {
				FatalIo("save threw unknown exception", chunk->cpos);
			}
		});
	}

	if (!requeue.empty()) {
		std::lock_guard lk(saveQueueMutex);
		for (auto& container : requeue) {
			const Int32_2 cpos = container.chunkSnapshot->cpos;
			if (saveQueueIndex.contains(cpos))
				continue; // queued again since, and that save is newer
			saveQueueIndex.emplace(cpos, saveQueue.size());
			saveQueue.push_back(std::move(container));
		}
	}

	// Try to merge any pending regions that couldn't fit before
	for (auto it = pendingRegions.begin(); it != pendingRegions.end();) {
		if (TryMergePendingRegion(*it))
			it = pendingRegions.erase(it);
		else
			++it;
	}
}

void RegionManager::FlushAll() {
	if (ioFatal.load()) {
		iopool.wait();
		return;
	}
	for (int pass = 0; pass < 64; pass++) {
		PumpPipeline();
		iopool.wait();
		std::lock_guard lk(saveQueueMutex);
		if (saveQueue.empty())
			return;
	}
	Logger::Error << "FlushAll: save queue not empty after 64 passes\n";
}

std::shared_ptr<Region> RegionManager::LoadRegion(const Int32_2 _rpos, LoadState& _state) {
	// Check cache first
	for (int i = 0; i < 8; i++) {
		if (regionCache[i] && regionCache[i]->rpos == _rpos) {
			_state = LoadState::SUCCESS;
			return regionCache[i];
		}
	}

	// Also check regions awaiting merge
	for (auto& pending : pendingRegions) {
		if (pending->rpos == _rpos) {
			_state = LoadState::SUCCESS;
			return pending;
		}
	}

	if (!RegionExistsOnDisk(_rpos)) {
		if (!CreateRegion(_rpos)) {
			Logger::Error << "Failed to create region file for " << _rpos.x << "," << _rpos.z << "\n";
			_state = LoadState::FAILED;
			return nullptr;
		}
	}

	if (CreateRegionOnCache(_rpos)) {
		for (int i = 0; i < 8; i++) {
			if (regionCache[i] && regionCache[i]->rpos == _rpos) {
				_state = LoadState::SUCCESS;
				return regionCache[i];
			}
		}
	}
	// Opening it failed
	_state = ioFatal.load() ? LoadState::FAILED : LoadState::CACHE_BUSY;
	return nullptr;
}

bool RegionManager::TryMergePendingRegion(std::shared_ptr<Region>& _region) {
	for (int i = 0; i < 8; i++) {
		if (regionCache[i] && regionCache[i]->rpos == _region->rpos)
			return true; // already cached
	}
	for (int i = 0; i < 8; i++) {
		if (!regionCache[i]) {
			regionCache[i] = _region;
			return true;
		}
		// Evict slot if no IO task currently holds a reference to it.
		if (regionCache[i].use_count() == 1) {
			regionCache[i] = _region;
			return true;
		}
	}
	return false; // all 8 slots actively in use
}

bool RegionManager::CreateRegionOnCache(const Int2 _rpos) {
	std::shared_ptr<Region> region;
	try {
		region = std::make_shared<Region>(_rpos, mFolderPath);
	} catch (const std::exception& e) {
		FatalIo(std::string("opening region failed: ") + e.what(), { _rpos.x * 32, _rpos.z * 32 });
		return false;
	}
	if (!TryMergePendingRegion(region)) {
		if (pendingRegions.size() >= MAX_PENDING_REGIONS)
			return false; // all cache slots busy and pending is full
		pendingRegions.push_back(std::move(region));
		return false;
	}
	return true;
}