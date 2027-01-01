/*
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "addon_impl.h"
#include "addon.h"
#include "base_structs.h"
#include "blocks.h"
#include "chunk.h"
#include "commands/command.h"
#include "commands/command_manager.h"
#include "constants.h"
#include "entities/entity.h"
#include "entities/entity_mp_player.h"
#include "logger.h"
#include "logstream.h"
#include "networking/packets.h"
#include "numeric_structs.h"
#include "player/player_session.h"
#include "player_conn/player_session_mp.h"
#include "server.h"
#include "subchunk.h"
#include "version.h"
#include "world.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <utility>

static constexpr Addon* InternalGetAddon(const bp_api* _api) {
	return static_cast<Addon*>(_api->internal);
}

void LogInfo(const bp_api* _api, const char* _message) {
	Addon* addon = InternalGetAddon(_api);
	Logger::Info << "[" << addon->info.name << "] " << _message << "\n";
}

void LogWarning(const bp_api* _api, const char* _message) {
	Addon* addon = InternalGetAddon(_api);
	Logger::Warning << "[" << addon->info.name << "] " << _message << "\n";
}

void LogError(const bp_api* _api, const char* _message) {
	Addon* addon = InternalGetAddon(_api);
	Logger::Error << "[" << addon->info.name << "] " << _message << "\n";
}

int GetPlayerCount(const bp_api* _api) {
	Addon* addon = InternalGetAddon(_api);
	return addon->server->GetPlayers().size();
}

bp_player* GetPlayerAt(const bp_api* _api, int _index) {
	Addon* addon = InternalGetAddon(_api);
	const auto& players = addon->server->GetPlayers();

	if (_index < 0 || static_cast<size_t>(_index) >= players.size())
		return nullptr;

	const auto& player = players[size_t(_index)];
	if (!player)
		return nullptr;

	return reinterpret_cast<bp_player*>(player.get());
}

void ServerStop(const bp_api* _api, float _timeout) {
	if (!_api || !_api->internal)
		return;
	Addon* addon = InternalGetAddon(_api);
	if (!addon->server)
		return;
	addon->server->StopTimeout(_timeout);
}

double ServerGetTpsAverage(const bp_api* _api) {
	if (!_api || !_api->internal)
		return 0.0;
	Addon* addon = InternalGetAddon(_api);
	if (!addon->server)
		return 0.0;
	const double tps = addon->server->averageTickPerSecond.load();
	return tps > 0.0 ? tps : addon->server->GetTickRate();
}

double ServerGetMsptAverage(const bp_api* _api) {
	if (!_api || !_api->internal)
		return 0.0;
	Addon* addon = InternalGetAddon(_api);
	if (!addon->server)
		return 0.0;
	return addon->server->averageTickMs.load();
}

const char* ServerGetVersion() {
	return PROJECT_VERSION_FULL_STRING.data();
}

void PlayerSendMessage(bp_player* _player, const char* _message) {
	auto player = reinterpret_cast<PlayerSessionMP*>(_player);

	Packet::ChatMessage pak;
	pak.message = std::string(_message);
	pak.Serialize(*player->stream);
}

void PlayerKick(const bp_api* _api, bp_player* _player, const char* _reason) {
	auto player = reinterpret_cast<PlayerSessionMP*>(_player);
	Addon* addon = InternalGetAddon(_api);
	addon->server->DisconnectPlayer(_reason, *player);
}

const char* PlayerGetUsername(bp_player* _player) {
	auto player = reinterpret_cast<PlayerSession*>(_player);
	return player->username.c_str();
}

bp_entity* PlayerGetEntity(bp_player* _player) {
	auto player = reinterpret_cast<PlayerSession*>(_player);
	return reinterpret_cast<bp_entity*>(player->entity.get());
}

bp_vec3 EntityGetPosition(bp_entity* _entity) {
	auto entity = reinterpret_cast<Entity*>(_entity);
	return { entity->position.x, entity->position.y, entity->position.z };
}

void EntitySetPosition(bp_entity* _entity, bp_vec3 _pos) {
	auto entity = reinterpret_cast<Entity*>(_entity);
	entity->Teleport({ _pos.x, _pos.y, _pos.z });
}

bp_world* EntityGetWorld(bp_entity* _entity) {
	auto entity = reinterpret_cast<Entity*>(_entity);
	return reinterpret_cast<bp_world*>(entity->world);
}

bp_player* EntityToPlayer(bp_entity* _entity) {
	// This code is just perfect
	auto entity = reinterpret_cast<Entity*>(_entity);
	if (auto player = dynamic_cast<EntityMPPlayer*>(entity)) {
		return reinterpret_cast<bp_player*>(player->session);
	}
	return nullptr;
}

bp_block GetBlock(bp_world* _world, bp_block_pos _pos) {
	auto world = reinterpret_cast<WorldManager*>(_world);
	Int3 blockPos{ _pos.x, _pos.y, _pos.z };
	auto id = world->GetBlockId(blockPos);
	auto meta = world->GetMetadata(blockPos);
	return bp_block{ .id = id, .meta = meta };
}

void SetBlock(bp_world* _world, bp_block_pos _pos, bp_block _block) {
	auto world = reinterpret_cast<WorldManager*>(_world);
	Int3 blockPos{ _pos.x, _pos.y, _pos.z };
	world->SetBlock(blockPos, static_cast<BlockType>(_block.id), _block.meta);
}

void SendBlockUpdate(bp_world* _world, bp_block_pos _pos, bp_block _block) {
	auto world = reinterpret_cast<WorldManager*>(_world);
	if (!world->onBlockUpdate)
		return;
	auto* chunk = world->GetChunkRaw({ _pos.x >> 4, _pos.z >> 4 });
	if (!chunk)
		return;
	UInt8_3 local{ uint8_t(_pos.x & 15), uint8_t(_pos.y), uint8_t(_pos.z & 15) };
	world->onBlockUpdate(PendingBlock{ .block{ .type = static_cast<BlockType>(_block.id), .data = _block.meta },
	                                   .blockPos{ _pos.x, _pos.y, _pos.z },
	                                   .light{ chunk->GetBlockLight(local), chunk->GetSkyLight(local) } },
	                     chunk->cpos);
}

static Chunk* GetReadyChunk(bp_world* _world, bp_vec2i _pos) {
	auto world = reinterpret_cast<WorldManager*>(_world);
	auto* chunk = world->GetChunkRaw({ _pos.x, _pos.y });
	return world->IsChunkValid(chunk) ? chunk : nullptr;
}

static_assert(BP_CHUNK_WIDTH == CHUNK_WIDTH && BP_CHUNK_HEIGHT == CHUNK_HEIGHT && BP_CHUNK_VOLUME == CHUNK_VOLUME,
              "addon_api.h chunk dimensions must match the server's");

static constexpr size_t ChunkIndex(uint8_t _x, uint8_t _y, uint8_t _z) {
	return size_t(_y + (_z * CHUNK_HEIGHT) + (_x * CHUNK_HEIGHT * CHUNK_WIDTH));
}

template <typename WriteFn>
static void ForEachChunkVoxel(const Chunk& _chunk, WriteFn&& _write) {
	for (uint8_t s = 0; s < SUB_CHUNK_COUNT; s++) {
		const SubChunk& sub = _chunk.subChunks[size_t(s)];
		for (uint8_t ly = 0; ly < SUB_CHUNK_SIZE; ly++) {
			const uint8_t y = (s * SUB_CHUNK_SIZE) + ly;
			for (uint8_t z = 0; z < CHUNK_WIDTH; z++) {
				for (uint8_t x = 0; x < CHUNK_WIDTH; x++)
					_write(sub, SubChunk::LocalIndex({ x, y, z }), ChunkIndex(x, y, z));
			}
		}
	}
}

bool IsChunkLoaded(bp_world* _world, bp_vec2i _pos) {
	return GetReadyChunk(_world, _pos) != nullptr;
}

bool IsChunkFinished(bp_world* _world, bp_vec2i _pos) {
	auto* chunk = GetReadyChunk(_world, _pos);
	return chunk && chunk->state.load() == ChunkState::Lit;
}

bool GetChunkBlockArray(bp_world* _world, bp_vec2i _pos, int8_t* _out) {
	auto* chunk = _out ? GetReadyChunk(_world, _pos) : nullptr;
	if (!chunk)
		return false;
	ForEachChunkVoxel(*chunk, [&](const SubChunk& _sub, int _local, size_t _index) {
		_out[_index] = int8_t(_sub.GetBlock(_local));
	});
	return true;
}

bool GetChunkMetaArray(bp_world* _world, bp_vec2i _pos, uint8_t* _out) {
	auto* chunk = _out ? GetReadyChunk(_world, _pos) : nullptr;
	if (!chunk)
		return false;
	ForEachChunkVoxel(*chunk, [&](const SubChunk& _sub, int _local, size_t _index) {
		_out[_index] = _sub.GetMeta(_local);
	});
	return true;
}

bool GetChunkBlockMetaArray(bp_world* _world, bp_vec2i _pos, bp_block* _out) {
	auto* chunk = _out ? GetReadyChunk(_world, _pos) : nullptr;
	if (!chunk)
		return false;
	ForEachChunkVoxel(*chunk, [&](const SubChunk& _sub, int _local, size_t _index) {
		_out[_index] = bp_block{ .id = int8_t(_sub.GetBlock(_local)), .meta = _sub.GetMeta(_local) };
	});
	return true;
}

bool GetChunkBlockLightArray(bp_world* _world, bp_vec2i _pos, uint8_t* _out) {
	auto* chunk = _out ? GetReadyChunk(_world, _pos) : nullptr;
	if (!chunk)
		return false;
	ForEachChunkVoxel(*chunk, [&](const SubChunk& _sub, int _local, size_t _index) {
		_out[_index] = _sub.GetBlockLight(_local);
	});
	return true;
}

bool GetChunkSkyLightArray(bp_world* _world, bp_vec2i _pos, uint8_t* _out) {
	auto* chunk = _out ? GetReadyChunk(_world, _pos) : nullptr;
	if (!chunk)
		return false;
	ForEachChunkVoxel(*chunk, [&](const SubChunk& _sub, int _local, size_t _index) {
		_out[_index] = _sub.GetSkyLight(_local);
	});
	return true;
}

bool GetChunkLightArray(bp_world* _world, bp_vec2i _pos, uint8_t* _out) {
	auto* chunk = _out ? GetReadyChunk(_world, _pos) : nullptr;
	if (!chunk)
		return false;
	ForEachChunkVoxel(*chunk, [&](const SubChunk& _sub, int _local, size_t _index) {
		_out[_index] = std::max(_sub.GetBlockLight(_local), _sub.GetSkyLight(_local));
	});
	return true;
}

bool GetChunkHeightmap(bp_world* _world, bp_vec2i _pos, uint8_t* _out) {
	auto* chunk = _out ? GetReadyChunk(_world, _pos) : nullptr;
	if (!chunk)
		return false;
	static_assert(sizeof(Chunk::heightMap) == BP_CHUNK_AREA);
	std::memcpy(_out, chunk->heightMap, BP_CHUNK_AREA);
	return true;
}

static bool AreBlockIdsValid(const int8_t* _ids, size_t _stride) {
	for (size_t i = 0; i < BP_CHUNK_VOLUME; i++) {
		const int8_t id = _ids[i * _stride];
		if (id < BLOCK_AIR || id >= BLOCK_MAX)
			return false;
	}
	return true;
}

bool SetChunkBlockArray(bp_world* _world, bp_vec2i _pos, int8_t* _in) {
	if (!_in || !AreBlockIdsValid(_in, 1))
		return false;
	auto world = reinterpret_cast<WorldManager*>(_world);
	return world->RewriteChunk({ _pos.x, _pos.y }, [_in](UInt8_3 _local, Block _old) {
		return Block{ static_cast<BlockType>(_in[ChunkIndex(_local.x, _local.y, _local.z)]), _old.data };
	});
}

bool SetChunkMetaArray(bp_world* _world, bp_vec2i _pos, uint8_t* _in) {
	if (!_in)
		return false;
	auto world = reinterpret_cast<WorldManager*>(_world);
	return world->RewriteChunk({ _pos.x, _pos.y }, [_in](UInt8_3 _local, Block _old) {
		return Block{ _old.type, _in[ChunkIndex(_local.x, _local.y, _local.z)] };
	});
}

bool SetChunkBlockMetaArray(bp_world* _world, bp_vec2i _pos, bp_block* _in) {
	if (!_in || !AreBlockIdsValid(&_in->id, sizeof(bp_block)))
		return false;
	auto world = reinterpret_cast<WorldManager*>(_world);
	return world->RewriteChunk({ _pos.x, _pos.y }, [_in](UInt8_3 _local, Block) {
		const bp_block& block = _in[ChunkIndex(_local.x, _local.y, _local.z)];
		return Block{ static_cast<BlockType>(block.id), block.meta };
	});
}
bool ExecuteCommand(const bp_api* _api, bp_player* _sender, const char* _command) noexcept {
	try {
		if (!_api || !_api->internal || !_command)
			return false;

		Addon* addon = InternalGetAddon(_api);
		if (!addon || !addon->server)
			return false;
		Server* server = addon->server;
		if (!server->CanExecuteCommands())
			return false;

		auto sender = reinterpret_cast<PlayerSessionMP*>(_sender);
		return server->ExecuteCommand(_command, sender);
	} catch (...) {
		return false;
	}
}

bp_cmd_node* MakeCommandNode(const char* _name, bp_cmd_node_type _type) {
	auto node = new bp_cmd_node();
	node->name = _name;
	// The ordering matches, we can cast directly
	node->type = static_cast<strategos::NodeType>(_type);
	return node;
}

bp_cmd_node* MakeIntegerCmdNode(const char* _name, int _min, int _max) {
	auto node = MakeCommandNode(_name, BP_CMD_INTEGER);
	node->settings = strategos::IntSettings{ _min, _max };
	return node;
}

bp_cmd_node* MakeFloatCmdNode(const char* _name, float _min, float _max) {
	auto node = MakeCommandNode(_name, BP_CMD_FLOAT);
	node->settings = strategos::FloatSettings{ _min, _max };
	return node;
}

bp_cmd_node* MakeEnumCmdNode(const char* _name, const char* _values[]) {
	auto node = MakeCommandNode(_name, BP_CMD_ENUM);
	std::vector<std::string> valuesVec;
	if (_values != nullptr) {
		for (size_t i = 0; _values[i] != nullptr; ++i) {
			valuesVec.emplace_back(_values[i]);
		}
	}
	node->settings = strategos::EnumSettings{ std::move(valuesVec) };
	return node;
}

void AddCmdNodeChild(bp_cmd_node* _parent, bp_cmd_node* _child) {
	_parent->children.push_back(_child);
}

void SetCmdNodeAction(const bp_api* _api, bp_cmd_node* _node, bp_cmd_action_fn _action, void* _userData) {
	_node->action = [_action, _api, _userData](const strategos::CmdNode& _cmdNode, void* _cmdCtxPtr) {
		const bp_cmd_action_ctx context{ .cmdNode = _cmdNode, .cmdCtx = CmdCtx(_cmdCtxPtr) };
		_action(_api, &context, _userData);
	};
}

void SetCmdNodeDescription(bp_cmd_node* _node, const char* _description) {
	_node->description = _description;
}

void SetCmdNodeOpFlag(bp_cmd_node* _node) {
	_node->requiresOperator = true;
}

void SendCmdActionFeedback(const bp_cmd_action_ctx* _ctx, const char* _message) {
	SendFeedback(_ctx->cmdCtx, _message);
}

bp_entity* GetCmdActionExecutor(const bp_cmd_action_ctx* _ctx) {
	return reinterpret_cast<bp_entity*>(_ctx->cmdCtx.executionEntity);
}

bool GetCmdStringArg(const bp_cmd_action_ctx* _ctx, const char* _name, const char** _out) {
	if (auto value = _ctx->cmdNode.get_arg<std::string>(_name)) {
		*_out = _ctx->stringArgs.emplace_back(std::move(*value)).c_str();
		return true;
	}
	return false;
}

bool GetCmdIntegerArg(const bp_cmd_action_ctx* _ctx, const char* _name, int* _out) {
	if (auto value = _ctx->cmdNode.get_arg<int>(_name)) {
		*_out = *value;
		return true;
	}
	return false;
}

bool GetCmdFloatArg(const bp_cmd_action_ctx* _ctx, const char* _name, float* _out) {
	if (auto value = _ctx->cmdNode.get_arg<float>(_name)) {
		*_out = *value;
		return true;
	}
	return false;
}

bool GetCmdBooleanArg(const bp_cmd_action_ctx* _ctx, const char* _name, bool* _out) {
	if (auto value = _ctx->cmdNode.get_arg<bool>(_name)) {
		*_out = *value;
		return true;
	}
	return false;
}

bool GetCmdEnumArg(const bp_cmd_action_ctx* _ctx, const char* _name, int* _out) {
	if (auto value = _ctx->cmdNode.get_arg<int>(_name)) {
		*_out = *value;
		return true;
	}
	return false;
}

bool GetCmdVec3Arg(const bp_cmd_action_ctx* _ctx, const char* _name, bp_cmd_vec3* _out) {
	if (auto value = _ctx->cmdNode.get_arg<strategos::Vec3>(_name)) {
		_out->x = value->pos[0];
		_out->y = value->pos[1];
		_out->z = value->pos[2];
		_out->relativeAxes = value->relative_axes;
		return true;
	}
	return false;
}

strategos::Node TranslateCommandTree(const bp_cmd_node* _root) {
	strategos::Node newRoot;
	// Copy everything except the extra children vector
	// NOLINTNEXTLINE(cppcoreguidelines-slicing) // Suppress object slicing warning
	static_cast<strategos::AbstractNode&>(newRoot) = *_root;

	for (auto* child : _root->children) {
		newRoot.then(TranslateCommandTree(child));
	}

	delete _root;
	return newRoot;
}

void RegisterCommand(const bp_api* _api, bp_cmd_node* _root) {
	Addon* addon = InternalGetAddon(_api);
	addon->registeredCommands.push_back(_root->name);
	addon->server->GetCommandManager().Dispatcher().add_command(TranslateCommandTree(_root));
}

bool UnregisterCommand(const bp_api* _api, const char* _name) {
	Addon* addon = InternalGetAddon(_api);
	auto it = std::ranges::find(addon->registeredCommands, _name);
	if (it == addon->registeredCommands.end())
		return false;
	addon->registeredCommands.erase(it);

	return addon->server->GetCommandManager().Dispatcher().remove_command(_name);
}

bp_api MakeAddonAPI(Addon* _addon) {
	return bp_api{
		.version = ADDON_API_VERSION,
		.internal = _addon,
		.log = { .info = LogInfo, .warning = LogWarning, .error = LogError },
		.server = { .getPlayerCount = GetPlayerCount, .getPlayerAt = GetPlayerAt, .stop = ServerStop, .getMsptAverage = ServerGetMsptAverage, .getTpsAverage = ServerGetTpsAverage, .getVersion = ServerGetVersion },
		.player = { .sendMessage = PlayerSendMessage, .kick = PlayerKick, .getUsername = PlayerGetUsername, .getEntity = PlayerGetEntity, },
		.entity = { .getPosition = EntityGetPosition, .setPosition = EntitySetPosition, .getWorld = EntityGetWorld, .toPlayer = EntityToPlayer },
		.world = { .setBlock = SetBlock,
			.getBlock = GetBlock,
			.sendBlockUpdate = SendBlockUpdate,
			.isChunkLoaded = IsChunkLoaded,
			.isChunkFinished = IsChunkFinished,
			.getChunkBlockArray = GetChunkBlockArray,
			.getChunkMetaArray = GetChunkMetaArray,
			.getChunkBlockMetaArray = GetChunkBlockMetaArray,
			.getChunkBlockLightArray = GetChunkBlockLightArray,
			.getChunkSkyLightArray = GetChunkSkyLightArray,
			.getChunkLightArray = GetChunkLightArray,
			.getChunkHeightmap = GetChunkHeightmap,
			.setChunkBlockArray = SetChunkBlockArray,
			.setChunkMetaArray = SetChunkMetaArray,
			.setChunkBlockMetaArray = SetChunkBlockMetaArray },
		.cmd = { .makeNode = MakeCommandNode,
			.makeIntegerEx = MakeIntegerCmdNode,
			.makeFloatEx = MakeFloatCmdNode,
			.makeEnum = MakeEnumCmdNode,
			.addChild = AddCmdNodeChild,
			.sendActionFeedback = SendCmdActionFeedback,
			.getActionExecutor = GetCmdActionExecutor,
			.getStringArg = GetCmdStringArg,
			.getIntegerArg = GetCmdIntegerArg,
			.getFloatArg = GetCmdFloatArg,
			.getBooleanArg = GetCmdBooleanArg,
			.getEnumArg = GetCmdEnumArg,
			.getVec3Arg = GetCmdVec3Arg,
			.setAction = SetCmdNodeAction,
			.setDescription = SetCmdNodeDescription,
			.requireOperator = SetCmdNodeOpFlag,
			.registerCommand = RegisterCommand,
			.unregisterCommand = UnregisterCommand,
			.execute = ExecuteCommand }
	};
}