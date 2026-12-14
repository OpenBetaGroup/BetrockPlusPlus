/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

// The world manager owns the loaded chunks and the modules that act on them.
// It handles block/light access and tick orchestration; the heavier subsystems live in their own modules:
//   generator/chunk_pipeline.h   loading, generation and population of chunks
//   managers/random_ticker.h     random block ticks, snowfall and lightning
//   managers/tick_scheduler.h    scheduled block updates
//   managers/weather_system.h    rain and thunder
//   spawner.h                    natural mob spawning
//   lighter.h                    light propagation
// The implementation is split by concern across world.cpp, world_blocks.cpp, world_lighting.cpp,
// world_environment.cpp and world_collision.cpp.
#pragma once
#include "base_structs.h"
#include "base_types.h"
#include "biomes.h"
#include "blocks.h"
#include "blocks/block_properties.h"
#include "blocks/materials.h"
#include "chunk.h"
#include "constants.h"
#include "dimensions.h"
#include "direction.h"
#include "entities/entity.h"
#include "entities/entity_manager.h"
#include "gamerules.h"
#include "generator/chunk_pipeline.h"
#include "helpers/aabb.h"
#include "helpers/concurrency.h"
#include "helpers/explosion.h"
#include "inventory/inventory.h"
#include "items/item_properties.h"
#include "java_math.h"
#include "java_random.h"
#include "lighter.h"
#include "managers/random_ticker.h"
#include "managers/tick_scheduler.h"
#include "managers/weather_system.h"
#include "numeric_structs.h"
#include "packet_data.h"
#include "tick_profiler.h"
#include "tile_entities/tile_entity_base.h"
#include "tile_entities/tile_entity_manager.h"
#include "world/dimension/dimension.h"
#include "world/spawner.h"
#include "world/storage/region_manager.h"
#include "world_access.h"
#include "world_modules.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct PendingBlock {
	Block block{ BLOCK_AIR, 0 };
	Int3 blockPos{ 0, 0, 0 };
	Int2 light{ 0, 15 }; // block light, sky light
};

// How many ticks make up a full day/night cycle
constexpr TickTime DAY_LENGTH = 24000;
// The window of time (relative to DAY_LENGTH) during which beds may be used
constexpr TickTime NIGHT_START_TICK = 12541;
constexpr TickTime NIGHT_END_TICK = 23458;

class Server;

class WorldManager : public WorldAccess {
public:
	// Core modules
	std::unique_ptr<EntityManager> entityManager;
	std::unique_ptr<TileEntityManager> tileEntityManager;
	std::unique_ptr<Lighter> lightManager;

	// Optional modules
	std::unique_ptr<ChunkPipeline> chunkPipeline;
	std::unique_ptr<TickScheduler> tickScheduler;
	std::unique_ptr<RandomTicker> randomTicker;
	std::unique_ptr<EntitySpawner> entitySpawner;
	std::unique_ptr<WeatherSystem> weatherSystem;
	// On-disk storage. Attached by the runtime once a level folder is known; nullptr for client worlds.
	std::unique_ptr<RegionManager> regionManager;

	// State
	std::unordered_map<Int32_2, std::shared_ptr<Chunk>> chunks;
	std::unique_ptr<DimensionBase> dimension;
	Java::Random rand;
	int64_t seed = 0;
	Int3 spawnPoint{ 0, 0, 0 };
	TickTime elapsedTicks = 0;
	int skylightOffset = 0;

	// The server simulating this world, or nullptr for a client-side world
	Server* server = nullptr;

	// Callbacks
	// Pos, size, unordered set of destroyed blocks
	std::function<void(Vec3, float, std::unordered_set<Int3>&, Entity*)> onExplosion;
	std::function<void(PendingBlock, Int32_2)> onBlockUpdate;
	std::function<void(PacketData::WorldEvent, Int3, int32_t, PlayerSession*)> onWorldEvent;
	std::function<void(Int3, int8_t, int8_t)> onNotePlay;
	// Lets the server veto an entity (player) modifying a block, e.g. for spawn protection
	std::function<bool(Entity&, Int3)> canModifyBlock;

	explicit WorldManager(Server* _server = nullptr, const WorldModules& _modules = WorldModules::Authoritative());
	~WorldManager() override;

	WorldManager(const WorldManager&) = delete;
	WorldManager& operator=(const WorldManager&) = delete;

	virtual void Tick(const std::vector<std::shared_ptr<PlayerSession>>& _players, bool _advanceSimulation = true,
	                  TickProfiler* _profiler = nullptr);
	void SaveChunks(const bool _saveIfEntities = false, const bool _deleteEntities = false);
	void Shutdown();
	// Searches for a sand column near the origin and sets spawnPoint. Needs the chunk pipeline.
	void InitSpawn();
	void InitWorldSeed(int64_t _seed);
	void SetViewRadius(int _viewRadius);
	void SetFrozen(bool _frozen) noexcept {
		frozen = _frozen;
	}
	int GetViewRadius() const {
		return viewRadius;
	}
	int GetSimulationDistance() const {
		return simulationRadius;
	}
	Dimension GetDimension() const {
		return static_cast<Dimension>(dimension->id);
	}
	Int3 GetSpawnPoint(bool _adjust);

	Chunk* GetChunkRaw(Int32_2 _pos) {
		auto* slot = FindChunkSlot(_pos);
		return slot ? slot->get() : nullptr;
	}
	std::shared_ptr<Chunk> GetChunk(Int32_2 _pos) {
		auto* slot = FindChunkSlot(_pos);
		return slot ? *slot : nullptr;
	}
	// A chunk is valid once it has terrain (Generated or later)
	static bool IsChunkValid(const Chunk* _chunk) {
		return _chunk && _chunk->state.load() >= ChunkState::Generated;
	}
	bool AABBinValidChunks(const AABB& _collider);
	// Must be called after erasing from or rebuilding `chunks`
	void InvalidateChunkCache() {
		lastChunkSlot = nullptr;
	}
	// Returns true when the world-space Y is within valid chunk bounds.
	static constexpr bool InBounds(int _y) {
		return _y >= 0 && _y < CHUNK_HEIGHT;
	}

	BlockType GetBlockId(Int3 _wpos) override;
	uint8_t GetMetadata(Int3 _wpos);
	void SetBlock(const Int3 _wpos, const BlockType _blockType, const uint8_t _metadata = 0,
	              const bool _keepTileEntity = false, const bool _updateNeighbors = true) override;
	// Replaces the block id and metadata without lighting, callbacks or neighbour updates
	void SetBlockRaw(const Int3 _wpos, const BlockType _blockType, const uint8_t _metadata = 0);
	void SetMeta(const Int3 _wpos, const uint8_t _metadata = 0, const bool _updateNeighbors = true);
	void FillVolume(Int3 _posA, Int3 _posB, BlockType _type = BLOCK_AIR, uint8_t _meta = 0);
	void NotifyNeighborsOfUpdate(Int3 _globalPos, BlockType _blockId);
	bool IsAirBlock(Int3 _wpos) {
		return GetBlockId(_wpos) == BlockType::BLOCK_AIR;
	}
	bool IsBlockNormalCube(Int3 _wpos);
	int FindTopSolidBlock(const Int2 _wpos) override;
	uint8_t GetHeightValue(const Int2 _wpos) override;
	// Writes to SetBlock that targeted a chunk that wasn't ready yet are held until it is
	void ReplayBleedWrites(Int32_2 _cpos);
	// Replays held writes for every chunk that is now valid and not in use by population
	void FlushBleedWrites();
	bool HasPendingBleedWrites() const {
		return !pendingBleedWrites.empty();
	}

	// Max of sky light (minus the time-of-day offset) and block light. Slabs, farmland and stairs take the
	// brightest neighbour when _offsetNonFullBlocks is set.
	uint8_t GetBlockLightValue(Int3 _wpos, bool _offsetNonFullBlocks = true);
	uint8_t GetBlockLightRaw(const Int3 _wpos) override;
	uint8_t GetSkyLight(const Int3 _pos) override;
	uint8_t GetBlockLight(const Int3 _pos);
	bool CanBlockSeeSky(const Int3 _pos) override;
	void SeedChunkLighting(Int32_2 _pos);

	float GetCelestialAngle() const;
	bool IsDay() const {
		return skylightOffset < 4;
	}
	bool IsNight() const {
		TickTime relativeTime = elapsedTicks % DAY_LENGTH;
		return relativeTime >= NIGHT_START_TICK && relativeTime < NIGHT_END_TICK;
	}
	bool CanRainHitSpot(Int3 _pos);
	Biome GetBiome(Int2 _wpos);
	// Bakes the chunk's temperature/humidity/biome maps if they haven't been yet
	void EnsureClimate(Chunk& _chunk);
	double GetTemperatureAt(const Int2 _wpos) override;
	double GetHumidityAt(const Int2 _wpos) override;

	std::vector<AABB> GetCollidingBoundingBoxes(const AABB& _area, Entity* _mover = nullptr);
	bool IsLiquidInAabb(const AABB& _collider);
	bool IsMaterialInAabb(const AABB& _collider, const Material& _material);
	bool IsAabbInFluidLevel(const AABB& _collider, const Material& _material);
	// Applies fluid push to the entity; returns whether it is in the material
	bool HandleFluidAcceleration(const AABB& _collider, const Material& _material, Entity& _entity);
	// Whether nothing that blocks spawning is inside the AABB
	bool IsAABBClear(AABB& _collider);
	bool IsOpenGroundSpot(Int3 _pos) {
		return IsBlockNormalCube(_pos.WithOffset(Cardinal::Value::Down)) && IsAirBlock(_pos) &&
		       IsAirBlock(_pos.WithOffset(Cardinal::Value::Up));
	}

	// For creating a fresh tile entity for generation etc
	void CreateTileEntity(std::shared_ptr<TileEntity> _tileEntity);
	// For registering tile entities that already exist in the world (e.g. loaded from disk)
	void RegisterChunkTileEntities(Chunk* _chunk);
	// Returns the tile entity at world position `pos`, or nullptr if none.
	TileEntity* GetTileEntity(Int3 _pos) {
		auto* slot = FindTileEntity(_pos);
		return slot ? slot->get() : nullptr;
	}
	// Returns nullptr if not found or wrong type.
	template <typename T>
	T* GetTileEntityAs(Int3 _pos) {
		return dynamic_cast<T*>(GetTileEntity(_pos));
	}
	template <typename T>
	std::shared_ptr<T> GetTileEntityShared(Int3 _pos) {
		auto* slot = FindTileEntity(_pos);
		return slot ? std::dynamic_pointer_cast<T>(*slot) : nullptr;
	}
	void RemoveTileEntity(Int3 _pos);

	bool CanModify(Entity& _entity, Int3 _pos) const {
		return !canModifyBlock || canModifyBlock(_entity, _pos);
	}
	// Plays the note packet to the client
	void PlayNoteAt(Int3 _pos, int8_t _instrumentState, int8_t _pitchDirection) const {
		if (onNotePlay)
			onNotePlay(_pos, _instrumentState, _pitchDirection);
	}
	void DoExplosion(Entity* _exploder, Vec3 _position, float _size, bool _doFire);
	void DropInventory(Inventory& _inventory, Int3 _wpos);

	// Allocates a chunk at a slot if it doesn't already exist
	// Allocating a chunk at state Unloaded will have the chunk pipeline pick it up and begin loading / generating
	void AllocateChunk(Int32_2 _cpos, ChunkState _state = ChunkState::Unloaded, bool _overrideExisting = false) {
		// Make sure this chunk doesn't already exist
		Chunk* exists = GetChunkRaw(_cpos);
		if (exists && !_overrideExisting) {
			Logger::Warning << "Tried to allocate an already existing chunk! Ignoring.\n";
			return;
		}
		DeallocateChunk(_cpos);
		std::shared_ptr<Chunk> newChunk = std::make_shared<Chunk>();
		newChunk->state = _state;
		newChunk->cpos = _cpos;
		this->chunks[_cpos] = std::move(newChunk);
		InvalidateChunkCache();
	}

	// Removes a chunk at a slot
	void DeallocateChunk(Int32_2 _cpos) {
		auto it = this->chunks.find(_cpos);
		if (it == this->chunks.end()) {
			return;
		}
		this->chunks.erase(_cpos);
		InvalidateChunkCache();
	}
private:
	// Single-entry cache in front of `chunks`, invalidated whenever the map is modified
	Int32_2 lastChunkPos = { 0, 0 };
	std::shared_ptr<Chunk>* lastChunkSlot = nullptr;

	std::unordered_map<Int32_2, std::vector<std::pair<Int3, Block>>> pendingBleedWrites;

	// While frozen, neighbour and redstone updates are queued and replayed on the next simulated tick
	enum class DeferredUpdateType : uint8_t {
		Neighbors,
		Redstone
	};
	struct DeferredUpdate {
		DeferredUpdateType type;
		Int3 position;
		BlockType block;
		BlockType oldBlock;
	};
	std::deque<DeferredUpdate> deferredUpdates;
	bool frozen = false;
	bool replayingDeferred = false;
	bool manageChunks = false;

	// I believe the vanilla default is
	int viewRadius = 9;
	int simulationRadius = 9;

	std::shared_ptr<Chunk>* FindChunkSlot(Int32_2 _pos) {
		if (lastChunkSlot && _pos == lastChunkPos)
			return lastChunkSlot;
		auto it = chunks.find(_pos);
		if (it == chunks.end())
			return nullptr;
		lastChunkSlot = &it->second;
		lastChunkPos = _pos;
		return lastChunkSlot;
	}
	std::shared_ptr<TileEntity>* FindTileEntity(Int3 _pos);

	void ReplayDeferredUpdates();
	void UpdateLoadRadius(const std::vector<std::shared_ptr<PlayerSession>>& _players);
	void UpdateSkylightOffset();
	void NotifyRegionChanged(Chunk& _chunk, Int3 _localMin, Int3 _localMax);
	void PropagateChunkLightBorders(Int32_2 _cpos);
	BlockType GetFirstUncoveredBlock(int _wx, int _wz);
};
