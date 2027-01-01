/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "blocks.h"
#include "blocks/block_behaviors.h"
#include "blocks/block_properties.h"
#include "blocks/materials.h"
#include "direction.h"
#include "entities/entity.h"
#include "entities/entity_manager.h"
#include "entities/entity_player.h"
#include "entities/entity_tnt.h"
#include "enums/items.h"
#include "helpers/block_volume.h"
#include "helpers/direction_fixer.h"
#include "helpers/java/java_math.h"
#include "internal.h"
#include "inventory/inventories.h"
#include "inventory/item_stack.h"
#include "items/item_properties.h"
#include "java_random.h"
#include "managers/redstone_manager.h"
#include "numeric_structs.h"
#include "tile_entities/tile_entity_furnace.h"
#include "tile_entities/tile_entity_jukebox.h"
#include "tile_entities/tile_entity_mob_spawner.h"
#include "world.h"
#include "player/player_session.h"
#include <array>
#include <cstdint>
#include <memory>
#include <utility>

namespace Blocks {
static void IgniteTnt(WorldManager& _world, Int3 _pos, int _fuse = 80) {
	auto tnt = std::make_shared<TntEntity>(Vec3{ _pos.x + 0.5, _pos.y + 0.5, _pos.z + 0.5 });
	tnt->fuse = _fuse;
	_world.entityManager->AddEntity(tnt);
}

static bool EatCake(WorldManager& _world, Int3 _pos, PlayerSession* _triggeringSession) {
	if (!_triggeringSession || !_triggeringSession->entity)
		return false;
	if (_triggeringSession->entity->health >= _triggeringSession->entity->maxHealth)
		return false;
	BlockMeta meta = _world.GetBlockMeta(_pos);
	if (meta >= 6) {
		_world.SetBlock(_pos, BLOCK_AIR);
		return false;
	}
	_world.SetBlockMeta(_pos, ++meta);
	_triggeringSession->entity->Heal(Items::GetRegenerationAmount(BLOCK_CAKE));
	return false;
}

bool IsWallSignSupported(WorldManager& _world, Int3 _pos, uint8_t _meta) {
	Int3 support = _pos.WithOffset(Cardinal::Opposite(GetDirectionFromMeta(BLOCK_SIGN_WALL, _meta)));
	return _world.GetMaterial(support).isSolid;
};

bool IsStandingSignSupported(WorldManager& _world, Int3 _pos) {
	Int3 support = _pos.WithOffset(Cardinal::Value::Down);
	return (_world.GetMaterial(support).isSolid);
};

void RegisterMiscBehaviors() {
	// Vanilla sponge removal notifies every position in a 5x5x5 region. Like coral!
	blockBehaviors[BLOCK_SPONGE].onBlockRemoval = [](WorldManager& _world, Int3 _pos) {
		ForEachBlockInVolume(_pos, 2, [&](Int3 _blockPos) {
			_world.NotifyNeighborsOfUpdate(_blockPos, _world.GetBlockType(_blockPos));
		});
	};

	blockBehaviors[BlockType::BLOCK_COBWEB] = {
		.getCollider = EmptyCollider,
	};

	blockBehaviors[BlockType::BLOCK_SLAB] = {
		.getSelectionBox = SlabAabb,
		.getRayBounds = SlabAabb,
		.getCollider = SlabCollider,
	};

	blockBehaviors[BlockType::BLOCK_STAIRS_WOOD] = {
		.getCollider = StairCollider,
		// ray/selection stay as defaultAABB
	};
	blockBehaviors[BlockType::BLOCK_STAIRS_COBBLESTONE] = {
		.getCollider = StairCollider,
	};

	blockBehaviors[BlockType::BLOCK_SNOW_LAYER] = {
		.getRayBounds = SnowLayerAabb,
		.getCollider = SnowLayerCollider,
		// getSelectionBox stays defaultAABB
	};

	blockBehaviors[BlockType::BLOCK_LADDER] = {
		.getSelectionBox = LadderAabb,
		.getRayBounds = LadderAabb,
		.getCollider = LadderCollider,
	};

	blockBehaviors[BlockType::BLOCK_FENCE] = {
		.getCollider = FenceCollider,
		// ray/selection stay as defaultAABB (full cube)
	};

	blockBehaviors[BlockType::BLOCK_CAKE] = { .getSelectionBox = CakeAabb,
		                                      .getRayBounds = CakeAabb,
		                                      .getCollider = CakeCollider,
		                                      .onBlockActivated = EatCake };

	blockBehaviors[BLOCK_SOULSAND] = {
		.getCollider = SoulSandCollider,
	};

	// Cake
	blockBehaviors[BlockType::BLOCK_CAKE].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                                         Cardinal::Value _face, BlockType _blockType,
	                                                         uint8_t _meta) -> bool {
		auto place = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);
		if (place == Int3{ -1, -1, -1 })
			return false;
		bool canPlace = CanCakeSurviveAt(_world, place);
		if (canPlace)
			_world.SetBlock(place, BLOCK_CAKE);
		return canPlace;
	};

	// Cobweb
	blockBehaviors[BLOCK_COBWEB].onEntityCollidedWithBlock = [](WorldManager& /*_world*/, Int3 /*_pos*/,
	                                                            Entity& _entity) -> void {
		_entity.inWeb = true;
	};

	// Soulsand
	blockBehaviors[BLOCK_SOULSAND].onEntityCollidedWithBlock = [](WorldManager& /*_world*/, Int3 /*_pos*/,
	                                                              Entity& _entity) -> void {
		_entity.velocity.x *= 0.4;
		_entity.velocity.z *= 0.4;
	};

	// Shared overrides
	auto onFurnaceDispenserPlace = [](WorldManager& _world, Int3 _pos, Entity& _placer, Cardinal::Value _face,
	                                  BlockType _blockType, uint8_t /*_meta*/) -> bool {
		int meta[] = { 2, 5, 3, 4 };
		return GenericPlace(_world, _pos, _placer, _face, _blockType, meta[GetDirectionFromYaw(_placer.rotationYaw, 4)]);
	};

	// Fence
	blockBehaviors[BLOCK_FENCE].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                               Cardinal::Value _face, BlockType _blockType, uint8_t _meta) -> bool {
		const Int3 target = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);
		if (target == Int3{ -1, -1, -1 })
			return false;
		const Int3 below = target.WithOffset(Cardinal::Value::Down);
		if (_world.GetBlockType(below) != BLOCK_FENCE && !_world.GetMaterial(below).isSolid)
			return false;

		return GenericPlace(_world, _pos, _placer, _face, _blockType, _meta);
	};

	// Slabs
	blockBehaviors[BLOCK_SLAB].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                              Cardinal::Value _face, BlockType _blockType, uint8_t _meta) -> bool {
		const Int3 target = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);
		const Int3 below = target.WithOffset(Cardinal::Value::Down);
		if (_world.InBounds(target.y) && target.y < CHUNK_HEIGHT - 1 && _world.GetBlockType(below) == BLOCK_SLAB &&
		    _world.GetBlockMeta(below) == _meta) {
			_world.SetBlock(below, BLOCK_DOUBLE_SLAB, _meta);
			if (!_world.IsAirBlock(target)) // water, or snow
				_world.SetBlock(target, BLOCK_AIR);
			return true;
		}
		return GenericPlace(_world, _pos, _placer, _face, _blockType, _meta);
	};

	// Mob spawner
	blockBehaviors[BLOCK_MOB_SPAWNER].onBlockAdded = [](WorldManager& _world, Int3 _pos) -> void {
		auto spawnerTileEntity = std::make_shared<TileEntityMobSpawner>(_pos);
		_world.CreateTileEntity(std::move(spawnerTileEntity));
	};

	// Snow
	blockBehaviors[BLOCK_SNOW_LAYER].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                                    Cardinal::Value _face, BlockType _blockType,
	                                                    uint8_t _meta) -> bool {
		const Int3 target = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);
		if (target == Int3{ -1, -1, -1 })
			return false;
		const BlockType below = _world.GetBlockType(target.WithOffset(Cardinal::Value::Down));
		if (!blockProperties[below].isOpaqueCube || !blockProperties[below].material.isSolid)
			return false;
		return GenericPlace(_world, _pos, _placer, _face, _blockType, _meta);
	};
	blockBehaviors[BLOCK_SNOW_LAYER].onBlockDestroyedByPlayer = [](WorldManager& _world, Int3 _pos,
	                                                               Entity& /*_destroyer*/) {
		// Snow drops itself when broken with a shovel
		_world.SetBlock(_pos, BLOCK_AIR);
		DropItemAt(_world, _pos, Items::Id::SNOWBALL, /*count=*/1, 0);
		return;
	};
	blockBehaviors[BLOCK_SNOW_LAYER].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                            BlockType /*_blockId*/) -> void {
		const BlockType below = _world.GetBlockType(_pos.WithOffset(Cardinal::Value::Down));
		const bool canStay = (below != BLOCK_AIR) && Blocks::blockProperties[below].isOpaqueCube &&
		                     Blocks::blockProperties[below].material.isSolid;
		if (!canStay)
			_world.SetBlock(_pos, BLOCK_AIR);
	};
	blockBehaviors[BLOCK_SNOW_LAYER].onTick = [](WorldManager& _world, Int3 _pos, uint8_t /*_meta*/,
	                                             Java::Random& /*_random*/) -> void {
		// Melt!
		if (_world.GetBlockLight(_pos) > 11) {
			_world.SetBlock(_pos, BLOCK_AIR);
		}
	};

	// Ice
	blockBehaviors[BLOCK_ICE].onTick = [](WorldManager& _world, Int3 _pos, uint8_t /*_meta*/,
	                                      Java::Random& /*_random*/) -> void {
		// Melt!
		if (_world.GetBlockLight(_pos) > 11 - Blocks::blockProperties[BLOCK_ICE].lightOpacity) {
			_world.SetBlock(_pos, BLOCK_WATER_FLOWING);
		}
	};
	blockBehaviors[BLOCK_ICE].onBlockDestroyedByPlayer = [](WorldManager& _world, Int3 _pos, Entity& _destroyer) {
		// Ice will turn into water if there is something solid under it
		// Or if there is a liquid under it lol
		auto belowMaterial = _world.GetMaterial(_pos.WithOffset(Cardinal::Value::Down));
		if (belowMaterial.isSolid || belowMaterial.isLiquid) {
			_world.SetBlock(_pos, BLOCK_WATER_FLOWING);
			return;
		}
		GenericBreak(_world, _pos, _destroyer);
	};

	// Pumpkin
	auto onPumpkinPlace = [](WorldManager& _world, Int3 _pos, Entity& _placer, Cardinal::Value _face,
	                         BlockType _blockType, uint8_t /*_meta*/) -> bool {
		int meta[] = { 2, 3, 0, 1 };
		const Int3 target = CanPlace(_world, _pos, _placer, _face, _blockType, 0);
		if (target == Int3{ -1, -1, -1 } || !_world.IsBlockNormalCube(target.WithOffset(Cardinal::Value::Down)))
			return false;
		return GenericPlace(_world, _pos, _placer, _face, _blockType, meta[GetDirectionFromYaw(_placer.rotationYaw, 4)]);
	};

	blockBehaviors[BLOCK_PUMPKIN].onBlockPlaced = onPumpkinPlace;
	blockBehaviors[BLOCK_PUMPKIN_LIT].onBlockPlaced = onPumpkinPlace;

	// Furnaces
	blockBehaviors[BLOCK_FURNACE].onBlockPlaced = onFurnaceDispenserPlace;
	blockBehaviors[BLOCK_FURNACE_LIT].onBlockPlaced = onFurnaceDispenserPlace;

	blockBehaviors[BLOCK_FURNACE].onBlockAdded = [](WorldManager& _world, Int3 _pos) -> void {
		if (_world.GetTileEntity(_pos))
			return;
		auto furnaceTileEntity = std::make_shared<TileEntityFurnace>(_pos);
		_world.CreateTileEntity(std::move(furnaceTileEntity));
	};

	auto dropFurnaceInventory = [](WorldManager& _world, Int3 _pos) -> void {
		auto* te = _world.GetTileEntityAs<TileEntityFurnace>(_pos);
		if (!te)
			return;

		_world.DropInventory(te->inventory, _pos);
	};

	blockBehaviors[BLOCK_FURNACE].onBlockRemoval = dropFurnaceInventory;
	blockBehaviors[BLOCK_FURNACE_LIT].onBlockRemoval = dropFurnaceInventory;

	// Dispenser
	blockBehaviors[BLOCK_DISPENSER].onBlockPlaced = onFurnaceDispenserPlace;

	// Jukebox
	blockBehaviors[BLOCK_JUKEBOX].onBlockAdded = [](WorldManager& _world, Int3 _pos) -> void {
		auto jukeboxTileEntity = std::make_shared<TileEntityJukebox>(_pos);
		_world.CreateTileEntity(std::move(jukeboxTileEntity));
	};

	blockBehaviors[BLOCK_JUKEBOX].onBlockRemoval = [](WorldManager& _world, Int3 _pos) -> void {
		auto* te = _world.GetTileEntityAs<TileEntityJukebox>(_pos);
		if (!te || te->recordItemId == Items::Id::INVALID)
			return;

		DropItemAt(_world, _pos, static_cast<Items::Id>(int16_t(te->recordItemId)), /*count=*/1, 0);

		// Tell clients to stop the music
		if (_world.onWorldEvent)
			_world.onWorldEvent(PacketData::WorldEvent::RECORD_PLAY, _pos, 0, nullptr);
	};

	// Stairs
	auto onStairPlace = [](WorldManager& _world, Int3 _pos, Entity& _placer, Cardinal::Value _face,
	                       BlockType _blockType, uint8_t /*_meta*/) -> bool {
		int meta[] = { 2, 1, 3, 0 };
		return GenericPlace(_world, _pos, _placer, _face, _blockType, meta[GetDirectionFromYaw(_placer.rotationYaw, 4)]);
	};

	blockBehaviors[BLOCK_STAIRS_COBBLESTONE].onBlockPlaced = onStairPlace;
	blockBehaviors[BLOCK_STAIRS_WOOD].onBlockPlaced = onStairPlace;

	// Tnt
	// Powered when placed
	blockBehaviors[BLOCK_TNT].onBlockAdded = [](WorldManager& _world, Int3 _pos) -> void {
		if (RedstoneManager::IsPositionPowered(_world, _pos)) {
			_world.SetBlock(_pos, BLOCK_AIR);
			IgniteTnt(_world, _pos);
		}
	};
	// Powered by a neighbor
	blockBehaviors[BLOCK_TNT].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos, BlockType _blockType) -> void {
		if (RedstoneManager::CanProvidePower(_blockType) && RedstoneManager::IsPositionPowered(_world, _pos)) {
			_world.SetBlock(_pos, BLOCK_AIR);
			IgniteTnt(_world, _pos);
		}
	};
	// Chain reactions
	blockBehaviors[BLOCK_TNT].onBlockDestroyedByExplosion = [](WorldManager& _world, Int3 _pos) -> void {
		_world.SetBlock(_pos, BLOCK_AIR);
		IgniteTnt(_world, _pos, _world.rand.NextInt(80 / 4) + 80 / 8);
	};

	// Light when punched and the player is holding flint and steel
	blockBehaviors[BLOCK_TNT].onBlockDestroyedByPlayer = [](WorldManager& _world, Int3 _pos,
	                                                        Entity& _destroyer) -> void {
		auto& player = static_cast<PlayerEntity&>(_destroyer);
		ItemStack* heldItem = player.GetHeldItem();

		if (heldItem && heldItem->id == Items::Id::FLINT_AND_STEEL) {
			_world.SetBlock(_pos, BLOCK_AIR);
			IgniteTnt(_world, _pos);
			return;
		}

		GenericBreak(_world, _pos, _destroyer);
	};

	// Ladder
	blockBehaviors[BLOCK_LADDER].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                        BlockType /*_blockId*/) -> void {
		blockBehaviors[BLOCK_LADDER].onTick(_world, _pos, _world.GetBlockMeta(_pos), _world.rand);
	};
	blockBehaviors[BLOCK_LADDER].onTick = [](WorldManager& _world, Int3 _pos, uint8_t _meta,
	                                         Java::Random& /*_random*/) -> void {
		// Check to make sure we can still exist here
		if (!IsSupported(_world, _pos, GetDirectionFromMeta(BLOCK_LADDER, _meta)))
			BreakAndDropBlock(_world, _pos);
	};
	blockBehaviors[BLOCK_LADDER].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                                Cardinal::Value _face, BlockType _blockType,
	                                                uint8_t /*_meta*/) -> bool {
		Int3 targetPos = _pos;
		const Int3 sourceBlock = _pos.WithOffset(Cardinal::Opposite(_face));
		if (_world.GetBlockType(sourceBlock) == BLOCK_SNOW_LAYER)
			targetPos = sourceBlock;

		static constexpr std::array<Cardinal::Value, 4> CHECK_ORDER = { Cardinal::Value::North, Cardinal::Value::South,
			                                                            Cardinal::Value::West, Cardinal::Value::East };

		if (targetPos == _pos && Cardinal::IsHorizontal(_face) && IsSupported(_world, _pos, _face)) {
			return GenericPlace(_world, _pos, _placer, _face, _blockType, GetMetaFromDirection(BLOCK_LADDER, _face));
		}

		for (Cardinal::Value dir : CHECK_ORDER) {
			if (IsSupported(_world, targetPos, dir)) {
				return GenericPlace(_world, _pos, _placer, _face, _blockType, GetMetaFromDirection(BLOCK_LADDER, dir));
			}
		}
		return false;
	};

	blockBehaviors[BlockType::BLOCK_SIGN_WALL] = {
		.getSelectionBox = WallSignAabb,
		.getRayBounds = WallSignAabb,
		.getCollider = EmptyCollider,
	};
	blockBehaviors[BLOCK_SIGN_WALL].onTick = [](WorldManager& _world, Int3 _pos, uint8_t _meta,
	                                            Java::Random& /*_random*/) -> void {
		if (!IsWallSignSupported(_world, _pos, _meta)) 
			BreakAndDropBlock(_world, _pos);
	};
	blockBehaviors[BLOCK_SIGN_WALL].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                                   Cardinal::Value _face, BlockType _blockType,
	                                                   uint8_t _meta) -> bool {
		if (!IsWallSignSupported(_world, _pos, _meta))
			return false;
		if (CanPlace(_world, _pos, _placer, _face, _blockType, _meta) == Int3{ -1, -1, -1 })
			return false;
		_world.SetBlock(_pos, _blockType, _meta);
		return true;
	};

	blockBehaviors[BLOCK_SIGN_WALL].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                           BlockType /*_blockId*/) -> void {
		blockBehaviors[BLOCK_SIGN_WALL].onTick(_world, _pos, _world.GetBlockMeta(_pos), _world.rand);
	};

	blockBehaviors[BlockType::BLOCK_SIGN_STANDING] = {
		.getSelectionBox = StandingSignAabb,
		.getRayBounds = StandingSignAabb,
		.getCollider = EmptyCollider,
	};
	blockBehaviors[BLOCK_SIGN_STANDING].onTick = [](WorldManager& _world, Int3 _pos, uint8_t /*_meta*/,
	                                                Java::Random& /*_random*/) -> void {
		if (!IsStandingSignSupported(_world, _pos))
			BreakAndDropBlock(_world, _pos);
	};
	blockBehaviors[BLOCK_SIGN_STANDING].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                                       Cardinal::Value _face, BlockType _blockType,
	                                                       uint8_t _meta) -> bool {
		if (!IsStandingSignSupported(_world, _pos))
			return false;
		if (CanPlace(_world, _pos, _placer, _face, _blockType, _meta) == Int3{ -1, -1, -1 })
			return false;
		_world.SetBlock(_pos, _blockType, _meta);
		return true;
	};
	blockBehaviors[BLOCK_SIGN_STANDING].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                               BlockType /*_blockId*/) -> void {
		blockBehaviors[BLOCK_SIGN_STANDING].onTick(_world, _pos, 0, _world.rand);
	};
}
}; // namespace Blocks
