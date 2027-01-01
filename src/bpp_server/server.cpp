/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "addon/addon_manager.h"
#include "addon_api.h"
#include "base_types.h"
#include "blocks.h"
#include "blocks/block_behaviors.h"
#include "blocks/block_properties.h"
#include "blocks/server_block_behaviors.h"
#include "chunk.h"
#include "chunk_io/chunk_broadcaster.h"
#include "commands/command.h"
#include "dimensions.h"
#include "entities.h"
#include "entities/entity_manager.h"
#include "entities/entity_mp_player.h"
#include "gamerules.h"
#include "inventory/inventories.h"
#include "inventory/item_stack.h"
#include "items/tool_properties.h"
#include "lighter.h"
#include "logger.h"
#include "managers/tick_scheduler.h"
#include "managers/weather_system.h"
#include "networking/network_stream.h"
#include "packet/handle_packet.h"
#include "packet/packet_dispatcher.h"
#include "packet/packet_utils.h"
#include "statistics.h"
#include "trackers/inventory_tracker.h"
#include "world.h"
#include "world/dimension/dimension.h"
#include "world/storage/region_manager.h"
#include "world/world_event_broadcaster.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "server.h"
#include <chrono>
#include <unordered_set>

Server::Server() : gameRuntime(this), addonManager(this) {
	ServerBlock::Initialize();
}

Server::~Server() {
	// Subclasses must call Stop() in their own destructor: by the time we get here
	// the subclass part is gone and only the base cleanup would run.
	Server::Stop();
}

void Server::InitializeGame(const std::string& _levelName, const std::string& _seed, int _viewDistance) {
	// TODO: If seed is 0, have it generate a new seed
	if (!gameRuntime.Init(_levelName, _seed, _viewDistance)) {
		// Abort
		RequestShutdown();
		Stop();
	}
	commandManager.Init(this);
}

void Server::AddSession(std::shared_ptr<PlayerSessionMP> _session) {
	_session->server = this;
	players.push_back(std::move(_session));
}

bool Server::CanExecuteCommands() const noexcept {
	if (std::this_thread::get_id() != commandThreadId)
		return false;
	return !stopped && !IsShutdownRequested();
}

bool Server::ExecuteCommand(std::string_view _command, PlayerSessionMP* _sender) noexcept {
	if (!CanExecuteCommands())
		return false;

	try {
		std::shared_ptr<PlayerSessionMP> owned;
		if (_sender) {
			for (const auto& player : players) {
				if (player.get() == _sender) {
					owned = player;
					break;
				}
			}
			if (!owned || !owned->stream->IsConnected() || owned->connState != ConnectionState::Playing || !owned->entity)
				return false;
		}

		CommandContext ctx;
		ctx.sender = _sender;
		ctx.session = _sender;
		ctx.executionEntity = _sender ? _sender->entity.get() : nullptr;
		ctx.world = _sender ? GetWorldForDimension(_sender->dimension)
		                    : gameRuntime.GetWorldForDimension(Dimension::Overworld);
		ctx.server = this;

		return commandManager.Parse(_command, ctx);
	} catch (...) {
		return false;
	}
}

void Server::SendEntityToDimension(Dimension _dim, std::shared_ptr<Entity> _entity) {
	// Remove our entity from our watcher
	Dimension oldDim = _entity->dim;
	EntityId oldId = _entity->id;
	if (oldDim == _dim)
		return;

	// Remove the entity from the world's entity managers
	WorldManager* world = GetWorldForDimension(oldDim);
	WorldManager* newWorld = GetWorldForDimension(_dim);
	world->entityManager->RemoveEntity(_entity->id);

	// Rebind entity
	_entity->isDead = false;
	newWorld->entityManager->AddEntity(_entity, oldId);
}

void Server::ResetDimensionState(PlayerSessionMP& _session, Dimension _dim) {
	IndexRemoveSession(_session);
	_session.dimension = _dim;
	_session.flushedChunks.clear();
	_session.sentChunks.clear();
	_session.pendingBlockChanges.clear();
	_session.newlyFlushed.clear();
	_session.newlyUnloaded.clear();
	_session.entityTracker = GetEntityTrackerForDimension(_dim);
	_session.staleChunks.clear();
	chunkSender.inFlight.erase(&_session);
	chunkSender.subRegionFlight.erase(&_session);
}

void Server::SendPlayerToDimension(Dimension _dim, PlayerSessionMP& _session, std::optional<Vec3> _destOverride) {
	if (_dim == _session.dimension)
		return;

	ResetDimensionState(_session, _dim);

	Vec3 dest = _session.entity->position;
	if (_destOverride) {
		dest = *_destOverride;
	} else if (_dim == Dimension::Nether) {
		dest.x /= 8.0;
		dest.z /= 8.0;
	} else {
		dest.x *= 8.0;
		dest.z *= 8.0;
	}
	_session.entity->Teleport(dest);
	_session.pendingPortalPlacement = !_destOverride.has_value();
	;
	_session.portalAreaLoaded = false;

	Packet::Respawn pkt;
	pkt.dimension = _dim;
	pkt.Serialize(*_session.stream);
	_session.connState = ConnectionState::WaitingForSpawnChunks;
	_session.position = _session.entity->position;
	_session.pendingTeleport = _session.entity->position;
	_session.pendingPosition.reset();
	SendEntityToDimension(_dim, _session.entity);

	Packet::SetHealth sh;
	sh.health = _session.entity->health;
	sh.Serialize(*_session.stream);
	PacketUtilities::SendInventory(_session, 0, _session.inventory);

	_session.entity->wasMetadataUpdated = true;
	_session.inventory.activeHotbarSlot = 0;
}

void Server::IndexAddChunk(PlayerSessionMP& _session, const Int32_2& _pos) {
	auto& vec = chunkSessions[ChunkKey(_pos, _session.dimension)];
	// Avoid duplicates (should never happen, but be safe)
	for (auto* p : vec)
		if (p == &_session)
			return;
	vec.push_back(&_session);
}

void Server::IndexRemoveChunk(PlayerSessionMP& _session, const Int32_2& _pos) {
	auto it = chunkSessions.find(ChunkKey(_pos, _session.dimension));
	if (it == chunkSessions.end())
		return;
	auto& vec = it->second;
	vec.erase(std::remove(vec.begin(), vec.end(), &_session), vec.end());
	if (vec.empty())
		chunkSessions.erase(it);
}

void Server::IndexRemoveSession(PlayerSessionMP& _session) {
	for (const auto& pos : _session.flushedChunks)
		IndexRemoveChunk(_session, pos);
}

bool Server::PersistGamerule(const std::string& _name) {
	// Nowhere to persist to; just report whether the gamerule exists
	return Gamerule::ToId(_name) != Gamerule::Id::Invalid;
}

void Server::InitializeWorldHooks() {
	// Setup the block callback so we can send it to clients
	auto makeBlockUpdateCallback = [this](Dimension _dimensionId, auto& _blockChangeMap) {
		return [this, _dimensionId, &_blockChangeMap](PendingBlock _pendingBlock, Int32_2 _chunkPos) {
			auto idxIt = chunkSessions.find(ChunkKey(_chunkPos, _dimensionId));
			bool anyInterested = (idxIt != chunkSessions.end() && !idxIt->second.empty());
			if (!anyInterested) {
				for (auto& session : players) {
					if (session->dimension == _dimensionId && session->sentChunks.contains(_chunkPos)) {
						anyInterested = true;
						break;
					}
				}
			}
			if (!anyInterested)
				return;

			PendingBlock pendingNew = _pendingBlock;
			pendingNew.blockPos = { _pendingBlock.blockPos.x & 15, _pendingBlock.blockPos.y,
				                    _pendingBlock.blockPos.z & 15 };
			_blockChangeMap[_chunkPos].push_back(pendingNew);
		};
	};

	// A little jank but it works!
	// Spawn protection
	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) -> void {
		_world->canModifyBlock = [this, _world](Entity& _entity, Int3 _pos) {
			auto* player = dynamic_cast<EntityMPPlayer*>(&_entity);
			return !player || !player->session ||
			       IsValidActionInSpawnRadius(*dynamic_cast<PlayerSessionMP*>(player->session), *this, _pos, *_world);
		};
	});

	// Block updates
	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) -> void {
		auto dimension = _world->dimension->id;
		_world->onBlockUpdate = makeBlockUpdateCallback(dimension, *GetBlockChangeMapForDimension(dimension));
	});

	// World events
	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) -> void {
		_world->onWorldEvent = [this, _world](PacketData::WorldEvent _eventType, Int3 _position, int32_t _data,
		                                      PlayerSession* _triggeringSession) {
			WorldEventBroadcaster::BroadcastWorldEvent(*this, _eventType, _position, _data, _world->dimension->id,
			                                           dynamic_cast<PlayerSessionMP*>(_triggeringSession));
		};
	});

	// Note event
	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) -> void {
		_world->onNotePlay = [this, _world](Int3 _pos, int8_t _instrumentState, int8_t _instrumentDirection) {
			WorldEventBroadcaster::BroadcastNoteEvent(*this, _pos, _instrumentState, _instrumentDirection,
			                                          _world->dimension->id);
		};
	});

	// Explosions
	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) -> void {
		// Sent by position, not by who can see the exploder: TNT and beds explode with no exploder
		_world->onExplosion = [this, _world](Vec3 _pos, float _size, std::unordered_set<Int3>& _blockPositions,
		                                     Entity* /*_exploder*/) {
			WorldEventBroadcaster::BroadcastExplosion(*this, _pos, _size, _blockPositions, _world->dimension->id);
		};
	});

	// Fatal IO
	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) -> void {
		_world->regionManager->onIoError = [this]() {
			RequestShutdown();
		};
	});

	// Chunk sending
	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) {
		const Dimension dim = _world->dimension->id;
		_world->onChunkDirty = [this, dim, _world](Int32_2 _p) {
			if (const Chunk* c = _world->GetChunkRaw(_p))
				chunkSender.Invalidate(c);
			for (auto& session : players) {
				if (session->dimension != dim || !session->sentChunks.erase(_p))
					continue;
				if (session->flushedChunks.erase(_p)) {
					IndexRemoveChunk(*session, _p);
					session->staleChunks.insert(_p);
				}
				session->pendingBlockChanges.erase(_p);
				chunkSender.Cancel(*session, _p);
			}
		};
	});

	// Entity trackers
	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) -> void {
		this->entityTrackers[_world->dimension->id] = std::make_unique<EntityTracker>();

		auto entityTracker = GetEntityTrackerForDimension(_world->dimension->id);

		// Hook it all up
		_world->entityManager->onEntitySpawn = [entityTracker](std::shared_ptr<Entity> _entity) {
			if (_entity->type == EntityType::PLAYER) {
				entityTracker->AddPlayer(_entity.get());
				return;
			}
			entityTracker->TrackEntity(_entity.get());
		};
		_world->entityManager->onEntityDespawn = [entityTracker](std::shared_ptr<Entity> _entity) {
			if (_entity->type == EntityType::PLAYER) {
				entityTracker->RemovePlayer(_entity.get());
				return;
			}
			entityTracker->UntrackEntity(_entity.get());
		};
		entityTracker->server = this;
	});
}

void Server::PrepareSpawnChunks() {
	if (shutdownRequested.load() == true)
		return;
	// Setup spawn chunks
	auto overworld = gameRuntime.GetWorldForDimension(Dimension::Overworld);

	// Get spawn ready
	int spawnChunkDistance = this->spawnChunkRadius;
	int totalSpawnChunks = (spawnChunkDistance + spawnChunkDistance + 1) * (spawnChunkDistance + spawnChunkDistance + 1);
	Logger::Info << "Server spawn is " << Int2(int(overworld->spawnPoint.x), int(overworld->spawnPoint.z)) << "\n";

	Logger::Info << "Preparing spawn chunks..\n";
	if (!Gamerule::Get<bool>(Gamerule::Id::SpawnChunks))
		return;

	// Push every single spawn chunk to get ready for generation
	std::unordered_set<Int32_2> wanted;
	for (int dx = -spawnChunkDistance; dx <= spawnChunkDistance; dx++) {
		for (int dz = -spawnChunkDistance; dz <= spawnChunkDistance; dz++) {
			Int32_2 pos = { (overworld->spawnPoint.x >> 4) + dx, (overworld->spawnPoint.z >> 4) + dz };
			wanted.insert(pos);
		}
	}

	// Actually request chunks
	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) -> void {
		for (auto pos : wanted) {
			if (!_world->chunks.contains(pos)) {
				auto c = std::make_shared<Chunk>();
				c->spawnChunk = true;
				c->cpos = pos;
				_world->chunks.emplace(pos, std::move(c));
			}
		}
	});

	// Chunks are ready to load at this point.
	auto loadSpawnChunks = [totalSpawnChunks, spawnChunkDistance](WorldManager& _world) {
		auto start = std::chrono::steady_clock::now();
		int loadedChunks = 0;
		while (true) {
			if (shutdownRequested.load() == true)
				return;
			loadedChunks = 0;
			// Force gen these chunks AS FAST AS POSSIBLE
			_world.chunkPipeline->RunBlockingPass();

			for (int dx = -spawnChunkDistance; dx <= spawnChunkDistance; dx++) {
				for (int dz = -spawnChunkDistance; dz <= spawnChunkDistance; dz++) {
					Int32_2 p{ (_world.spawnPoint.x >> 4) + dx, (_world.spawnPoint.z >> 4) + dz };
					auto it = _world.chunks.find(p);
					if (it != _world.chunks.end() && it->second->state.load() >= ChunkState::Generated)
						loadedChunks++;
				}
			}

			// Update load percentage every second
			if (std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count() >= 1.0f) {
				int percentLoaded = int((float(loadedChunks) / float(totalSpawnChunks)) * 100.0f);
				Logger::Info << "Loading spawn.. " << percentLoaded << "%\n";
				start = std::chrono::steady_clock::now();
			}

			// Have we loaded all the spawn chunks?
			if (loadedChunks >= totalSpawnChunks)
				break;
		}
		Logger::Info << "Loading spawn.. 100%\n";
	};

	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) -> void {
		Logger::Info << "Loading spawn chunks for " << int(_world->dimension->id) << ": (" << totalSpawnChunks << ")\n";
		loadSpawnChunks(*_world);
	});
}

void Server::Stop() {
	if (stopped)
		return;
	stopped = true;

	Logger::Info << "Server shutting down...\n";
	for (auto& session : players) {
		connStateManager.DisconnectPlayer(*session, "Server Closed", *this);
		session->stream->FlushWriteBufferBlocking();
	}

	// Save our level file
	SaveLevelFile();

	gameRuntime.CloseCurrentWorld();
}

void Server::SaveLevelFile() {
	auto overworld = gameRuntime.GetWorldForDimension(Dimension::Overworld);
	LevelData& curLevelData = gameRuntime.saveManager.GetLevelData();
	curLevelData.randomSeed = overworld->seed;
	curLevelData.spawnPoint = overworld->spawnPoint;
	curLevelData.time = overworld->elapsedTicks;
	curLevelData.raining = overworld->weatherSystem->isRaining;
	curLevelData.rainTime = overworld->weatherSystem->rainTimer;
	curLevelData.thundering = overworld->weatherSystem->isThundering;
	curLevelData.thunderTime = overworld->weatherSystem->thunderTimer;
	gameRuntime.saveManager.SaveLevelFile(curLevelData);
}

void Server::StopTimeout(float _secondsUntilShutdown) {
	// Garbage or "now" means stop right away. (A timer of 0 means "no shutdown pending", so it can't express this.)
	if (!std::isfinite(_secondsUntilShutdown) || _secondsUntilShutdown <= 0.0f) {
		RequestShutdown();
		return;
	}
	const double ticks = std::ceil(static_cast<double>(_secondsUntilShutdown) * GetTickRate());
	shutdownTimer.store(static_cast<uint16_t>(std::clamp(ticks, 2.0, static_cast<double>(UINT16_MAX))));
}

void Server::ResetTimeout() {
	shutdownTimer.store(0);
}

void Server::SetTickRate(double _rate) {
	using Clock = std::chrono::steady_clock;
	if (!std::isfinite(_rate) || _rate <= 0.0)
		return;
	const auto period = std::chrono::duration<double>(1.0 / _rate);
	const auto minPeriod = std::chrono::duration<double>(Clock::duration{ 1 });
	const auto maxPeriod = std::chrono::duration<double>(Clock::duration::max());
	if (period < minPeriod || period > maxPeriod)
		return;
	tickRate = _rate;
}

bool Server::ToggleTickFreeze() {
	tickFrozen = !tickFrozen;
	if (!tickFrozen)
		pendingTickSteps = 0;
	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) -> void { _world->SetFrozen(tickFrozen); });
	return tickFrozen;
}

void Server::QueueTickSteps(int _steps) {
	if (_steps > 0 && tickFrozen && pendingTickSteps <= INT_MAX - _steps)
		pendingTickSteps += _steps;
}

void Server::RunFunctionOnAllTrackers(const std::function<void(EntityTracker*)>& _func) {
	for (auto& it : entityTrackers) {
		_func(it.second.get());
	}
}

void Server::ProcessSessions() {
	chunkSender.BeginTick();

	for (auto& session : players) {
		session->stream->DrainToBuffer();
		if (session->connState == ConnectionState::WaitingForSpawnChunks ||
		    session->connState == ConnectionState::Playing) {
			// Process our packets
			ProcessIncoming(*session);

			// Update our break state
			this->UpdateBlockBreaking(*session, *GetWorldForDimension(session->dimension));
		}
		connStateManager.HandleConnectionState(*session, *this);

		// Drain chunk-session index updates that ChunkSender recorded
		for (const auto& pos : session->newlyFlushed)
			IndexAddChunk(*session, pos);
		session->newlyFlushed.clear();
		for (const auto& pos : session->newlyUnloaded)
			IndexRemoveChunk(*session, pos);
		session->newlyUnloaded.clear();
	}
}

bool Server::IsAutosaveTick(bool _advanceSimulation) {
	if (!_advanceSimulation)
		return false;
	const uint64_t autosaveIntervalTicks = std::max<uint64_t>(
	    1, static_cast<uint64_t>(std::llround(GetTickRate() * Gamerule::Get<double>(Gamerule::Id::AutosaveInterval))));
	return autosaveCounter % autosaveIntervalTicks == 0;
}

std::chrono::nanoseconds Server::AutosavePlayers(TickProfiler* _profiler) {
	using Clock = std::chrono::steady_clock;
	std::chrono::nanoseconds total{ 0 };
	for (const auto& session : players) {
		if (session->connState != ConnectionState::WaitingForSpawnChunks &&
		    session->connState != ConnectionState::Playing)
			continue;
		auto saveStart = Clock::now();
		SavePlayer(*session);
		const auto saveElapsed = Clock::now() - saveStart;
		total += saveElapsed;
		if (_profiler)
			_profiler->Record(TickTask::Autosave, saveElapsed);
	}
	return total;
}

void Server::TickGameplay(bool _advanceSimulation, TickProfiler* _profiler) {
	using Clock = std::chrono::steady_clock;
	auto inventoryStart = Clock::now();
	InventoryTracker::Tick(*this);
	if (_advanceSimulation) {
		const bp_server_tick_event event{};
		addonManager.Broadcast(&bp_addon_events::serverTick, event);
	}
	if (_profiler)
		_profiler->Record(TickTask::OffTickTasks, Clock::now() - inventoryStart);

	// This will tick all the worlds
	auto base = GetPlayersBase();
	gameRuntime.Tick(base, _advanceSimulation, _profiler);

	if (_advanceSimulation && pendingTickSteps > 0)
		--pendingTickSteps;
	if (_advanceSimulation) {
		++autosaveCounter;
	}
	if (_advanceSimulation) {
		// If everyone in a dimension is asleep, skip the night.
		// (Beds can currently only be used in the Overworld, but this stays generic.)
		ProcessSleeping(Dimension::Overworld);
		ProcessSleeping(Dimension::Nether);
	}

	// Send all of the block changes that have accumulated since the last Tick, then clear the list.
	// TODO: Maybe globally re-use these?
	gameRuntime.RunFunctionOnAllDimensions([&](WorldManager* _world) -> void {
		std::unordered_map<Int32_2, std::vector<PendingBlock>> localBlockChanges;
		localBlockChanges.swap(*GetBlockChangeMapForDimension(_world->dimension->id));

		// Dispatch block changes
		ChunkBroadcaster::BroadcastBlockChanges(*this, localBlockChanges, _world->dimension->id, *_world);
	});
}

void Server::TickNetworkOutput() {
	// Entity trackers
	TickEntityTrackers();

	// Send weather updates
	auto overworld = gameRuntime.GetWorldForDimension(Dimension::Overworld);
	bool raining = overworld->weatherSystem->IsRaining();
	if (raining != lastSentRaining) {
		lastSentRaining = raining;
		Packet::GameEvent pkt;
		pkt.eventId = raining ? PacketData::GameEvent::START_RAINING : PacketData::GameEvent::STOP_RAINING;
		RunFunctionOnAllTrackers([&](EntityTracker* _tracker) -> void { _tracker->SendPacketToAllPlayers(pkt); });
	}

	// Disconnect timed-out clients; the removed sessions are returned so we
	// can send their last packets (e.g. a disconnect reason) before they die
	std::vector<std::shared_ptr<PlayerSessionMP>> removedSessions = this->DisconnectClients();
	FlushOutgoing(removedSessions);
}

void Server::FlushOutgoing(std::vector<std::shared_ptr<PlayerSessionMP>>& _removedSessions) {
	for (auto& session : players) {
		if (!session->stream->GetRawWriteBuffer().empty())
			session->stream->FlushWriteBuffer();
	}
	for (auto& session : _removedSessions)
		session->stream->FlushWriteBuffer();
}

void Server::TickShutdownCountdown() {
	for (uint16_t t = shutdownTimer.load(); t > 1 && !shutdownTimer.compare_exchange_weak(t, t - 1);) {
	}
	if (shutdownTimer.load() == 1)
		RequestShutdown();
}

void Server::OnPlayerBlockBreak(PlayerSessionMP& _session, WorldManager& _world) {
	// Actually break this block
	auto finishMiningWithTool = [&](ItemStack* _held, BlockType _block) {
		if (!_held)
			return;
		auto it = Items::toolBehavior.find(_held->id);
		if (it != Items::toolBehavior.end() && it->second.onBlockFinishMining)
			it->second.onBlockFinishMining(_held, _block);
	};

	BlockType blockType = _session.pendingBlockBreak->lastBlock;
	Int3 blockPos = _session.pendingBlockBreak->lastBlockPos;
	ItemStack* heldItem = _session.inventory.GetHeldItem();

	_session.pendingBlockBreak.reset();
	if (!Items::CanPlayerHarvest(heldItem, blockType)) {
		_world.SetBlock(blockPos, BLOCK_AIR);
		return;
	}

	if (_session.entity) {
		if (auto func = Blocks::blockBehaviors[blockType].onBlockDestroyedByPlayer) {
			func(_world, blockPos, *_session.entity);
		} else {
			Blocks::GenericBreak(_world, blockPos, *_session.entity);
		}
	}

	finishMiningWithTool(heldItem, blockType);

	// Send block break statistic
	Packet::IncrementStatistic pktStat;
	pktStat.amount = 1;
	pktStat.statisticId = (Statistic::BLOCK_BREAK_OFFSET + int32_t(blockType));
	pktStat.Serialize(*_session.stream);

	// Send the particle packet
	Packet::WorldEvent pkt;
	pkt.eventType = PacketData::WorldEvent::BLOCK_BREAK;
	pkt.data = blockType;
	pkt.position = { blockPos.x, int8_t(blockPos.y), blockPos.z };
	_session.entityTracker->SendPacketToViewers(pkt, _session.entity->id);
}

bool Server::TryForceBreak(PlayerSessionMP& _session, WorldManager& _world) {
	if (!_session.pendingBlockBreak.has_value())
		return false;

	if (int32_t(_session.pendingBlockBreak->damage * 100.0f) < Gamerule::Get<int32_t>(Gamerule::Id::BlockBreakGrace)) {
		// We missed the client break, so we need to force it to break on the server side
		_session.pendingBlockBreak->clientBreakMissed = true;
		return false;
	}

	// Success!
	OnPlayerBlockBreak(_session, _world);
	return true;
}

void Server::UpdateBlockBreaking(PlayerSessionMP& _session, WorldManager& _world) {
	if (!_session.pendingBlockBreak.has_value())
		return;

	auto miningConditions = [&]() -> std::pair<bool, bool> {
		bool inWater = _session.entity && _session.entity->HeadInWater();
		bool onGround = !_session.entity || _session.entity->onGround;
		return { inWater, onGround };
	};

	auto finishMiningWithTool = [&](ItemStack* _held, BlockType _block) {
		if (!_held)
			return;
		auto it = Items::toolBehavior.find(_held->id);
		if (it != Items::toolBehavior.end() && it->second.onBlockFinishMining)
			it->second.onBlockFinishMining(_held, _block);
	};

	auto [inWater, onGround] = miningConditions();
	BlockType blockType = _session.pendingBlockBreak->lastBlock;
	Int3 blockPos = _session.pendingBlockBreak->lastBlockPos;
	ItemStack* heldItem = _session.inventory.GetHeldItem();

	float damagePerTick = Items::BlockDamagePerTick(heldItem, blockType, inWater, onGround);

	// Client breaks immediately when blockStrength >= 1
	if (damagePerTick >= 1.0f) {
		if (_session.entity) {
			if (auto func = Blocks::blockBehaviors[blockType].onBlockDestroyedByPlayer) {
				func(_world, blockPos, *_session.entity);
			} else {
				Blocks::BreakAndDropBlock(_world, blockPos);
			}
		}
		finishMiningWithTool(heldItem, blockType);
		_session.pendingBlockBreak.reset();
		return;
	}

	// Dont break if our damage per tick is too low
	if (damagePerTick <= 0.0f) {
		_session.pendingBlockBreak.reset();
		return;
	}

	// See if we can actually break this block
	if (_session.pendingBlockBreak->damage < 1.0f || !_session.pendingBlockBreak->clientBreakMissed) {
		_session.pendingBlockBreak->damage = std::min(1.0f, _session.pendingBlockBreak->damage + damagePerTick);
		return;
	}

	OnPlayerBlockBreak(_session, _world);
}

void Server::ProcessSleeping(Dimension _dimension) {
	// How long (in ticks) a player has to lie in bed before they're "fully asleep"
	static constexpr int SLEEP_TIMER_TARGET = 100;

	WorldManager* world = GetWorldForDimension(_dimension);

	int playingCount = 0;
	int fullyAsleepCount = 0;
	std::vector<std::shared_ptr<PlayerSession>> sleepingSessions;

	for (auto& session : players) {
		if (!session || session->connState != ConnectionState::Playing || session->dimension != _dimension)
			continue;
		if (!session->entity)
			continue;
		playingCount++;

		if (!session->entity->isSleeping)
			continue;

		// Check if our bed is still there
		// and check if it's really still night (in case someone used commands)
		if (world->GetBlockType(session->entity->bedPosition) != BLOCK_BED || !world->IsNight()) {
			session->entity->WakeUp(/*_confirmSpawn=*/false);
			continue;
		}

		sleepingSessions.push_back(session);
		if (session->entity->ticksInBed >= SLEEP_TIMER_TARGET)
			fullyAsleepCount++;
	}

	// Nobody's here, or we have not hit/exceed the minimum sleeping player percentage
	if (playingCount == 0 || ((fullyAsleepCount * 100) / playingCount) < Gamerule::Get<int32_t>(Gamerule::Id::PlayersSleepingPercentage))
		return;

	bool spawnedNightmare = false;
	if (Gamerule::Get<bool>(Gamerule::Id::Nightmares)) {
		for (auto& session : sleepingSessions)
			spawnedNightmare |= Blocks::TrySpawnNightmare(*world, *session->entity);
	}

	if (spawnedNightmare)
		return;

	// Fast-forward to the next morning.
	world->elapsedTicks = ((world->elapsedTicks / DAY_LENGTH) + 1) * DAY_LENGTH;
	world->weatherSystem->ClearWeather();

	// Wake everyone up.
	for (auto& session : sleepingSessions)
		session->entity->WakeUp(/*_confirmSpawn=*/true);
}

std::vector<std::shared_ptr<PlayerSessionMP>> Server::DisconnectClients() {
	// Mark clients who have timed out for removal
	auto now = std::chrono::steady_clock::now();
	for (auto& session : players) {
		if (session->connState == ConnectionState::Playing) {
			auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - session->lastPacketTime).count();
			if (timeoutSeconds > 0 && elapsed > timeoutSeconds) {
				Logger::Info << "Player " << session->username << " timed out\n";
				connStateManager.DisconnectPlayer(*session, "Connection timed out.", *this);
			}
		} else {
			// Kill stuck handshakers
			auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - session->lastPacketTime).count();
			if (timeoutSeconds > 0 && elapsed > timeoutSeconds) {
				session->stream->SetConnected(false);
				Logger::Info << "Disconnected dataless stream. (Most likely a prober!)\n";
			}
		}
	}

	// Force disconnect players that quit
	std::vector<std::shared_ptr<PlayerSessionMP>> removed;
	players.erase(std::remove_if(players.begin(), players.end(),
	                             [&removed](const auto& _session) {
		                             if (_session->stream->IsConnected())
			                             return false;
		                             removed.push_back(_session);
		                             return true;
	                             }),
	              players.end());

	for (auto& session : removed) {
		if (session->entity) {
			Logger::Info << "Disconnected client " << session->username << " with entity id " << session->entity->id
			             << "\n";
			SendGlobalChatMessage("§e" + session->username + " left the game.");

			const bp_player_leave_event event{ reinterpret_cast<bp_player*>(session.get()) };
			addonManager.Broadcast(&bp_addon_events::playerLeave, event);

			if (session->entity->entityManager)
				session->entity->entityManager->RemoveEntity(session->entity->id);
			if (session->entity)
				UnregisterSessionEntity(session->entity->id); 
		}
		IndexRemoveSession(*session);
		chunkSender.Remove(*session);
	}
	return removed;
}

void Server::ProcessIncoming(PlayerSessionMP& _session) {
	WorldManager& sessionWorld = *GetWorldForDimension(_session.dimension);

	// Nothing the client sends before it is fully in-game is meaningful, drop it in O(1)
	if (_session.connState != ConnectionState::Playing || !_session.stream->IsConnected()) {
		_session.stream->Discard();
		return;
	}

	// Cap how much one client can make us do per tick. The rest stays buffered and is handled
	// next tick (a lagging-but-honest client just catches up; a flooder hits the read buffer cap).
	constexpr int K_MAX_PACKETS_PER_TICK = 200;
	int handled = 0;
	bool recvPacket = false;

	while (_session.stream->HasData() && handled++ < K_MAX_PACKETS_PER_TICK) {
		size_t packetMark = _session.stream->Mark();

		PacketId packetId = _session.stream->Read<PacketId>();

		if (_session.stream->CheckAndClearShortRead()) {
			// Not even the ID has fully arrived yet.
			_session.stream->Rollback(packetMark);
			break;
		}

		if (!PacketDispatcher::Dispatch(packetId, _session, sessionWorld, *this))
			return; // session is dead, or sent an unknown packet

		if (_session.stream->CheckAndClearShortRead()) {
			// The packet wasn't full.
			_session.stream->Rollback(packetMark);
			break;
		}

		recvPacket = true;
	}

	// Update our last packet time for the timeout code
	if (recvPacket)
		_session.lastPacketTime = std::chrono::steady_clock::now();
}
