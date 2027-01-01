/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "blocks.h"
#include "blocks/block_behaviors.h"
#include "blocks/block_properties.h"
#include "direction.h"
#include "entities/entity.h"
#include "helpers/direction_fixer.h"
#include "internal.h"
#include "managers/redstone_manager.h"
#include "numeric_structs.h"
#include "packet_data.h"
#include "world.h"
#include <cstdint>
#include <functional>

namespace Blocks {

static void ToggleTrapdoor(WorldManager& _world, Int3 _pos, PlayerSession* _triggeringSession) {
	BlockMeta meta = _world.GetBlockMeta(_pos);
	_world.SetBlockMeta(_pos, uint8_t(meta ^ 0b100)); // XOR bit 2; flips open/closed
	if (_world.onWorldEvent)
		_world.onWorldEvent(PacketData::WorldEvent::DOOR_TOGGLE, _pos, 0, _triggeringSession);
	return;
}

static void ToggleDoor(WorldManager& _world, Int3 _pos, PlayerSession* _triggeringSession, BlockType _doorType) {
	BlockMeta meta = _world.GetBlockMeta(_pos);
	if (meta & 8) {
		if (_world.GetBlockType({ _pos.x, _pos.y - 1, _pos.z }) != _doorType)
			return;
		blockBehaviors[_doorType].onBlockActivated(_world, { _pos.x, _pos.y - 1, _pos.z }, _triggeringSession);
		return;
	}

	Int3 top = { _pos.x, _pos.y + 1, _pos.z };
	uint8_t newBottomMeta = uint8_t(meta ^ 0b100);

	_world.SetBlockMeta(_pos, newBottomMeta);

	const Block topBlock = _world.GetBlock(top);
	if (topBlock.type == _doorType && (topBlock.meta & 8))
		_world.SetBlockMeta(top, uint8_t(newBottomMeta + 8));

	if (_world.onWorldEvent)
		_world.onWorldEvent(PacketData::WorldEvent::DOOR_TOGGLE, _pos, 0, _triggeringSession);
}

static void BreakDoor(WorldManager& _world, Int3 _pos, BlockType _doorType) {
	BlockMeta meta = _world.GetBlockMeta(_pos);
	if (meta & 8) {
		// Offset post down
		_pos.Offset(Cardinal::Value::Down);
		// We are the top of the door
		if (_world.GetBlockType(_pos) != _doorType) {
			// Below us is not the bottom of a door! This is bad!
			_world.SetBlock(_pos.WithOffset(Cardinal::Value::Up), BLOCK_AIR);
			return;
		}
	}
	// Since we're now guaranteed to be
	// pointing at the bottom of the door,
	// we can continue like this
	Int3 top = _pos.WithOffset(Cardinal::Value::Up);
	const Block topBlock = _world.GetBlock(top);
	if (topBlock.type == _doorType && (topBlock.meta & 8)) {
		_world.SetBlock(top, BLOCK_AIR);
	}
	BreakAndDropBlock(_world, _pos);
}

// Returns the two positions of the door blocks if this is a double door
// #1 is left
// #2 is right (with flipped state)
std::optional<std::pair<Int3, Int3>> DoubleDoorsAt(WorldManager& _world, Int3 _pos, BlockType _type) {
	const Cardinal::Value sourceDoorDirection = GetDirectionFromMeta(_type, _world.GetBlockMeta(_pos));
	// Door directions are a bit weird...
	// Imagine the fat part of a (closed) door is _
	// This means its directions look as follows
	//  F 
	// L_R
	//  B
	// It's based on entering direction, not which way the door faces (ew)...
	const Int3 leftPos  = _pos.WithOffset(Cardinal::ToRight(sourceDoorDirection));
	const Int3 rightPos = _pos.WithOffset(sourceDoorDirection);

	const bool neighborOnLeft = _world.GetBlockType(leftPos) == _type;
	const bool neighborOnRight = _world.GetBlockType(rightPos) == _type;
	if (!neighborOnLeft && !neighborOnRight)
		return std::nullopt;

	const Int3 otherDoorPos = neighborOnLeft ? leftPos : rightPos;
	const Cardinal::Value otherDoorDirection = GetDirectionFromMeta(_type, _world.GetBlockMeta(otherDoorPos));

	// Determine if both doors face the same "closed" direction
	bool doubleDoorDirected = false;

	if (neighborOnRight && (otherDoorDirection == Cardinal::ToLeft(sourceDoorDirection))) {
		doubleDoorDirected = true;
		Logger::Debug << "Left says that right is OK!\n";
	}	
	if (neighborOnLeft && (otherDoorDirection == Cardinal::ToRight(sourceDoorDirection))) {
		doubleDoorDirected = true;
		Logger::Debug << "Right says that left is OK!\n";
	}

	if (neighborOnRight)
		return std::pair(_pos, _pos.WithOffset(Cardinal::ToRight(sourceDoorDirection)));
	if (neighborOnLeft)
		return std::pair(_pos.WithOffset(sourceDoorDirection), _pos);
	return std::nullopt;
}

static void NeighborUpdateDoor(WorldManager& _world, Int3 _pos, BlockType _blockType) {
	const Block door = _world.GetBlock(_pos);
	if (door.type != BLOCK_DOOR_IRON && door.type != BLOCK_DOOR_WOOD)
		return;
	const BlockMeta meta = door.meta;
	const bool fromPower = RedstoneManager::CanProvidePower(_blockType);

	if (meta & 8) {
		// If the bottom half is gone then break
		const Int3 below = _pos.WithOffset(Cardinal::Value::Down);
		if (_world.GetBlockType(below) != door.type) {
			BreakDoor(_world, _pos, door.type);
			return;
		}
		if (fromPower)
			NeighborUpdateDoor(_world, below, _blockType);
		return;
	}

	// If the top half is gone or we don't have support then break
	const Int3 above = _pos.WithOffset(Cardinal::Value::Up);
	if (_world.GetBlockType(above) != door.type || !_world.IsBlockNormalCube(_pos.WithOffset(Cardinal::Value::Down))) {
		BreakDoor(_world, _pos, door.type);
		return;
	}

	if (!fromPower)
		return;
	if (Gamerule::Get<bool>(Gamerule::Id::DoubleDoorFix)) {
		auto doorPositions = DoubleDoorsAt(_world, _pos, door.type);
		if (doorPositions)
			Logger::Debug << "L: " << doorPositions->first << ", R: " << doorPositions->second << "\n";
	}
	const bool isOpen = (meta >> 2) & 1;
	const bool powered = RedstoneManager::IsPositionPowered(_world, _pos) ||
						RedstoneManager::IsPositionPowered(_world, above);
	if (powered != isOpen)
		ToggleDoor(_world, _pos, nullptr, door.type);
}

void RegisterDoorBehaviors() {
	blockBehaviors[BlockType::BLOCK_DOOR_WOOD] = {
		.getSelectionBox = DoorAabb,
		.getRayBounds = DoorAabb,
		.getCollider = DoorCollider,
	};
	blockBehaviors[BlockType::BLOCK_DOOR_IRON] = {
		.getSelectionBox = DoorAabb,
		.getRayBounds = DoorAabb,
		.getCollider = DoorCollider,
	};

	blockBehaviors[BlockType::BLOCK_TRAPDOOR] = {
		.getSelectionBox = TrapdoorAabb,
		.getRayBounds = TrapdoorAabb,
		.getCollider = TrapdoorCollider,
		.onBlockClicked = ToggleTrapdoor,
		.onBlockActivated = [](WorldManager& _world, Int3 _pos, PlayerSession* _triggeringSession) -> bool {
		    ToggleTrapdoor(_world, _pos, _triggeringSession);
		    return false;
		},
		.onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer, Cardinal::Value _face,
		                    BlockType /*_blockId*/, uint8_t /*_meta*/) -> bool {
		    // Doors can only be placed against the sides of blocks
		    if (_face == Cardinal::Value::Up || _face == Cardinal::Value::Down)
			    return false;

		    // Pop off if we aren't supported
		    BlockMeta meta = GetMetaFromDirection(BLOCK_TRAPDOOR, Cardinal::Opposite(_face));
		    auto direction = GetDirectionFromMeta(BLOCK_TRAPDOOR, meta);
		    auto supportPos = _pos.WithOffset(direction);

		    if (!_world.IsBlockNormalCube(supportPos))
			    return false;

		    if (!IsReplaceable(_world, _pos))
			    return false;

		    return GenericPlace(_world, _pos, _placer, _face, BLOCK_TRAPDOOR, meta);
		},
	};

	auto onDoorPlace = [](WorldManager& _world, Int3 _pos, Entity& _placer, Cardinal::Value _face, BlockType _blockType,
	                      uint8_t /*_meta*/) -> bool {
		// Doors can only be placed by clicking the top face of a block
		if (_face != Cardinal::Value::Up)
			return false;

		// _pos is already the target cell
		const Int3 placePos = _pos;
		const Int3 abovePos = placePos.WithOffset(Cardinal::Value::Up);

		// Is this placement valid?
		if (!_world.InBounds(abovePos.y))
			return false;
		if (!_world.IsBlockNormalCube(placePos.WithOffset(Cardinal::Value::Down)))
			return false;
		if (!IsReplaceable(_world, placePos) || !IsReplaceable(_world, abovePos))
			return false;

		auto facing = Cardinal::FromAngle(_placer.rotationYaw);

		const Int3 left = placePos.WithOffset(Cardinal::ToLeft(facing));
		const Int3 leftTop = left.WithOffset(Cardinal::Value::Up);

		const Int3 right = placePos.WithOffset(Cardinal::ToRight(facing));
		const Int3 rightTop = right.WithOffset(Cardinal::Value::Up);

		const int leftSolidBlocks = (_world.IsBlockNormalCube(left) ? 1 : 0) +
		                            (_world.IsBlockNormalCube(leftTop) ? 1 : 0);
		const int rightSolidBlocks = (_world.IsBlockNormalCube(right) ? 1 : 0) +
		                             (_world.IsBlockNormalCube(rightTop) ? 1 : 0);

		const bool leftHasDoor = _world.GetBlockType(left) == _blockType || _world.GetBlockType(leftTop) == _blockType;
		const bool rightHasDoor = _world.GetBlockType(right) == _blockType ||
		                          _world.GetBlockType(rightTop) == _blockType;

		bool hingeOnRight = false;
		if (leftHasDoor && !rightHasDoor) {
			hingeOnRight = true;
		} else if (rightSolidBlocks > leftSolidBlocks) {
			hingeOnRight = true;
		}

		if (hingeOnRight)
			facing = Cardinal::ToLeft(facing);

		BlockMeta meta = GetMetaFromDirection(_blockType, facing);
		if (hingeOnRight)
			meta |= 4;

		// Neighbours only hear of it once it's whole: one of them breaking would take half a door with it
		_world.SetBlock(placePos, _blockType, meta, /*_keepTileEntity=*/false, /*_updateNeighbors=*/false);
		_world.SetBlock(abovePos, _blockType, uint8_t(meta | 8), /*_keepTileEntity=*/false, /*_updateNeighbors=*/false);
		_world.NotifyNeighborsOfUpdate(placePos, _blockType);
		_world.NotifyNeighborsOfUpdate(abovePos, _blockType);

		return true;
	};

	blockBehaviors[BLOCK_DOOR_WOOD].onBlockPlaced = onDoorPlace;
	blockBehaviors[BLOCK_DOOR_IRON].onBlockPlaced = onDoorPlace;

	blockBehaviors[BLOCK_DOOR_WOOD].onBlockActivated = [](WorldManager& _world, Int3 _pos,
	                                                      PlayerSession* _triggeringSession) -> bool {
		ToggleDoor(_world, _pos, _triggeringSession, BLOCK_DOOR_WOOD);
		return false;
	};
	// Does nothing, but nothing can be placed against it either
	blockBehaviors[BLOCK_DOOR_IRON].onBlockActivated = [](WorldManager& /*_world*/, Int3 /*_pos*/,
	                                                      PlayerSession* /*_triggeringSession*/) -> bool { return false; };
	blockBehaviors[BLOCK_DOOR_WOOD].onBlockClicked = [](WorldManager& _world, Int3 _pos,
	                                                    PlayerSession* _triggeringSession) -> void {
		ToggleDoor(_world, _pos, _triggeringSession, BLOCK_DOOR_WOOD);
	};
	blockBehaviors[BLOCK_DOOR_WOOD].onBlockDestroyedByPlayer = [](WorldManager& _world, Int3 _pos,
	                                                              Entity& /*_destroyer*/) {
		BreakDoor(_world, _pos, BLOCK_DOOR_WOOD);
	};
	blockBehaviors[BLOCK_DOOR_IRON].onBlockDestroyedByPlayer = [](WorldManager& _world, Int3 _pos,
	                                                              Entity& /*_destroyer*/) {
		BreakDoor(_world, _pos, BLOCK_DOOR_IRON);
	};
	blockBehaviors[BLOCK_DOOR_IRON].onBlockDestroyedByExplosion = [](WorldManager& _world, Int3 _pos) {
		BreakDoor(_world, _pos, BLOCK_DOOR_IRON);
	};
	blockBehaviors[BLOCK_DOOR_WOOD].onBlockDestroyedByExplosion = [](WorldManager& _world, Int3 _pos) {
		BreakDoor(_world, _pos, BLOCK_DOOR_WOOD);
	};

	blockBehaviors[BLOCK_DOOR_WOOD].onNeighborBlockChange = NeighborUpdateDoor;
	blockBehaviors[BLOCK_DOOR_IRON].onNeighborBlockChange = NeighborUpdateDoor;

	blockBehaviors[BLOCK_TRAPDOOR].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                          BlockType _blockType) -> void {
		// Pop off if we aren't supported
		BlockMeta meta = _world.GetBlockMeta(_pos);
		auto direction = GetDirectionFromMeta(BLOCK_TRAPDOOR, meta);
		auto supportPos = _pos.WithOffset(direction);

		if (!_world.IsBlockNormalCube(supportPos)) {
			BreakAndDropBlock(_world, _pos);
			return;
		}

		// Check to see if the updater is from a redstone component
		if (!RedstoneManager::CanProvidePower(_blockType))
			return;

		// Clear top-most bit
		const bool isOpen = (meta >> 2) & 1;
		const bool powered = RedstoneManager::IsPositionPowered(_world, _pos);
		if (powered != isOpen)
			ToggleTrapdoor(_world, _pos, nullptr);
	};

	blockBehaviors[BLOCK_TRAPDOOR].onBlockClicked = ToggleTrapdoor;
}

}; // namespace Blocks
