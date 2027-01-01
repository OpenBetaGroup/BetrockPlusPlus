/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 * Copyright (c) 2026, jomner <github.com/jomner>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include "handle_packet.h"
#include "../blocks/server_block_behaviors.h"
#include "../commands/command.h"
#include "../trackers/entity_tracker.h"
#include "addon/addon_impl.h"
#include "addon/addon_manager.h"
#include "addon_api.h"
#include "base_types.h"
#include "blocks.h"
#include "blocks/block_behaviors.h"
#include "blocks/block_properties.h"
#include "chunk.h"
#include "commands/command_manager.h"
#include "constants.h"
#include "damage_types.h"
#include "dimensions.h"
#include "direction.h"
#include "direction_fixer.h"
#include "entities/entity.h"
#include "entities/entity_manager.h"
#include "entities/entity_mp_player.h"
#include "entities/entity_player.h"
#include "enums/items.h"
#include "gamerules.h"
#include "inventory/interactions/player.h"
#include "inventory/inventories.h"
#include "inventory/inventory.h"
#include "inventory/inventory_interaction.h"
#include "inventory/item_stack.h"
#include "items/item_properties.h"
#include "items/tool_properties.h"
#include "logger.h"
#include "logstream.h"
#include "packet_data.h"
#include "packet_utils.h"
#include "player/player_session.h"
#include "player_conn/player_session_mp.h"
#include "server.h"
#include "tile_entities/tile_entity_sign.h"
#include "ucs2.h"
#include "world.h"
#include "world/dimension/dimension.h"
#include <array>
#include <chrono>
#include <cmath>
#include <compare>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

bool IsValidActionInSpawnRadius(PlayerSessionMP& _session, Server& _server, Int3 _pos, WorldManager& _world,
                                int _margin) {
	const int spawnProtection = Gamerule::Get<int32_t>(Gamerule::Id::SpawnProtectionRadius) + _margin;
	if (spawnProtection <= 0)
		return true;
	if (IsOperator(_session, _server))
		return true;

	const Int3 spawn = _world.GetSpawnPoint(/*Adjust=*/false);
	const int64_t dx = int64_t(_pos.x) - spawn.x;
	const int64_t dz = int64_t(_pos.z) - spawn.z;
	const int64_t radius = spawnProtection;

	return dx * dx + dz * dz > radius * radius;
}

namespace HandlePacket {
void KeepAlive(Packet::KeepAlive& /*pkt*/, PlayerSessionMP& _session) {
	Packet::KeepAlive ka;
	ka.Serialize(*_session.stream);
}

void ChatMessage(Packet::ChatMessage& _pkt, PlayerSessionMP& _session,
                 std::vector<std::shared_ptr<PlayerSessionMP>>& _players, WorldManager& _world, CommandManager& _cmdMgr,
                 std::function<void(PlayerSessionMP&)> _transferDimension, Server& _server) {
	if (!_session.entity)
		return;

	// Vanilla caps chat at 100 characters
	constexpr size_t K_MAX_CHAT_LENGTH = 100;
	if (_pkt.message.size() > K_MAX_CHAT_LENGTH * 3 || ToUCS2(_pkt.message).size() > K_MAX_CHAT_LENGTH) {
		_server.DisconnectPlayer("Chat message too long!", _session);
		return;
	}
	// Control characters and the colour-code character (U+00A7, UTF-8 C2 A7) are not allowed from players
	for (size_t i = 0; i < _pkt.message.size(); ++i) {
		const unsigned char c = static_cast<unsigned char>(_pkt.message[i]);
		const bool colorCode = c == 0xC2 && i + 1 < _pkt.message.size() &&
		                       static_cast<unsigned char>(_pkt.message[i + 1]) == 0xA7;
		if (c < 32 || c == 127 || colorCode) {
			_server.DisconnectPlayer("Illegal characters in chat", _session);
			return;
		}
	}

	// Rate limit before doing any real work (addons, commands, broadcast)
	const auto now = std::chrono::steady_clock::now();
	if (_session.recentChatMessageCount == _session.recentChatMessageTimes.size() &&
	    now - _session.recentChatMessageTimes[_session.nextChatMessageTime] < std::chrono::seconds(1)) {
		_server.DisconnectPlayer("Chat spamming!", _session);
		return;
	}
	_session.recentChatMessageTimes[_session.nextChatMessageTime] = now;
	_session.nextChatMessageTime = (_session.nextChatMessageTime + 1) % _session.recentChatMessageTimes.size();
	if (_session.recentChatMessageCount < _session.recentChatMessageTimes.size())
		++_session.recentChatMessageCount;

	{
		bp_player_chat_event event{ .player = reinterpret_cast<bp_player*>(&_session),
			                        .message = _pkt.message.c_str(),
			                        .cancel = false };
		_server.GetAddonManager().Broadcast(&bp_addon_events::playerChat, event);

		if (event.cancel)
			return;
	}

	Logger::Message << "<" << _session.username << "> " << _pkt.message << "\n";
	if (!_pkt.message.empty() && _pkt.message.front() == '/') {
		CommandContext ctx;
		ctx.session = &_session;
		ctx.sender = &_session;
		ctx.executionEntity = _session.entity.get();
		ctx.world = &_world;
		ctx.server = &_server;
		ctx.transferDimension = _transferDimension;
		_cmdMgr.Parse(_pkt.message, ctx);
		return;
	}

	Packet::ChatMessage reply;
	reply.message = "<" + _session.username + "> " + _pkt.message;

	// This includes the current session too
	for (auto& receiver : _players) {
		if (receiver->connState != ConnectionState::Playing)
			continue;
		reply.Serialize(*receiver->stream);
	}
}

void PlayerMovement(Packet::PlayerMovement& _pkt, PlayerSessionMP& _session) {
	if (!_session.entity)
		return;
	_session.entity->onGround = _pkt.onGround;
	if (_pkt.onGround) {
		if (_session.entity->fallDistance > FALL_DAMAGE_FLOOR && Gamerule::Get<bool>(Gamerule::Id::FallDamage))
			_session.entity->AttackEntityFrom(nullptr, int(std::ceil(_session.entity->fallDistance - FALL_DAMAGE_FLOOR)),
			                                  DamageType::Fall);
		_session.entity->fallDistance = 0;
	}
}

static bool HandlePlayerMove(Vec3 _to, PlayerSessionMP& _session, Server& _server) {
	// A vanilla client never sends these. NaN/inf/huge values would make the movement
	// simulation sweep (or loop over) an unbounded area, so reject them before anything else.
	constexpr double K_MAX_HORIZONTAL = double(INT32_MAX);
	constexpr double K_MAX_VERTICAL = 1.0e4;
	if (!std::isfinite(_to.x) || !std::isfinite(_to.y) || !std::isfinite(_to.z)) {
		_server.DisconnectPlayer("Invalid move player packet received", _session);
		return false;
	}

	// We are in a vehicle!
	if (_to.y == -999.0 || (_session.entity && !_session.entity->vehicle.expired())) {
		_session.pendingPosition = _to;
		return true;
	}

	if (std::abs(_to.x) > K_MAX_HORIZONTAL || std::abs(_to.z) > K_MAX_HORIZONTAL || std::abs(_to.y) > K_MAX_VERTICAL) {
		_server.DisconnectPlayer("Illegal position", _session);
		return false;
	}

	if (_session.entity)
		_session.position = _session.entity->position;

	bp_player_move_event event{ .player = reinterpret_cast<bp_player*>(&_session),
		                        .from = { _session.position.x, _session.position.y, _session.position.z },
		                        .to = { _to.x, _to.y, _to.z },
		                        .cancel = false };
	_server.GetAddonManager().Broadcast(&bp_addon_events::playerMove, event);

	const Vec3 finalTo = { event.to.x, event.to.y, event.to.z };

	if (event.cancel || finalTo != _to) {
		Packet::PlayerPositionAndRotation pkt;
		pkt.rotation = _session.rotation;
		pkt.onGround = _session.entity ? _session.entity->onGround : true;
		pkt.position = { finalTo.x, finalTo.y + PLAYER_EYE_HEIGHT, finalTo.z };
		pkt.cameraY = finalTo.y; // This is backwards, thanks notch
		pkt.Serialize(*_session.stream);
	}

	if (event.cancel)
		return false;

	_session.position = { event.from.x, event.from.y, event.from.z };
	_session.pendingPosition = finalTo;

	return true;
}

void PlayerPosition(Packet::PlayerPosition& _pkt, PlayerSessionMP& _session, Server& _server) {
	if (!HandlePlayerMove(_pkt.position, _session, _server))
		return;

	_session.pendingPosition = { _pkt.position.x, _pkt.position.y, _pkt.position.z };
	if (_session.entity) {
		_session.entity->onGround = _pkt.onGround;
		_session.GetEntityAsMPEntity()->HandlePositionChecks();
	}
}

void PlayerRotation(Packet::PlayerRotation& _pkt, PlayerSessionMP& _session) {
	_session.rotation.x = _pkt.yaw;
	_session.rotation.y = _pkt.pitch;
	if (_session.entity) {
		_session.entity->onGround = _pkt.onGround;
	}
}

void PlayerPositionAndRotation(Packet::PlayerPositionAndRotation& _pkt, PlayerSessionMP& _session, Server& _server) {
	_session.rotation.x = _pkt.yaw;
	_session.rotation.y = _pkt.pitch;

	if (!HandlePlayerMove(_pkt.position, _session, _server))
		return;

	_session.pendingPosition = { _pkt.position.x, _pkt.position.y, _pkt.position.z };
	if (_session.entity) {
		_session.entity->onGround = _pkt.onGround;
		_session.GetEntityAsMPEntity()->HandlePositionChecks();
	}
}

void MineBlock(Packet::MineBlock& _pkt, PlayerSessionMP& _session, WorldManager& _world, Server& _server) {
	Int3 packetPos = { _pkt.position.x, _pkt.position.y, _pkt.position.z };

	if (!_session.entity)
		return;

	auto resyncBlock = [&](Int3 _pos) {
		if (!_world.onBlockUpdate)
			return;
		auto* chunk = _world.GetChunkRaw({ _pos.x >> 4, _pos.z >> 4 });
		if (!chunk)
			return;
		UInt8_3 local{ uint8_t(_pos.x & 15), uint8_t(_pos.y), uint8_t(_pos.z & 15) };
		_world.onBlockUpdate(PendingBlock{ .block = chunk->GetBlock(local),
		                                   .blockPos{ _pos.x, _pos.y, _pos.z },
		                                   .light{ chunk->GetBlockLight(local), chunk->GetSkyLight(local) } },
		                     chunk->cpos);
	};

	if (_pkt.status != PacketData::MineStatus::DROPPED_ITEM) {
		Vec3& entityPos = _session.entity->position;
		Vec3 entityEyePos = entityPos.WithOffset(Cardinal::Value::Up, float(_session.entity->GetEyeHeight()));
		Vec3 blockCenter = { packetPos.x + 0.5, packetPos.y + 0.5, packetPos.z + 0.5 };
		Vec3 delta = entityEyePos - blockCenter;
		bool inRange = delta.Length() < MAXIMUM_PLACEMENT_REACH;

		if (!IsValidActionInSpawnRadius(_session, _server, packetPos, _world) || !inRange) {
			resyncBlock(packetPos);
			return;
		}
	}

	switch (_pkt.status) {
	case PacketData::MineStatus::DIGGING_STARTED: {
		// invoke fire extinguish if matched
		Cardinal::Value clickFace = FaceDirectionToDirection(_pkt.face);
		if (clickFace != Cardinal::Value::None) {
			Int3 adjacentPos = packetPos.WithOffset(clickFace);
			if (_world.GetBlockType(adjacentPos) == BLOCK_FIRE) {
				if (auto fn = Blocks::blockBehaviors[BLOCK_FIRE].onBlockClicked) {
					fn(_world, adjacentPos, &_session);
				}
			}
		}

		// to support clients that implement fire collision
		BlockType blockType = _world.GetBlockType(packetPos);
		if (blockType == BLOCK_FIRE) {
			if (auto fn = Blocks::blockBehaviors[BLOCK_FIRE].onBlockClicked) {
				fn(_world, packetPos, &_session);
			}
			return;
		}

		_session.pendingBlockBreak = { .lastBlock = blockType, .lastBlockPos = packetPos };

		float hardness = Blocks::blockProperties[blockType].hardness;
		if (hardness < 0.0f) {
			resyncBlock(packetPos);
			_session.pendingBlockBreak.reset();
			return;
		}

		if (auto fn = Blocks::blockBehaviors[blockType].onBlockClicked) {
			fn(_world, packetPos, &_session);
		}

		ItemStack* heldItem = _session.inventory.GetHeldItem();

		if (heldItem) {
			auto it = Items::toolBehavior.find(heldItem->id);
			if (it != Items::toolBehavior.end() && it->second.onBlockStartMining)
				it->second.onBlockStartMining(heldItem, blockType);
		}
		return;
	}
	case PacketData::MineStatus::DIGGING_FINISHED: {
		BlockType newBlockType = _world.GetBlockType(packetPos);

		if (!_session.pendingBlockBreak.has_value() || _session.pendingBlockBreak->lastBlockPos != packetPos) {
			resyncBlock(packetPos);
			_session.pendingBlockBreak.reset();
			return;
		}

		if (_session.pendingBlockBreak->lastBlock != newBlockType) {
			resyncBlock(packetPos);
			_session.pendingBlockBreak.reset();
			return;
		}

		//TODO: Extract common bp_block_use_event and bp_block_break_event code to some helper
		ItemStack* heldItem = _session.inventory.GetHeldItem();

		// Pin the hotbar slot this break started with
		const int heldNetworkSlot = _session.inventory.activeHotbarSlot + 36;

		bp_block_break_event event{ .player = reinterpret_cast<bp_player*>(&_session),
		                            .world = reinterpret_cast<bp_world*>(&_world),
		                            .tool = AddonHelper::ToBpStack(heldItem),
		                            .blockPos = { packetPos.x, packetPos.y, packetPos.z },
		                            .block = { .id = newBlockType, .meta = _world.GetBlockMeta(packetPos) },
		                            .cancel = false };

		const auto oldItem = heldItem ? *heldItem : ItemStack{};

		_server.GetAddonManager().Broadcast(&bp_addon_events::blockBreak, event);

		// Apply any change the addon made to the tool after the broadcast
		AddonHelper::FromBpStack(heldItem, event.tool);

		if (heldItem && *heldItem != oldItem) {
			PacketUtilities::SendSlot(_session, 0, heldNetworkSlot, heldItem);
		}

		// Resync if we missed our break
		if (event.cancel || !_server.TryForceBreak(_session, _world))
			resyncBlock(packetPos);
		return;
	}
	case PacketData::MineStatus::DROPPED_ITEM: {
		ItemStack* heldStack = _session.inventory.GetHeldItem();
		if (!heldStack)
			return;

		ItemStack droppedStack = *heldStack;
		droppedStack.count = 1;

		if (_session.entity->DropItem(droppedStack))
			heldStack->DecrementCount(1);
		return;
	}
	default:
		return;
	}
}

// TODO: This could use a big refactor ngl...
// Aids: it really could but we are all lazy and it works...
void PlaceBlock(Packet::PlaceBlock& _pkt, PlayerSessionMP& _session, WorldManager& _world, Runtime& _gameRuntime,
                Server& _server) {
	Int3 position = { _pkt.position.x, _pkt.position.y, _pkt.position.z };

	if (!_session.entity)
		return;

	// Block interactions
	BlockType block = _world.GetBlockType(position);

	auto resyncBlock = [&](Int3 _pos) {
		if (!_world.onBlockUpdate)
			return;
		auto* chunk = _world.GetChunkRaw({ _pos.x >> 4, _pos.z >> 4 });
		if (!chunk)
			return;
		UInt8_3 local{ uint8_t(_pos.x & 15), uint8_t(_pos.y), uint8_t(_pos.z & 15) };
		_world.onBlockUpdate(PendingBlock{ .block = chunk->GetBlock(local),
		                                   .blockPos{ _pos.x, _pos.y, _pos.z },
		                                   .light{ chunk->GetBlockLight(local), chunk->GetSkyLight(local) } },
		                     chunk->cpos);
	};

	ItemStack* heldItem = _session.inventory.GetHeldItem();

	// Snapshot the hotbar slot this action started with
	const int heldNetworkSlot = _session.inventory.activeHotbarSlot + 36;

	{
		bp_block_use_event event{ .player = reinterpret_cast<bp_player*>(&_session),
		                          .world = reinterpret_cast<bp_world*>(&_world),
		                          .heldItem = AddonHelper::ToBpStack(heldItem),
		                          .blockPos = { position.x, position.y, position.z },
		                          .block = { block, _world.GetBlockMeta(position) },
		                          .cancel = false };

		const auto oldItem = heldItem ? *heldItem : ItemStack{};

		_server.GetAddonManager().Broadcast(&bp_addon_events::blockUse, event);

		// Apply any change the addon made to the held item, after the broadcast
		AddonHelper::FromBpStack(heldItem, event.heldItem);

		if (heldItem && *heldItem != oldItem) {
			PacketUtilities::SendSlot(_session, 0, heldNetworkSlot, heldItem);
		}

		if (event.cancel) {
			resyncBlock(position);
			return;
		}
	}

	auto canInteract = [&](Int3 _target) -> bool {
		Vec3& entityPos = _session.entity->position;
		Vec3 entityEyePos = entityPos.WithOffset(Cardinal::Value::Up, float(_session.entity->GetEyeHeight()));
		Vec3 blockCenter = { _target.x + 0.5, _target.y + 0.5, _target.z + 0.5 };
		Vec3 delta = entityEyePos - blockCenter;
		bool inRange = delta.Length() < MAXIMUM_PLACEMENT_REACH;
		return inRange && IsValidActionInSpawnRadius(_session, _server, _target, _world, 1);
	};

	// Function returns true if we can place a block after running the function
	if (ServerBlock::blockBehaviors[block].onBlockActivated) {
		if (!canInteract(position)) {
			resyncBlock(position);
			return;
		}
		if (!ServerBlock::blockBehaviors[block].onBlockActivated(_world, position, _session, _gameRuntime)) {
			return;
		}
	}
	// The server didn't override our block's behavior so check the base behavior
	else if (Blocks::blockBehaviors[block].onBlockActivated) {
		if (!canInteract(position)) {
			resyncBlock(position);
			return;
		}
		if (!Blocks::blockBehaviors[block].onBlockActivated(_world, position, &_session)) {
			return;
		}
	}

	if (!heldItem)
		return;

	// Items skip the block placement check below
	if (Items::itemBehavior[heldItem->id].onBlockUse && _pkt.face != PacketData::FaceDirection::INVALID_USE) {
		const Int3 target = position.WithOffset(FaceDirectionToDirection(_pkt.face));
		if (!IsValidActionInSpawnRadius(_session, _server, target, _world, 1)) {
			resyncBlock(position);
			resyncBlock(target);
			PacketUtilities::SendSlot(_session, 0, heldNetworkSlot, heldItem);
			return;
		}
	}

	// NOTE:
	// Invalid Use packet is sent ANYTIME the client predicts a placement will fail (like placing a block inside of yourself)
	if (_pkt.face == PacketData::FaceDirection::INVALID_USE) {
		bp_item_use_event event{ .player = reinterpret_cast<bp_player*>(&_session),
			                     .item = AddonHelper::ToBpStack(heldItem),
			                     .cancel = false };

		const auto oldItem = heldItem ? *heldItem : ItemStack{};

		_server.GetAddonManager().Broadcast(&bp_addon_events::itemUse, event);

		AddonHelper::FromBpStack(heldItem, event.item);

		if (event.cancel || (heldItem && *heldItem != oldItem)) {
			PacketUtilities::SendSlot(_session, 0, heldNetworkSlot, heldItem);
		}

		if (event.cancel)
			return;

		// Food check
		if (Items::IsFood(heldItem->id)) {
			if (auto& fn = Items::itemBehavior[heldItem->id].onUse) {
				fn(_session, heldItem, *_session.entity);
			}
			return;
		}

		// Bow check
		if (heldItem->id == Items::Id::BOW) {
			if (auto& fn = Items::itemBehavior[heldItem->id].onUse)
				fn(_session, heldItem, *_session.entity);
			return;
		}

		// Throwable check
		if (heldItem->id == Items::Id::EGG || heldItem->id == Items::Id::SNOWBALL) {
			if (auto& fn = Items::itemBehavior[heldItem->id].onUse)
				fn(_session, heldItem, *_session.entity);
			return;
		}

		if (heldItem->id == Items::Id::FISHING_ROD) {
			if (auto& fn = Items::itemBehavior[heldItem->id].onUse)
				fn(_session, heldItem, *_session.entity);
			return;
		}
		// Special cases
		bool isBucketItem = (heldItem->id == Items::Id::BUCKET || heldItem->id == Items::Id::BUCKET_WATER ||
		                     heldItem->id == Items::Id::BUCKET_LAVA);
		bool isBoatItem = heldItem->id == Items::Id::BOAT;
		bool hasOnBlockUse = static_cast<bool>(Items::itemBehavior[heldItem->id].onBlockUse);

		if ((isBucketItem || isBoatItem) && hasOnBlockUse) {
			Items::itemBehavior[heldItem->id].onBlockUse(_world, heldItem, position, *_session.entity,
			                                             FaceDirectionToDirection(_pkt.face));
		}
		return;
	}

	if (Items::IsBlock(heldItem->id)) {
		Int3 placePosition = position.WithOffset(FaceDirectionToDirection(_pkt.face));

		auto resyncInvalidBlock = [&]() -> void {
			resyncBlock(position);
			resyncBlock(placePosition);

			// Resync the slot the action started with, to stay consistent with the
			// DecrementCount below even if an addon changed the active slot.
			PacketUtilities::SendSlot(_session, 0, heldNetworkSlot, heldItem);
		};

		if (heldItem->id.value < BLOCK_AIR || heldItem->id.value >= Items::Id::SHOVEL_IRON) {
			resyncInvalidBlock();
			return;
		}

		if (!IsValidActionInSpawnRadius(_session, _server, placePosition, _world)) {
			resyncInvalidBlock();
			return;
		}

		auto blockType = BlockType(heldItem->id.value);

		bp_block_place_event event{ .player = reinterpret_cast<bp_player*>(&_session),
		                            .world = reinterpret_cast<bp_world*>(&_world),
		                            .blockPos = { placePosition.x, placePosition.y, placePosition.z },
		                            .blockId = blockType,
		                            .cancel = false };
		_server.GetAddonManager().Broadcast(&bp_addon_events::blockPlace, event);
		if (!event.cancel) {
			// Do our range check
			Vec3& entityPos = _session.entity->position;
			Vec3 entityEyePos = entityPos.WithOffset(Cardinal::Value::Up, float(_session.entity->GetEyeHeight()));
			Vec3 blockCenter = { position.x + 0.5, position.y + 0.5, position.z + 0.5 };
			Vec3 delta = entityEyePos - blockCenter;
			bool inRange = delta.Length() < MAXIMUM_PLACEMENT_REACH;

			// We can place the block here
			auto function = Blocks::blockBehaviors[blockType].onBlockPlaced;
			if (!function || !inRange) {
				resyncInvalidBlock();
				return;
			}
			bool result = function(_world, placePosition, *_session.entity, FaceDirectionToDirection(_pkt.face),
			                       blockType, Blocks::GetPlacedMeta(blockType, heldItem->data));
			if (result) {
				heldItem->DecrementCount(1);
				PacketUtilities::SendSlot(_session, 0, heldNetworkSlot, heldItem);
			}
		}

		// This helps with responsiveness
		resyncBlock(position);
		resyncBlock(placePosition);
	} else if (Items::IsItem(heldItem->id)) {
		bool isBucketItem = (heldItem->id == Items::Id::BUCKET || heldItem->id == Items::Id::BUCKET_WATER ||
		                     heldItem->id == Items::Id::BUCKET_LAVA);

		if (Items::itemBehavior[heldItem->id].onBlockUse && !isBucketItem) {
			Items::itemBehavior[heldItem->id].onBlockUse(_world, heldItem, position, *_session.entity,
			                                             FaceDirectionToDirection(_pkt.face));
		}

		// Undo the client's guess if this was refused
		resyncBlock(position);
		resyncBlock(position.WithOffset(FaceDirectionToDirection(_pkt.face)));
		PacketUtilities::SendSlot(_session, 0, heldNetworkSlot, heldItem);
	}
}

void SetHotbarSlot(Packet::SetHotbarSlot& _pkt, PlayerSessionMP& _session) {
	if (_pkt.slot < 0 || _pkt.slot >= 9)
		return;
	// Update previously held item
	ItemStack* previousHeldItem = _session.inventory.GetHeldItem();
	if (previousHeldItem)
		if (auto fn = Items::itemBehavior[previousHeldItem->id].onStopHolding) {
			fn(previousHeldItem);
		}
	// Move to new slot
	_session.inventory.activeHotbarSlot = _pkt.slot;
	// Update held item start holding
	// TODO: This doesn't update when an item is given or picked up!!!!
	ItemStack* heldItem = _session.inventory.GetHeldItem();
	if (heldItem)
		if (auto fn = Items::itemBehavior[heldItem->id].onStartHolding) {
			fn(heldItem, _session);
		}
}

// Click handler
void ClickSlot(Packet::ClickSlot& _pkt, PlayerSessionMP& _session) {
	if (_session.inventoryLocked)
		return;
	_session.pendingWindowId = _pkt.windowId;
	_session.pendingTransactionId = _pkt.transactionId;

	auto sendSuccess = [&]() {
		Packet::ContainerTransaction ct;
		ct.accepted = true;
		ct.transactionId = _session.pendingTransactionId;
		ct.windowId = _pkt.windowId;
		ct.Serialize(*_session.stream);
	};

	auto sendFailAndLock = [&]() {
		Packet::ContainerTransaction ct;
		ct.accepted = false;
		ct.transactionId = _session.pendingTransactionId;
		ct.windowId = _pkt.windowId;
		ct.Serialize(*_session.stream);
		_session.inventoryLocked = true;
	};

	// Clicked outside the window
	if (_pkt.slotId == -999) {
		InventoryInteraction* interaction = nullptr;
		if (_pkt.windowId == 0)
			interaction = &_session.inventoryInteraction;
		else if (_session.activeInteraction)
			interaction = _session.activeInteraction.get();
		if (!interaction)
			return;

		if (interaction->carried.id != Items::Id::INVALID) {
			if (_pkt.rightClick) {
				// Drop just one item, keep the rest held
				ItemStack dropped = interaction->carried;
				dropped.count = 1;
				interaction->carried.DecrementCount(1);
				if (interaction->carried.count <= 0)
					interaction->carried = ItemStack{ Items::Id::INVALID };
				_session.entity->DropItem(dropped);
			} else {
				// Drop the entire held stack
				_session.entity->DropItem(interaction->carried);
				interaction->carried = ItemStack{ Items::Id::INVALID };
			}
		}
		sendSuccess();
		return;
	}

	auto handleInventory = [&](InventoryInteraction* _interaction) {
		ItemStack empty{ Items::Id::INVALID };
		if (!_interaction || !_interaction->inventory)
			return;
		ItemStack* expected = _interaction->inventory->GetStackInSlot(_pkt.slotId);
		ItemStack& slotItem = expected ? *expected : empty;
		if (slotItem.id != _pkt.item.id || slotItem.data != _pkt.item.data || slotItem.count != _pkt.item.count) {
			sendFailAndLock();

			// Reset the held cursor
			PacketUtilities::SendSlot(_session, -1, -1, &_interaction->carried);
			PacketUtilities::SendInventory(_session, _pkt.windowId, *_interaction->inventory);
			return;
		}

		// Everything lined up so go as normal
		if (_pkt.shift) {
			_interaction->OnShiftClick(_pkt.slotId);
			_interaction->InitSnapshot();
			sendSuccess();
			return;
		}
		if (_pkt.rightClick) {
			_interaction->OnRightClick(_pkt.slotId);
			_interaction->InitSnapshot();
			sendSuccess();
			return;
		}
		_interaction->OnLeftClick(_pkt.slotId);
		_interaction->InitSnapshot();
		sendSuccess();
		return;
	};

	if (_pkt.windowId == 0) {
		handleInventory(&_session.inventoryInteraction);
		return;
	}
	handleInventory(_session.activeInteraction.get());
}

void CloseContainer(Packet::CloseContainer& _pkt, PlayerSessionMP& _session) {
	if (!_session.entity)
		return;

	if (_pkt.windowId == 0) {
		_session.inventoryInteraction.OnInteractionClosed(*_session.entity);
	}

	// Trigger the close interaction
	if (_session.activeInteraction)
		_session.activeInteraction->OnInteractionClosed(*_session.entity);

	// Get rid of our active interaction and reset the window id
	_session.activeInteraction = nullptr;
	_session.openWindowId = 0;
}

// Client acknowledges a rejected transaction
void ContainerTransaction(Packet::ContainerTransaction& _pkt, PlayerSessionMP& _session) {
	if (_session.inventoryLocked && _pkt.windowId == _session.pendingWindowId &&
	    _pkt.transactionId == _session.pendingTransactionId) {
		_session.inventoryLocked = false;
	}
}

// Other handlers
void InteractWithEntity(Packet::InteractWithEntity& _pkt, PlayerSessionMP& _session, WorldManager& _world) {
	// Check if session entity and source entity match
	if (!_session.entity)
		return;

	if (_pkt.sourceEntityId != _session.entity->id)
		return;

	// Check if target entity exists
	auto entity = _world.entityManager->GetEntityByIdShared(_pkt.targetEntityId);
	auto sourceEntity = _world.entityManager->GetEntityByIdShared(_pkt.sourceEntityId);
	if (!entity || !sourceEntity)
		return;

	if (entity->position.Distance(sourceEntity->position) > 6.0)
		return;

	ItemStack* heldItem = _session.inventory.GetHeldItem();
	if (!heldItem) {
		if (!_pkt.attack) {
			PlayerEntity* playerPtr = static_cast<PlayerEntity*>(sourceEntity.get());
			entity->OnPlayerInteract(playerPtr);
			return;
		}
		ItemStack emptyStack{};
		Items::AttackWithItem(*entity, *sourceEntity, &emptyStack);
		return;
	}

	// Get tool behavior
	auto iter = Items::toolBehavior.find(heldItem->id);
	if (iter == Items::toolBehavior.end()) {
		if (_pkt.attack) {
			Items::AttackWithItem(*entity, *sourceEntity, heldItem);
		} else {
			PlayerEntity* playerPtr = static_cast<PlayerEntity*>(sourceEntity.get());
			entity->OnPlayerInteract(playerPtr);
		}
		return;
	}

	const auto& behavior = iter->second;

	// Attack properly!
	if (_pkt.attack) {
		if (behavior.onEntityAttack)
			behavior.onEntityAttack(*entity, *sourceEntity, heldItem);
		else
			Items::AttackWithItem(*entity, *sourceEntity, heldItem);
	} else {
		if (behavior.onEntityUse)
			behavior.onEntityUse(_world, *entity, heldItem);
		else {
			PlayerEntity* playerPtr = static_cast<PlayerEntity*>(sourceEntity.get());
			entity->OnPlayerInteract(playerPtr);
		}
	}
}

void InteractWithBlock(Packet::InteractWithBlock& /*_pkt*/, PlayerSessionMP& /*_session*/, WorldManager& /*_world*/) {}

void Animation(Packet::Animation& _pkt, PlayerSessionMP& _session, EntityTracker& _entityTracker) {
	// Broadcast what we were sent to players who can see this player
	Packet::Animation anim;
	anim.entityId = _session.entity->id;
	anim.animation = _pkt.animation;
	_entityTracker.SendPacketToViewers(anim, anim.entityId);
}

void PlayerAction(Packet::PlayerAction& _pkt, PlayerSessionMP& _session, EntityTracker& /*_entityTracker*/) {
	auto& entity = _session.entity;
	if (!entity)
		return;
	switch (_pkt.action) {
	case PacketData::PlayerAction::START_SNEAKING:
		entity->UpdateMetadata(entity->flags.isSneaking, true);
		break;
	case PacketData::PlayerAction::STOP_SNEAKING:
		entity->UpdateMetadata(entity->flags.isSneaking, false);
		break;
	case PacketData::PlayerAction::STOP_SLEEPING: {
		entity->WakeUp();
		break;
	}
	default:
		break;
	}
	// Broadcast what we were sent to players who can see this player
}

void Respawn(Packet::Respawn& /*_pkt*/, PlayerSessionMP& _session, Server& _server) {
	if (_session.entity && !_session.entity->isDead)
		return;
	Logger::Info << "Respawned Player " << _session.username << "!\n";

	constexpr Dimension TARGET_DIM = Dimension::Overworld;
	const bool changingDim = _session.dimension != TARGET_DIM;

	// Unregister the dead entity from the world it died in
	auto oldWorld = _server.GetWorldForDimension(_session.dimension);
	oldWorld->entityManager->RemoveEntity(_session.entity->id);
	if (auto entity = _session.GetEntityAsMPEntity())
		entity->session = &_session;

	auto newEntity = std::make_shared<EntityMPPlayer>(std::string(_session.username.begin(), _session.username.end()));
	newEntity->session = &_session;
	newEntity->id = _session.entity->id;
	newEntity->hasBedSpawn = _session.entity->hasBedSpawn;
	newEntity->spawnPosition = _session.entity->spawnPosition;
	_session.entity = newEntity;

	_server.ResetDimensionState(_session, TARGET_DIM);
	if (!changingDim) {
		// We are in the overworld but need the respawning screen to stay
		// The java client will only show the loading terrain screen if the
		// Source dim and target dim are different
		// Pain in my ass -Aids
		Packet::Respawn pkt;
		pkt.dimension = Dimension::Nether;
		pkt.Serialize(*_session.stream);
	}
	_session.connState = ConnectionState::WaitingForSpawnChunks;
	Packet::Respawn pkt;
	pkt.dimension = TARGET_DIM;
	pkt.Serialize(*_session.stream);

	auto world = _server.GetWorldForDimension(TARGET_DIM);
	Int3 spawn = {};
	spawn = _session.entity->hasBedSpawn ? _session.entity->spawnPosition
	                                     : world->GetSpawnPoint(/*Random Adjust=*/true);
	Vec3 spawnLocation = { double(spawn.x) + 0.5, double(CHUNK_HEIGHT) * 4.0, double(spawn.z) + 0.5 };
	_session.pendingRespawn = true;

	newEntity->Teleport(spawnLocation);
	world->entityManager->AddEntity(newEntity, newEntity->id);

	_session.position = spawnLocation;
	_session.pendingTeleport = spawnLocation;
	_session.pendingPosition.reset();

	Packet::SetTime stPkt;
	stPkt.time = world->elapsedTicks;
	stPkt.Serialize(*_session.stream);

	// Send inventory if keep inventory is true
	if (Gamerule::Get<bool>(Gamerule::Id::KeepInventory))
		PacketUtilities::SendInventory(_session, 0, _session.inventory);

	// Reset our equipment profile for the entity tracker
	_session.entity->wasMetadataUpdated = true;
	_session.inventory.activeHotbarSlot = 0;
	_session.entityTracker->GetTrackerForEntityId(_session.entity->id)->equipmentProfile = {};
}

void UpdateSign(Packet::UpdateSign& _pkt, PlayerSessionMP& /*_session*/, WorldManager& _world,
                std::vector<std::shared_ptr<PlayerSessionMP>>& _players) {
	Int3 position = { _pkt.position.x, _pkt.position.y, _pkt.position.z };
	BlockType blockType = _world.GetBlockType(position);
	if (blockType != BLOCK_SIGN_STANDING && blockType != BLOCK_SIGN_WALL)
		return;

	// sanitize in place the same packet is relayed to the viewers below
	for (auto& line : _pkt.lines)
		line = TileEntitySign::SanitizeLine(line);

	auto tile = std::make_shared<TileEntitySign>(position);

	tile->text1 = _pkt.lines[0];
	tile->text2 = _pkt.lines[1];
	tile->text3 = _pkt.lines[2];
	tile->text4 = _pkt.lines[3];

	_world.CreateTileEntity(tile);

	for (auto& viewer : _players) {
		if (viewer->connState != ConnectionState::Playing || viewer->dimension != _world.dimension->id)
			continue;

		Int2 chunkCoord = Int2{ position.x >> 4, position.z >> 4 };
		if (!viewer->sentChunks.contains(chunkCoord))
			continue;

		_pkt.Serialize(*viewer->stream);
	}
}

void Disconnect(Packet::Disconnect& _pkt, PlayerSessionMP& _session, Server& _server) {
	_server.DisconnectPlayer(_pkt.reason, _session);
}

} // namespace HandlePacket