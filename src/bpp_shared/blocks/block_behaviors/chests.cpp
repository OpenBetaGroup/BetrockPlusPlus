/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "blocks.h"
#include "blocks/block_behaviors.h"
#include "direction.h"
#include "entities/entity.h"
#include "internal.h"
#include "inventory/inventories.h"
#include "numeric_structs.h"
#include "tile_entities/tile_entity_chest.h"
#include "world.h"
#include <cstdint>
#include <memory>
#include <utility>

namespace Blocks {

static bool CanPlaceChest(WorldManager& _world, Int3 _pos) {
	// If any of the block surrounding us are double chests we cannot be placed
	Cardinal::Value directions[4] = { Cardinal::Value::East, Cardinal::Value::West, Cardinal::Value::North,
		                              Cardinal::Value::South };

	auto isDoubleChest = [&](Int3 _npos) -> bool {
		if (_world.GetBlockType(_npos) != BLOCK_CHEST)
			return false;
		for (auto& dir : directions) {
			if (_world.GetBlockType(_npos.WithOffset(dir)) == BLOCK_CHEST)
				return true;
		}
		return false;
	};

	int neighbors = 0;
	for (auto& dir : directions) {
		const Int3 neighbor = _pos.WithOffset(dir);
		if (isDoubleChest(neighbor))
			return false;
		neighbors += _world.GetBlockType(neighbor) == BLOCK_CHEST ? 1 : 0;
	}
	return neighbors < 2; // it can't join two single ones either
}

bool CanOpenChest(WorldManager& _world, Int3 _pos) {
	auto chest = _world.GetTileEntityShared<TileEntityChest>(_pos);
	if (!chest)
		return false;

	// Is there a block above us?
	if (_world.IsBlockNormalCube(_pos.WithOffset(Cardinal::Value::Up)))
		return false;

	// Check if we are a double chest
	BlockType l = _world.GetBlockType({ _pos.x - 1, _pos.y, _pos.z });
	BlockType r = _world.GetBlockType({ _pos.x + 1, _pos.y, _pos.z });
	BlockType f = _world.GetBlockType({ _pos.x, _pos.y, _pos.z - 1 });
	BlockType b = _world.GetBlockType({ _pos.x, _pos.y, _pos.z + 1 });
	bool doubleChest = (l == BLOCK_CHEST || r == BLOCK_CHEST || f == BLOCK_CHEST || b == BLOCK_CHEST);

	if (doubleChest) {
		std::shared_ptr<TileEntityChest> partnerChest = nullptr;
		if (l == BLOCK_CHEST)
			partnerChest = _world.GetTileEntityShared<TileEntityChest>({ _pos.x - 1, _pos.y, _pos.z });
		else if (r == BLOCK_CHEST)
			partnerChest = _world.GetTileEntityShared<TileEntityChest>({ _pos.x + 1, _pos.y, _pos.z });
		else if (f == BLOCK_CHEST)
			partnerChest = _world.GetTileEntityShared<TileEntityChest>({ _pos.x, _pos.y, _pos.z - 1 });
		else
			partnerChest = _world.GetTileEntityShared<TileEntityChest>({ _pos.x, _pos.y, _pos.z + 1 });
		if (!partnerChest)
			return false;

		if (_world.IsBlockNormalCube(partnerChest->position.WithOffset(Cardinal::Value::Up)))
			return false;
	}

	return true;
}

void RegisterChestBehaviors() {
	// Chest
	blockBehaviors[BLOCK_CHEST].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                               Cardinal::Value _face, BlockType _blockType, uint8_t _meta) -> bool {
		const Int3 target = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);
		if (target == Int3{ -1, -1, -1 } || !CanPlaceChest(_world, target))
			return false;
		return GenericPlace(_world, _pos, _placer, _face, _blockType, _meta);
	};

	blockBehaviors[BLOCK_CHEST].onBlockAdded = [](WorldManager& _world, Int3 _pos) -> void {
		auto chest = std::make_shared<TileEntityChest>(_pos);
		_world.CreateTileEntity(std::move(chest));
	};
	blockBehaviors[BLOCK_CHEST].onBlockRemoval = [](WorldManager& _world, Int3 _pos) -> void {
		auto* te = _world.GetTileEntityAs<TileEntityChest>(_pos);
		if (!te)
			return;

		_world.DropInventory(te->inventory, _pos);
	};

	// Chest decay???
	blockBehaviors[BLOCK_CHEST_LOCKED].onTick = [](WorldManager& _world, Int3 _pos, uint8_t /*_meta*/,
	                                         Java::Random& /*_random*/) -> void {
		if (Gamerule::Get<bool>(Gamerule::Id::DecayLockedChests))
			_world.SetBlock(_pos, BLOCK_AIR);
		return;
	};
}

}; // namespace Blocks
