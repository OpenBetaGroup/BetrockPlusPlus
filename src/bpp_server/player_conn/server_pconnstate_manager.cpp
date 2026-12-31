/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 * Copyright (c) 2026, Tad Walter <spacethaddeus@gmail.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include "../packet/packet_utils.h"
#include "../server.h"
#include "./internet/online_auth.h"
#include "addon/addon_manager.h"
#include "addon_api.h"
#include "chunk.h"
#include "chunk_io/chunk_sender.h"
#include "config/config.h"
#include "constants.h"
#include "dimensions.h"
#include "entities/entity_manager.h"
#include "entities/entity_mp_player.h"
#include "entities/entity_player.h"
#include "helpers/java/java_math.h"
#include "inventory/interactions/player.h"
#include "inventory/inventories.h"
#include "inventory/inventory_interaction.h"
#include "logger.h"
#include "logstream.h"
#include "managers/weather_system.h"
#include "networking/network_stream.h"
#include "networking/packets.h"
#include "numeric_structs.h"
#include "player/player_session.h"
#include "player_session_mp.h"
#include "runtime.h"
#include "server_pconnstate_manager.h"
#include "teleporter.h"
#include "username.h"
#include "version.h"
#include "world.h"
#include "world/dimension/dimension.h"
#include "world/storage/save_manager.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <compare>
#include <cstdint>
#include <cstdlib>
#include <future>
#include <memory>
#include <optional>
#include <packet_ids.h>
#include <string>
#include <unordered_set>
#include <vector>

void PlayerConnStateManager::HandleConnectionState(PlayerSessionMP& _session, Server& _server) {
	switch (_session.connState) {
	case ConnectionState::Handshaking:
		HandleHandshake(_session, _server);
		break;
	case ConnectionState::LoggingIn:
		HandleLogin(_session, _server);
		break;
	case ConnectionState::VerifyingUsername:
		HandleVerifyingUsername(_session, _server);
		break;
	case ConnectionState::WaitingForSpawnChunks:
		WaitForSpawnChunks(_session, _server);
		break;
	case ConnectionState::Playing: {
		WorldManager& sessionWorld = *_server.GetWorldForDimension(_session.dimension);
		_server.chunkSender.Enqueue(_session, sessionWorld, 16);
		_server.chunkSender.Flush(_session);
		if (_server.IsTickFrozen() || sessionWorld.elapsedTicks % 20 == 0) {
			// Update the server time so client's don't desync
			Packet::SetTime time;
			time.time = sessionWorld.elapsedTicks;
			time.Serialize(*_session.stream);
		}
		break;
	}
	}
}

void PlayerConnStateManager::HandleHandshake(PlayerSessionMP& _session, Server& _server) {
	if (!_session.stream->HasData())
		return;
	PacketId packetId = _session.stream->Read<PacketId>();

	if (_session.stream->CheckAndClearShortRead())
		return;
	if (packetId != PacketId::PreLogin)
		return;

	Packet::PreLogin incoming;
	incoming.Deserialize(*_session.stream);
	if (_session.stream->CheckAndClearShortRead()) {
		return;
	}

	// NOTE: Ornite hyjacks the PreLogin packet to report which mods it has,
	// so we shouldn't use the PreLogin username to identification.
	// This works on Vanilla Beta 1.7.3, so we should replicate this.
	if (incoming.usernameServerId.starts_with("^@"))
		Logger::Info << "Modified client! Provided mods: " << incoming.usernameServerId << '\n';

	// Authentication
	_session.serverId = "-";
#ifdef ONLINE_MODE_AUTHENTICATION
	if (auto* auth = _server.GetAuthentication(); auth && auth->onlineMode)
		_session.serverId = auth->GenerateAuthHash();
#endif

	Packet::PreLogin response;
	response.usernameServerId = _session.serverId;
	response.Serialize(*_session.stream);

	_session.connState = ConnectionState::LoggingIn;
}

void PlayerConnStateManager::HandleLogin(PlayerSessionMP& _session, Server& _server) {
	if (!_session.stream->HasData())
		return;

	PacketId packetId = _session.stream->Read<PacketId>();
	if (_session.stream->CheckAndClearShortRead())
		return;
	if (packetId != PacketId::Login)
		return;

	Packet::Login incoming;
	incoming.Deserialize(*_session.stream);
	if (_session.stream->CheckAndClearShortRead()) {
		return;
	}
	// Check if the username contains any invalid characters
	if (!IsValidUsername(incoming.username, _server.AllowFloodgatePrefix())) {
		DisconnectPlayer(_session, "Invalid username!", _server, false);
		return;
	}
	_session.username = incoming.username;

	// Server-specific rules (bans, whitelist, ...)
	if (auto reason = _server.CheckLoginAllowed(_session, incoming.username)) {
		DisconnectPlayer(_session, *reason, _server, false);
		return;
	}

	Logger::Info << "Player " << _session.username << " is logging in.\n";

#ifdef ONLINE_MODE_AUTHENTICATION
	if (auto* auth = _server.GetAuthentication(); auth && auth->onlineMode) {
		_session.pendingAuthFuture = auth->IsRegisteredUsernameAsync(_session.serverId, _session.username);
		_session.authStartTime = std::chrono::steady_clock::now();
		_session.connState = ConnectionState::VerifyingUsername;
		return;
	}
#endif

	FinishLogin(_session, _server);
}

void PlayerConnStateManager::HandleVerifyingUsername(PlayerSessionMP& _session, Server& _server) {
#ifdef ONLINE_MODE_AUTHENTICATION
	using namespace std::chrono_literals;
	constexpr auto K_AUTH_TIMEOUT = 20s;

	if (!_session.pendingAuthFuture.valid()) {
		DisconnectPlayer(_session, "Failed to verify username!", _server, false);
		return;
	}

	if (_session.pendingAuthFuture.wait_for(0s) != std::future_status::ready) {
		if (std::chrono::steady_clock::now() - _session.authStartTime > K_AUTH_TIMEOUT)
			DisconnectPlayer(_session, "Login verification timed out!", _server, false);
		return; // Not ready yet - check again next tick.
	}

	const bool verified = _session.pendingAuthFuture.get();
	if (!verified) {
		DisconnectPlayer(_session, "Failed to verify username!", _server, false);
		return;
	}
#endif
	FinishLogin(_session, _server);
}

void PlayerConnStateManager::FinishLogin(PlayerSessionMP& _session, Server& _server) {
	// Check again, as the server may have filled up (or a ban been added) during verification
	if (auto reason = _server.CheckLoginAllowed(_session, _session.username)) {
		DisconnectPlayer(_session, *reason, _server, false);
		return;
	}

	// Replace any session already in the game under this name.
	// This has to happen after verification, or anyone could kick a player by using their name.
	for (const auto& other : _server.GetPlayers()) {
		if (other && other.get() != &_session && other->stream->IsConnected() &&
		    (other->connState == ConnectionState::WaitingForSpawnChunks ||
		     other->connState == ConnectionState::Playing) &&
		    UsernameEquals(other->username, _session.username)) {

			// Save our player state before kicking
			// This was the cause of #230, since returning to the title screen doesn't properly log out a player
			// So immediately logging back in could give load stale player data before the player died
			// The alternative was to save on player death... But this was easier! Oh well!
			Tag otherNbt = other->SerializeToNbt();
			_server.gameRuntime.saveManager.SavePlayerNbt(
			    std::string(_session.username.begin(), _session.username.end()), otherNbt);
			DisconnectPlayer(*other, "Logged in from another location!", _server);
		}
	}

	// Initialize our entity first as the player session depends on it
	if (!_session.entity)
		_session.entity = std::make_shared<EntityMPPlayer>(
		    std::string(_session.username.begin(), _session.username.end()));

	// Load player data before building the Login response so we know which dimension they're in
	auto playerNbt = _server.gameRuntime.saveManager.GetPlayerNbt(
	    std::string(_session.username.begin(), _session.username.end()));
	_session.LoadPlayerNbt(playerNbt);

	// Get the right world pointer
	WorldManager* sessionWorld = _server.GetWorldForDimension(_session.dimension);
	if (!sessionWorld) {
		sessionWorld = _server.GetWorldForDimension(Dimension::Overworld);
		_session.position = Vec3{ NEW_PLAYER_POS_X, NEW_PLAYER_POS_Y, NEW_PLAYER_POS_Z };
	}
	_session.dimension = sessionWorld->dimension->id;

	if (auto entity = _session.GetEntityAsMPEntity())
    	entity->session = &_session;
	_session.entity->id = sessionWorld->entityManager->GetNextEntityId();
	_session.entity->dim = _session.dimension == Dimension::Nether ? Dimension::Nether : Dimension::Overworld;

	{
		const bp_player_join_event event{ reinterpret_cast<bp_player*>(&_session) };
		_server.GetAddonManager().Broadcast(&bp_addon_events::playerJoin, event);
	}

	Packet::Login response;
	response.entityIdProtocolVersion = _session.entity->id;
	response.username = _session.username;
	response.worldSeed = sessionWorld->seed;
	response.dimension = Dimension(_session.dimension);
	response.Serialize(*_session.stream);

	Packet::SetSpawnPosition spawn;
	spawn.position = sessionWorld->spawnPoint;
	spawn.Serialize(*_session.stream);

	Packet::SetHealth health;
	health.health = static_cast<int16_t>(_session.entity->health);
	health.Serialize(*_session.stream);

	Packet::SetTime time;
	time.time = sessionWorld->elapsedTicks;
	time.Serialize(*_session.stream);

	// Get a fresh respawn point
	Int3 respawnPoint = sessionWorld->GetSpawnPoint(/*Random Adjust=*/true);
	Vec3 spawnLocation = { double(respawnPoint.x) + 0.5, double(CHUNK_HEIGHT) * 4.0, double(respawnPoint.z) + 0.5 };

	// If our session position is the default then overwrite it
	if (_session.position == Vec3{ NEW_PLAYER_POS_X, NEW_PLAYER_POS_Y, NEW_PLAYER_POS_Z }) {
		_session.pendingRespawn = true;
		_session.entity->Teleport(spawnLocation);
		_session.position = spawnLocation;
		_session.pendingTeleport = spawnLocation;
	}

	// Log that we logged in!
	Logger::Info << "Player " << _session.username << " logged in with entity ID " << _session.entity->id << " at ("
	             << _session.position.x << ", " << _session.position.y << ", " << _session.position.z
	             << ")\n";

	// Update our last trusted position and rotation
	_session.entity->rotationYaw = _session.rotation.x;
	_session.entity->rotationPitch = _session.rotation.y;

	_session.entity->oldCenterPos = { int(std::floor(_session.entity->position.x)) >> 4, int(std::floor(_session.entity->position.z)) >> 4 };

	// Let everyone else know we logged in
	_server.SendGlobalChatMessage("§e" + _session.username + " joined the game.");

	// Send our inventory
	PacketUtilities::SendInventory(_session, 0, _session.inventory);

	// Snapshot current contents
	_session.inventoryInteraction.InitSnapshot();

	_session.connState = ConnectionState::WaitingForSpawnChunks;
}

void PlayerConnStateManager::DisconnectPlayer(PlayerSessionMP& _session, const std::string& _reason, Server& _server,
                                              bool _doSave) {
	// Force close inventory
	if (_session.entity)
		_session.inventoryInteraction.OnInteractionClosed(*_session.entity);

	// Force close our window
	if (_session.activeInteraction && _session.entity)
		_session.activeInteraction->OnInteractionClosed(*_session.entity);

	// Save our player data
	if (_doSave) {
		if (_session.entity)
			_session.entity->UnmountEntity();
		_server.SavePlayer(_session);
	}

	// Send disconnect reason to the leaving player
	Packet::Disconnect kick;
	kick.reason = _reason;
	kick.Serialize(*_session.stream);
	_session.stream->FlushWriteBuffer();
	_session.stream->SetConnected(false);
	_session.server = nullptr;
	Logger::Info << "Player " << _session.username << " disconnected: " << _reason << "\n";
}

static int PORTAL_SEARCH_CHUNK_RADIUS = 8; // 128 blocks
static constexpr int PORTAL_BUILD_CHUNK_RADIUS = 2;

static bool PortalAreaReady(WorldManager& _world, const Vec3& _pos) {
	int cx = MathHelper::FloorDouble(_pos.x) >> 4;
	int cz = MathHelper::FloorDouble(_pos.z) >> 4;

	PORTAL_SEARCH_CHUNK_RADIUS = std::min(8, _world.GetViewRadius());

	for (int dx = -PORTAL_SEARCH_CHUNK_RADIUS; dx <= PORTAL_SEARCH_CHUNK_RADIUS; dx++) {
		for (int dz = -PORTAL_SEARCH_CHUNK_RADIUS; dz <= PORTAL_SEARCH_CHUNK_RADIUS; dz++) {
			Chunk* c = _world.GetChunkRaw({ cx + dx, cz + dz });
			if (!_world.IsChunkValid(c))
				return false; // not generated/loaded yet

			bool inBuildArea = std::abs(dx) <= PORTAL_BUILD_CHUNK_RADIUS && std::abs(dz) <= PORTAL_BUILD_CHUNK_RADIUS;
			if (inBuildArea && !c->isTerrainPopulated)
				return false; // population could overwrite a portal
		}
	}
	return true;
}

void PlayerConnStateManager::WaitForSpawnChunks(PlayerSessionMP& _session, Server& _server) {
	WorldManager& sessionWorld = *_server.GetWorldForDimension(_session.dimension);

	if (!_session.entity->world)
		_session.entity->world = &sessionWorld;
	_server.chunkSender.Enqueue(_session, sessionWorld, _server.flushChunkCount);
	_server.chunkSender.Flush(_session);

	if (_session.pendingPortalPlacement) {
		if (!PortalAreaReady(sessionWorld, _session.position))
			return;

		Teleporter::PlaceAtValidTransferSpot(sessionWorld, *_session.entity);
		_session.position = _session.entity->position;
		_session.pendingTeleport = _session.position;
		_session.pendingPortalPlacement = false;
		_session.portalAreaLoaded = true;
		_server.ResetDimensionState(_session, _session.dimension);
	}

	// Spawn chunk radius; 3 chunks in each direction
	int spawnChunkX = int(std::floor(_session.position.x)) >> 4;
	int spawnChunkZ = int(std::floor(_session.position.z)) >> 4;

	int radius = std::min<int>(3, sessionWorld.GetViewRadius());

	int totalSpawnChunks = ((radius * 2) + 1) * ((radius * 2) + 1);
	int loadedChunks = 0;

	for (int dx = -radius; dx <= radius; dx++) {
		for (int dz = -radius; dz <= radius; dz++) {
			Int32_2 p{ spawnChunkX + dx, spawnChunkZ + dz };
			if (_session.flushedChunks.contains(p))
				loadedChunks++;
		}
	}

	if (loadedChunks < totalSpawnChunks)
		return;

	// If we didn't find a respawn point, check our respawn state
	std::optional<Vec3> respawnOptional = _session.position;
	if (_session.pendingRespawn) {
		if (!_session.entity->world)
			_session.entity->world = &sessionWorld;
		respawnOptional = _session.entity->CheckRespawnState();
		if (!respawnOptional)
			return;
		_session.rotation = { 0.0, 0.0 };
		_session.pendingRespawn = false;
	}
	Vec3 respawnPos = *respawnOptional;

	// Small nudge so we dont fall through the floor
	respawnPos.y += 0.001;

	// Update our last trusted position
	_session.entity->position = respawnPos;
	_session.pendingTeleport = respawnPos;
	_session.position = respawnPos;
	_session.entity->RebuildCollider();

	// Tell our client
	Packet::PlayerPositionAndRotation pkt;
	pkt.rotation = _session.rotation;
	pkt.onGround = false;
	pkt.position = { respawnPos.x, respawnPos.y + PLAYER_EYE_HEIGHT, respawnPos.z };
	pkt.cameraY = respawnPos.y; // This is backwards, thanks notch
	pkt.Serialize(*_session.stream);

	// Set view distance to server default
	_session.portalAreaLoaded = false;
	_session.pendingPortalPlacement = false;

	// Send weather
	PacketUtilities::SendWeatherToPlayer(_session, sessionWorld.weatherSystem->GetWeatherState());

	// Send time
	Packet::SetTime tPkt;
	tPkt.time = sessionWorld.elapsedTicks;
	tPkt.Serialize(*_session.stream);

	_session.connState = ConnectionState::Playing;

	// Register our entity with the world
	// This variable should be called "isFirstJoin"...
	// Oh well! 
	if (!_session.entityRegistered) {
		_server.RegisterSessionWithEntityId(_session.entity->id, _session.shared_from_this());
		sessionWorld.entityManager->AddEntity(_session.entity, _session.entity->id);
	}

	// Give our player session a pointer to the entity tracker
	_session.entityTracker = _server.GetEntityTrackerForDimension(_session.dimension);

	// Welcome message
	if (!_session.entityRegistered) {
		Logger::Info << "Client connected\n";

		Packet::ChatMessage welcomeMsg;
		welcomeMsg.message = std::string("§eThis Server runs on ") + std::string(PROJECT_FULL_VERSION_LABEL);
		welcomeMsg.Serialize(*_session.stream);
	}

	_session.entityRegistered = true;
}
