/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once

#include "addon/addon_manager.h"
#include "base_types.h"
#include "dimensions.h"
#include "entities/entity.h"
#include "entities/entity_player.h"
#include "logger.h"
#include "logstream.h"
#include "numeric_structs.h"
#include "packet_data.h"
#include "platform/platform_caps.h"
#include "player/player_session.h"
#include "world/storage/save_manager.h"
#include <atomic>
extern std::atomic<bool> shutdownRequested;

#include "chunk_io/chunk_broadcaster.h"
#include "chunk_io/chunk_sender.h"
#include "commands/command_manager.h"
#include "config/config.h"
#include "networking/packets.h"
#include "packet/packet_dispatcher.h"
#include "player_conn/player_session_mp.h"
#include "player_conn/server_pconnstate_manager.h"
#include "runtime.h"
#include "tick_profiler.h"
#include "trackers/entity_tracker.h"
#include "username.h"
#include "world/world_event_broadcaster.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <packet_ids.h>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#include "world/pending_block.h"

class WorldManager;

#ifdef ONLINE_MODE_AUTHENTICATION
struct Authentication;
#endif
class PublicServer;

// Base server: owns the game runtime and everything needed to simulate the world and talk
// to already-connected sessions (packet handling, chunk sending, entity tracking, commands).
class Server {
public:
	Server();
	virtual ~Server();
	Server(const Server&) = delete;
	Server& operator=(const Server&) = delete;

	// Runs the server until a shutdown is requested. Blocks the calling thread.
	virtual void Run() = 0;

	// Disconnects everyone, saves and closes the world. Safe to call more than once.
	virtual void Stop();

	// Ask this server to stop at the end of its current tick (thread-safe)
	void RequestShutdown() noexcept {
		stopRequested.store(true);
	}
	// True once this server, or the whole process (Ctrl+C etc.), asked to stop
	bool IsShutdownRequested() const noexcept {
		return stopRequested.load() || shutdownRequested.load();
	}

	// Cheap downcast for features that only exist on the dedicated server
	virtual PublicServer* AsPublicServer() noexcept {
		return nullptr;
	}

	// Login hooks
	// Return a kick reason to refuse the login, or nullopt to let the player in.
	virtual std::optional<std::string> CheckLoginAllowed(const PlayerSessionMP& /*_session*/,
	                                                     const std::string& /*_username*/) {
		return std::nullopt;
	}
	virtual bool AllowFloodgatePrefix() {
		return false;
	}
	virtual bool IsOperator(const std::string& /*_username*/) const {
		return false;
	}
#ifdef ONLINE_MODE_AUTHENTICATION
	// nullptr means no online-mode authentication is done
	virtual Authentication* GetAuthentication() noexcept {
		return nullptr;
	}
#endif

protected:
	int serverViewRadius = BPP_DEFAULT_VIEW_DISTANCE;
	int spawnChunkRadius = 5;
	std::atomic<uint16_t> shutdownTimer{ 0 };
	std::atomic<bool> stopRequested{ false };

public:
	Runtime gameRuntime;
	ChunkSender chunkSender;
	PlayerConnStateManager connStateManager;

	// Performance metric
	std::atomic<double> averageTickMs{ 0.0 };
	std::atomic<double> averageTickPerSecond{ 0.0 };

	int flushChunkCount = 10;

	// Entity trackers per dimension
	std::unordered_map<Dimension, std::unique_ptr<EntityTracker>> entityTrackers;

	// Apply a function to a tracker with the tracker being the first paramater of the function
	void RunFunctionOnAllTrackers(const std::function<void(EntityTracker*)>& _func);

	void TickEntityTrackers() {
		for (auto& tracker : entityTrackers) {
			tracker.second->Tick();
		}
	}

	void SavePlayer(PlayerSessionMP& _session) {
		if (!_session.entity) {
			Logger::Error << "Failed to save player data for " << _session.username << ": no entity!\n";
			return;
		}
		auto savedNbt = _session.SerializeToNbt();
		gameRuntime.saveManager.SavePlayerNbt(_session.username, savedNbt);
	}

	void SavePlayer(const std::string& _username) {
		auto session = GetSessionByUsername(_username);
		if (!session) {
			Logger::Error << "Failed to save player data for " << _username << "!\n";
			return;
		}
		SavePlayer(*session);
	}

	void DisconnectPlayer(const std::string& _reason, PlayerSessionMP& _session) {
		this->connStateManager.DisconnectPlayer(_session, _reason, *this);
	}

	std::shared_ptr<PlayerSessionMP> GetSessionById(EntityId _entityId) {
		auto it = sessionEntityIdMap.find(_entityId);
		return it != sessionEntityIdMap.end() ? it->second.lock() : nullptr;
	}

	std::shared_ptr<PlayerSessionMP> GetSessionByUsername(const std::string& _username) {
		for (const auto& player : players) {
			if (UsernameEquals(player->username, _username))
				return player;
		}
		return nullptr;
	}

	std::shared_ptr<PlayerSessionMP> GetSessionByIp(const std::string& _ip) {
		for (const auto& player : players) {
			if (!_ip.empty() && player->ipAddress == _ip) {
				return player;
			}
		}
		return nullptr;
	}

	std::string GetUsernameByEntityId(EntityId _id) {
		auto session = GetSessionById(_id);
		if (!session)
			return "";
		return session->username;
	}

	// Send a message to all players
	void SendGlobalChatMessage(std::string _message) {
		for (auto& other : players) {
			if (!other || other->connState != ConnectionState::Playing)
				continue;
			Packet::ChatMessage reply;
			reply.message = _message;
			reply.Serialize(*other->stream);
		}
		Logger::LogStyled(_message);
	}

	std::vector<std::shared_ptr<PlayerSessionMP>>& GetPlayers() noexcept {
		return players;
	}

	std::vector<std::shared_ptr<PlayerSession>> GetPlayersBase() noexcept {
		std::vector<std::shared_ptr<PlayerSession>> result;
		result.reserve(players.size());
		for (auto& sPtr : players) {
			result.push_back(std::dynamic_pointer_cast<PlayerSession>(sPtr));
		}
		return result;
	}

	const AddonManager& GetAddonManager() noexcept {
		return addonManager;
	}

	CommandManager& GetCommandManager() noexcept {
		return commandManager;
	}

	WorldManager* GetWorldForDimension(Dimension _dim) {
		return gameRuntime.GetWorldForDimension(_dim);
	}

	std::unordered_map<Int32_2, std::vector<PendingBlock>>* GetBlockChangeMapForDimension(Dimension _dim) {
		return &blockChangeMap[_dim];
	}

	uint16_t GetMaxPlayers() const noexcept {
		return maximumPlayers;
	}
	bool CanExecuteCommands() const noexcept;
	bool ExecuteCommand(std::string_view _command, PlayerSessionMP* _sender = nullptr) noexcept;

	EntityTracker* GetEntityTrackerForDimension(Dimension _dim) {
		auto it = entityTrackers.find(_dim);
		if (it == entityTrackers.end())
			return nullptr;
		return entityTrackers.at(_dim).get();
	}

	bool TryForceBreak(PlayerSessionMP& _session, WorldManager& _world);
	double GetTickRate() const noexcept {
		return tickRate;
	}
	void SetTickRate(double _rate);
	bool IsTickFrozen() const noexcept {
		return tickFrozen;
	}
	bool ToggleTickFreeze();
	void QueueTickSteps(int _steps);
	enum class SampleMode : uint8_t {
		None,
		Health,
		Entities
	};
	// Tick profiling is only supported by servers that override this (the dedicated server)
	virtual bool BeginTickSample(SampleMode /*_mode*/, int /*_ticks*/, PlayerSessionMP* /*_requester*/) {
		return false;
	}
	void ResetDimensionState(PlayerSessionMP& _session, Dimension _dim);
	void SendEntityToDimension(Dimension _dim, std::shared_ptr<Entity> _entity);
	void SendPlayerToDimension(Dimension _dim, PlayerSessionMP& _session,
	                           std::optional<Vec3> _destOverride = std::nullopt);
	void SaveLevelFile();
	// Saves a changed gamerule somewhere persistent
	virtual bool PersistGamerule(const std::string& _name);
	void StopTimeout(float _secondsUntilShutdown);
	void ResetTimeout();
	void ProcessIncoming(PlayerSessionMP& _session);
	void RegisterSessionWithEntityId(EntityId _id, std::shared_ptr<PlayerSessionMP> _session) {
		sessionEntityIdMap[_id] = _session;
	}
	void UnregisterSessionEntity(EntityId _id) {
		sessionEntityIdMap.erase(_id);
	}

protected:
	friend bool PacketDispatcher::Dispatch(PacketId _packetId, PlayerSessionMP& _session, WorldManager& _sessionWorld,
	                                       Server& _server);
	friend void ChunkBroadcaster::BroadcastBlockChanges(Server& _server,
	                                                    std::unordered_map<Int32_2, std::vector<PendingBlock>>& _changes,
	                                                    Dimension _dimension, WorldManager& _dimWorld);
	friend void WorldEventBroadcaster::BroadcastWorldEvent(Server& _server, PacketData::WorldEvent _eventType,
	                                                       Int3 _position, int32_t _data, Dimension _dimension,
	                                                       PlayerSessionMP* _triggeringSession, double _rangeSq);

	// Loads/creates the world and registers commands. Call once from the subclass constructor.
	void InitializeGame(const std::string& _levelName, const std::string& _seed, int _viewDistance);

	// Hooks world callbacks (block updates, world events, explosions, entity trackers, ...)
	void InitializeWorldHooks();

	// Generates/loads the spawn chunks (if the gamerule is on). Blocks until done.
	void PrepareSpawnChunks();

	// Adds an already connected session (it starts in the handshake state)
	void AddSession(std::shared_ptr<PlayerSessionMP> _session);

	// Reads and handles packets / connection state for every session
	void ProcessSessions();
	bool ShouldAdvanceSimulation() const noexcept {
		return !tickFrozen || pendingTickSteps > 0;
	}
	bool IsAutosaveTick(bool _advanceSimulation);

	// Saves every in-game player, returns how long it took
	std::chrono::nanoseconds AutosavePlayers(TickProfiler* _profiler = nullptr);

	// Inventories, addon tick, world simulation, sleeping and block change broadcasting
	void TickGameplay(bool _advanceSimulation, TickProfiler* _profiler = nullptr);

	// Entity trackers, weather, dropping dead sessions and flushing outgoing data
	void TickNetworkOutput();

	// Counts down a pending StopTimeout()
	void TickShutdownCountdown();

	// Sends what was written to the session streams this tick. The default flushes
	// synchronously; the dedicated server hands this off to a write thread.
	virtual void FlushOutgoing(std::vector<std::shared_ptr<PlayerSessionMP>>& _removedSessions);

	std::vector<std::shared_ptr<PlayerSessionMP>> DisconnectClients();

	// If every connected player in a dimension is currently sleeping, skip to
	// morning and wake everyone up. Called once per Tick, per dimension.
	void ProcessSleeping(Dimension _dimension);

	// When a player breaks a block
	void OnPlayerBlockBreak(PlayerSessionMP& _session, WorldManager& _world);

	// Chunk-session index helpers
	void IndexAddChunk(PlayerSessionMP& _session, const Int32_2& _pos);
	void IndexRemoveChunk(PlayerSessionMP& _session, const Int32_2& _pos);
	void IndexRemoveSession(PlayerSessionMP& _session);

	// Update our block breaking state
	void UpdateBlockBreaking(PlayerSessionMP& _session, WorldManager& _world);

	// Encodes chunk position + dimension into a single key for chunkSessions.
	// x = chunk X, y = chunk Z, z = dimension id
	static Int32_3 ChunkKey(const Int32_2& _pos, Dimension _dimension) {
		return Int32_3{ _pos.x, _pos.z, int32_t(_dimension) };
	}
	static constexpr int MAX_TICK_CATCH_UP = 5;

	// Global players and dimensional players
	std::vector<std::shared_ptr<PlayerSessionMP>> players;

	// Block change tracking
	std::unordered_map<Dimension, std::unordered_map<Int32_2, std::vector<PendingBlock>>> blockChangeMap;

	// Which sessions currently have a given chunk loaded?
	std::unordered_map<Int32_3, std::vector<PlayerSessionMP*>> chunkSessions;

	bool lastSentRaining = false;

	// Seconds without a packet before a session is dropped. 0 disables the timeout.
	int64_t timeoutSeconds = 60;
	uint16_t maximumPlayers = 20;
	CommandManager commandManager;
	AddonManager addonManager;
	bool stopped = false;
	double tickRate = 20.0;
	std::thread::id commandThreadId{};
	bool tickFrozen = false;
	int pendingTickSteps = 0;
	uint64_t autosaveCounter = 0;

	// Session entity id to session map
	std::unordered_map<EntityId, std::weak_ptr<PlayerSessionMP>> sessionEntityIdMap;
};
