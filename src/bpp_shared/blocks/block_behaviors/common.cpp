/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "blocks.h"
#include "blocks/block_behaviors.h"
#include "blocks/block_properties.h"
#include "blocks/materials.h"
#include "constants.h"
#include "direction.h"
#include "entities/entity.h"
#include "entities/entity_manager.h"
#include "helpers/aabb.h"
#include "internal.h"
#include "numeric_structs.h"
#include "world.h"
#include <cstdint>
#include <vector>

namespace Blocks {

bool IsReplaceable(WorldManager& _world, Int3 _pos) {
	BlockType existing = _world.GetBlockType(_pos);
	return existing == BLOCK_AIR || existing == BLOCK_WATER_FLOWING || existing == BLOCK_WATER_STILL ||
	       existing == BLOCK_LAVA_FLOWING || existing == BLOCK_LAVA_STILL || existing == BLOCK_FIRE ||
	       existing == BLOCK_SNOW_LAYER;
};

bool IsSupported(WorldManager& _world, Int3 _pos, Cardinal::Value _dir) {
	Int3 support = _pos.WithOffset(Cardinal::Opposite(_dir));
	return _world.IsBlockNormalCube(support);
};

void GenericExplode(WorldManager& _world, Int3 _pos) {
	if (Gamerule::Get<bool>(Gamerule::Id::BlockExplosionDropDecay))
		BreakAndDropBlockWithChance(_world, _pos, 0.3f);
	else
		BreakAndDropBlock(_world, _pos);
}

void GenericBreak(WorldManager& _world, Int3 _pos, Entity& /*_destroyer*/) {
	BreakAndDropBlock(_world, _pos);
}

// Returns the position the block could be placed at; (-1, -1, -1) if invalid
Int3 CanPlace(WorldManager& _world, Int3 _pos, Entity& /*_placer*/, Cardinal::Value _face, BlockType _blockType,
              uint8_t _meta) {
	Int3 invalid = { -1, -1, -1 };
	BlockType existing = _world.GetBlockType(_pos);
	Int3 sourceBlock = _pos.WithOffset(Cardinal::Opposite(_face));

	// Check if we can replace snow
	Int3 targetPos = _pos;
	if (_world.GetBlockType(sourceBlock) == BLOCK_SNOW_LAYER) {
		targetPos = sourceBlock;
	} else {
		// Check if this block is replaceable
		// Should match vanilla?
		bool replaceable = existing == BLOCK_AIR || existing == BLOCK_WATER_FLOWING || existing == BLOCK_WATER_STILL ||
		                   existing == BLOCK_LAVA_FLOWING || existing == BLOCK_LAVA_STILL || existing == BLOCK_FIRE ||
		                   existing == BLOCK_SNOW_LAYER;
		if (!replaceable)
			return invalid;
	}

	if (!_world.InBounds(targetPos.y))
		return invalid;

	// Check to see if any entities overlap our block's collider
	if (Blocks::blockProperties[_blockType].isCollidable) {
		const bool whole = _blockType == BLOCK_STAIRS_WOOD || _blockType == BLOCK_STAIRS_COBBLESTONE ||
		                   _blockType == BLOCK_PISTON || _blockType == BLOCK_PISTON_STICKY;
		auto blockCollider = (whole ? DefaultCollider(0) : Blocks::blockBehaviors[_blockType].getCollider(_meta)).Offset(
		    targetPos.x, targetPos.y,
		    targetPos.z); // Block colliders are at the origin so shift to world space
		auto entitiesInBlock = _world.entityManager->GetEntitiesWithinAabb(
		    { double(targetPos.x), double(targetPos.y), double(targetPos.z), double(targetPos.x) + 1.0,
		      double(targetPos.y) + 1.5, // a fence is taller than its cell
		      double(targetPos.z) + 1.0 });
		for (auto& entity : entitiesInBlock) {
			if (blockCollider.Intersects(entity->collider) && entity->preventEntitySpawning) {
				return invalid;
			}
		}
	}

	return targetPos;
}

BlockMeta GetPlacedMeta(BlockType _blockType, int16_t _damage) {
	switch (_blockType) {
	case BLOCK_WOOL:
	case BLOCK_LOG:
	case BLOCK_LEAVES:
	case BLOCK_SLAB:
	case BLOCK_SAPLING:
		return BlockMeta(_damage & 0xF);
	default:
		return 0;
	}
}

bool GenericPlace(WorldManager& _world, Int3 _pos, Entity& _placer, Cardinal::Value _face, BlockType _blockType,
                  uint8_t _meta) {
	Int3 placePos = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);

	if (placePos == Int3{ -1, -1, -1 })
		return false;

	if (Blocks::blockProperties[_blockType].material.isSolid && placePos.y >= CHUNK_HEIGHT - 1)
		return false;

	if (_world.GetBlockType(placePos) == _blockType && _world.GetBlockMeta(placePos) == _meta)
		return false;

	_world.SetBlock(placePos, _blockType, _meta);
	return true;
}

}; // namespace Blocks
