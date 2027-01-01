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
#include "damage_types.h"
#include "direction.h"
#include "entities.h"
#include "entities/entity.h"
#include "entities/entity_player.h"
#include "enums/items.h"
#include "generator/overworld/tree_gen.h"
#include "helpers/block_volume.h"
#include "internal.h"
#include "inventory/item_stack.h"
#include "java_random.h"
#include "numeric_structs.h"
#include "world.h"
#include <cstdint>

namespace Blocks {

void TryGrowTree(WorldManager& _world, Int3 _pos) {
	const Block sapling = _world.GetBlock(_pos);
	if (sapling.type != BLOCK_SAPLING)
		return;

	const BlockMeta meta = sapling.meta;

	// Remove the sapling so it doesn't interfere with the tree
	_world.SetBlock(_pos, BLOCK_AIR);

	// Remove sapling so the tree can grow in its place
	bool successfullyGrew = false;
	switch (TreeType(meta & 0b11)) {
	case TreeType::Oak: // Oak or Large Oak
		if (_world.rand.NextInt(10) == 0)
			successfullyGrew = TreeGenerator::BigTree().Generate(_world, _world.rand, _pos);
		else
			successfullyGrew = TreeGenerator::GenerateTree(_world, _world.rand, _pos);
		break;
	case TreeType::Spruce: // Spruce (lt Taiga)
		successfullyGrew = TreeGenerator::GenerateAltTaiga(_world, _world.rand, _pos);
		break;
	case TreeType::Birch: // Birch
		successfullyGrew = TreeGenerator::GenerateTree(_world, _world.rand, _pos, true);
		break;
	default:
		break;
	}
	// If the tree placement failed, just place the sapling back
	if (!successfullyGrew)
		_world.SetBlock(_pos, BLOCK_SAPLING, meta & 0b11);
}

static void TryTallPlantGrowth(WorldManager& _world, Int3 _pos, uint8_t _meta, BlockType _block) {
	if (_world.GetBlockType(_pos.WithOffset(Cardinal::Value::Up)) != BLOCK_AIR)
		return;

	bool canContinue = true;
	uint8_t height = 1;
	Int3 checkPos = _pos;
	while (canContinue) {
		if (height >= 3)
			return;
		if (_world.GetBlockType(checkPos.Offset(Cardinal::Value::Down)) == _block) {
			height++;
			continue;
		}
		canContinue = false;
	}
	if (_meta >= 15) {
		_world.SetBlock(_pos.WithOffset(Cardinal::Value::Up), _block);

		// So we dont regrow instantly
		// Also updates the new plant block
		_world.SetBlockMeta(_pos, 0);
		return;
	}
	_world.SetBlockMeta(_pos, _meta + 1);
}

static float GetCropGrowthRate(WorldManager& _world, Int3 _pos) {
	float rate = 1.0f;

	// Check each axis to see if there is wheat there
	BlockType north = _world.GetBlockType(_pos.WithOffset(Cardinal::Value::North));
	BlockType south = _world.GetBlockType(_pos.WithOffset(Cardinal::Value::South));
	BlockType west = _world.GetBlockType(_pos.WithOffset(Cardinal::Value::West));
	BlockType east = _world.GetBlockType(_pos.WithOffset(Cardinal::Value::East));
	BlockType nw = _world.GetBlockType(_pos.WithOffset(Cardinal::Value::North).Offset(Cardinal::Value::West));
	BlockType ne = _world.GetBlockType(_pos.WithOffset(Cardinal::Value::North).Offset(Cardinal::Value::East));
	BlockType se = _world.GetBlockType(_pos.WithOffset(Cardinal::Value::South).Offset(Cardinal::Value::East));
	BlockType sw = _world.GetBlockType(_pos.WithOffset(Cardinal::Value::South).Offset(Cardinal::Value::West));

	const bool wheatOnXAxis = (west == BLOCK_CROP_WHEAT || east == BLOCK_CROP_WHEAT);
	const bool wheatOnZAxis = (north == BLOCK_CROP_WHEAT || south == BLOCK_CROP_WHEAT);
	const bool wheatDiagonal = (nw == BLOCK_CROP_WHEAT || ne == BLOCK_CROP_WHEAT || se == BLOCK_CROP_WHEAT ||
	                            sw == BLOCK_CROP_WHEAT);

	// Check the quality of the farmland around us
	// Our own tile counts fully and neighbor tiles count for 1/4
	for (int x = _pos.x - 1; x <= _pos.x + 1; x++) {
		for (int z = _pos.z - 1; z <= _pos.z + 1; z++) {
			const Block below = _world.GetBlock({ x, _pos.y - 1, z });
			float contribution = 0.0f;
			if (below.type == BLOCK_FARMLAND) {
				contribution = 1.0f;
				if (below.meta > 0)
					contribution = 3.0f; // moist farmland scores triple

				if (x != _pos.x || z != _pos.z)
					contribution /= 4.0f; // neighbor tiles count for 1/4
			}
			rate += contribution;
		}
	}

	// If there is wheat on the diagonal or on both axes, the growth rate is halved
	if (wheatDiagonal || (wheatOnXAxis && wheatOnZAxis))
		rate /= 2.0f;

	return rate;
}

static bool SearchForLog(int _sLength, Int3 _pos, Int3 _cameFrom, WorldManager& _world) {
	BlockType thisBlock = _world.GetBlockType(_pos);
	if (thisBlock == BLOCK_LOG)
		return true;
	if (_sLength > 3 || thisBlock != BLOCK_LEAVES)
		return false;

	int d[4] = { -1, 1, 0, 0 };
	for (int i = 0; i < 4; i++) {
		int dx = _pos.x + d[i];
		int dz = _pos.z + d[3 - i];
		Int3 newPos = { dx, _pos.y, dz };
		if (newPos == _cameFrom)
			continue;
		if (SearchForLog(_sLength + 1, newPos, _pos, _world))
			return true;
	}

	for (int i = 0; i < 2; i++) {
		int dy = _pos.y + d[i];
		Int3 newPos = { _pos.x, dy, _pos.z };
		if (newPos == _cameFrom)
			continue;
		if (SearchForLog(_sLength + 1, newPos, _pos, _world))
			return true;
	}

	return false;
}

static void OnMushroomTick(WorldManager& _world, Int3 _pos, uint8_t /*_meta*/, Java::Random& _random) {
	BlockType thisBlock = _world.GetBlockType(_pos);

	if (thisBlock != BLOCK_MUSHROOM_BROWN && thisBlock != BLOCK_MUSHROOM_RED)
		return;

	if (_random.NextInt(100) != 0)
		return;

	int cx = _pos.x + _random.NextInt(3) - 1;
	int cy = _pos.y + _random.NextInt(2) - _random.NextInt(2);
	int cz = _pos.z + _random.NextInt(3) - 1;
	Int3 nPos = { cx, cy, cz };
	if (_world.IsAirBlock(nPos) && CanMushroomSurviveAt(_world, nPos)) {
		// Vanilla quirk!
		_random.NextInt(3);
		_random.NextInt(3);
		_world.SetBlock(nPos, thisBlock);
	}
}

void RegisterPlantBehaviors() {
	// Farmland
	blockBehaviors[BlockType::BLOCK_FARMLAND] = {
		.getSelectionBox = FarmlandAabb,
		.getRayBounds = FarmlandAabb,
		.getCollider = FarmlandCollider,
	};

	// Crops
	blockBehaviors[BlockType::BLOCK_CROP_WHEAT] = {
		.getSelectionBox = CropAabb,
		.getRayBounds = CropAabb,
		.getCollider = EmptyCollider,
	};

	// Sapling
	blockBehaviors[BlockType::BLOCK_SAPLING] = {
		.getSelectionBox = SaplingAabb,
		.getRayBounds = SaplingAabb,
		.getCollider = EmptyCollider,
	};

	// Tall grass
	blockBehaviors[BlockType::BLOCK_TALLGRASS] = {
		.getSelectionBox = TallGrassAabb,
		.getRayBounds = TallGrassAabb,
		.getCollider = EmptyCollider,
	};

	// Mushrooms
	blockBehaviors[BlockType::BLOCK_MUSHROOM_BROWN] = {
		.getSelectionBox = MushroomAabb,
		.getRayBounds = MushroomAabb,
		.getCollider = EmptyCollider,
	};
	blockBehaviors[BlockType::BLOCK_MUSHROOM_RED] = {
		.getSelectionBox = MushroomAabb,
		.getRayBounds = MushroomAabb,
		.getCollider = EmptyCollider,
	};

	// Flowers (rose, dandelion)
	blockBehaviors[BlockType::BLOCK_ROSE] = {
		.getSelectionBox = PlantAabb,
		.getRayBounds = PlantAabb,
		.getCollider = EmptyCollider,
	};
	blockBehaviors[BlockType::BLOCK_DANDELION] = {
		.getSelectionBox = PlantAabb,
		.getRayBounds = PlantAabb,
		.getCollider = EmptyCollider,
	};

	// Dead bush
	blockBehaviors[BlockType::BLOCK_DEADBUSH] = {
		.getSelectionBox = SaplingAabb, // same f=0.4 box as sapling
		.getRayBounds = SaplingAabb,
		.getCollider = EmptyCollider,
	};

	// Sugar cane
	blockBehaviors[BlockType::BLOCK_SUGARCANE] = {
		.getSelectionBox = SugarcaneAabb,
		.getRayBounds = SugarcaneAabb,
		.getCollider = EmptyCollider,
	};

	blockBehaviors[BlockType::BLOCK_CACTUS] = {
		.getSelectionBox = CactusAabb,
		.getRayBounds = CactusAabb,
		.getCollider = CactusCollider,
	};

	// Mushroom growth
	blockBehaviors[BLOCK_MUSHROOM_BROWN].onTick = OnMushroomTick;
	blockBehaviors[BLOCK_MUSHROOM_RED].onTick = OnMushroomTick;

	blockBehaviors[BLOCK_CACTUS].onEntityCollidedWithBlock = [](WorldManager& /*_world*/, Int3 /*_pos*/,
	                                                            Entity& _entity) -> void {
		_entity.AttackEntityFrom(nullptr, 1, DamageType::Cactus);
	};
	blockBehaviors[BLOCK_CROP_WHEAT].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                            BlockType /*_blockId*/) -> void {
		if (!CanCropsSurviveAt(_world, _pos))
			BreakAndDropBlock(_world, _pos);
	};

	blockBehaviors[BLOCK_CROP_WHEAT].onTick = [](WorldManager& _world, Int3 _pos, uint8_t _meta,
	                                             Java::Random& _random) -> void {
		if (_world.GetComboLightValue({ _pos.x, _pos.y + 1, _pos.z }) < 9)
			return;
		if (_meta >= 7)
			return;
		auto rate = GetCropGrowthRate(_world, _pos);
		if (_random.NextInt(int(100.0f / rate)) == 0)
			_world.SetBlockMeta(_pos, _meta + 1);
	};
	blockBehaviors[BLOCK_SUGARCANE].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                           BlockType /*_blockId*/) -> void {
		// Check to see if our placement is still valid
		if (!CanSugarcaneSurviveAt(_world, _pos))
			BreakAndDropBlock(_world, _pos);
	};
	blockBehaviors[BLOCK_SUGARCANE].onTick = [](WorldManager& _world, Int3 _pos, uint8_t _meta,
	                                            Java::Random& /*_random*/) -> void {
		TryTallPlantGrowth(_world, _pos, _meta, BLOCK_SUGARCANE);
	};

	auto onPlantPlace = [](WorldManager& _world, Int3 _pos, Entity& _placer, Cardinal::Value _face,
	                       BlockType _blockType, uint8_t _meta) -> bool {
		auto position = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);
		if (position == Int3{ -1, -1, -1 })
			return false;
		BlockType belowBlock = _world.GetBlockType(position.WithOffset(Cardinal::Value::Down));
		bool canGrowOnBlock = belowBlock == BLOCK_FARMLAND || belowBlock == BLOCK_DIRT || belowBlock == BLOCK_GRASS;
		if (canGrowOnBlock) {
			return GenericPlace(_world, _pos, _placer, _face, _blockType, _meta);
		}
		return false;
	};

	auto onCactusPlace = [](WorldManager& _world, Int3 _pos, Entity& _placer, Cardinal::Value _face,
	                        BlockType _blockType, uint8_t _meta) -> bool {
		auto position = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);
		if (position == Int3{ -1, -1, -1 })
			return false;
		if (CanCactusSurviveAt(_world, position)) {
			return GenericPlace(_world, _pos, _placer, _face, _blockType, _meta);
		}
		return false;
	};

	// Light only matters once it's there. Double slabs don't count, a quirk of the original
	auto onMushroomPlace = [](WorldManager& _world, Int3 _pos, Entity& _placer, Cardinal::Value _face,
	                          BlockType _blockType, uint8_t _meta) -> bool {
		const Int3 position = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);
		if (position == Int3{ -1, -1, -1 })
			return false;
		const BlockType below = _world.GetBlockType(position.WithOffset(Cardinal::Value::Down));
		if (!blockProperties[below].isOpaqueCube || below == BLOCK_DOUBLE_SLAB)
			return false;
		return GenericPlace(_world, _pos, _placer, _face, _blockType, _meta);
	};

	// Dead bush
	blockBehaviors[BLOCK_DEADBUSH].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                                  Cardinal::Value _face, BlockType _blockType,
	                                                  uint8_t _meta) -> bool {
		auto position = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);
		if (position == Int3{ -1, -1, -1 })
			return false;
		if (_world.GetBlockType(position.WithOffset(Cardinal::Value::Down)) == BLOCK_SAND) {
			return GenericPlace(_world, _pos, _placer, _face, _blockType, _meta);
		}
		return false;
	};

	blockBehaviors[BLOCK_DEADBUSH].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                          BlockType /*_blockId*/) -> void {
		// mmm sand
		if (_world.GetBlockType({ _pos.x, _pos.y - 1, _pos.z }) != BLOCK_SAND) {
			BreakAndDropBlock(_world, _pos);
		}
	};

	// Farmland
	blockBehaviors[BLOCK_FARMLAND].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                          BlockType /*_blockId*/) -> void {
		// Revert to dirt if something is solid above us
		if (_world.GetMaterial({ _pos.x, _pos.y + 1, _pos.z }).isSolid) {
			_world.SetBlock(_pos, BLOCK_DIRT, 0);
		}
	};
	blockBehaviors[BLOCK_FARMLAND].onEntityWalking = [](WorldManager& _world, Int3 _pos, Entity& /*_entity*/) -> void {
		// NOTE:
		// The vanilla java client will run its own simulation with its own randomness
		// So these will only line up like 6% of the time lmao. And that is if the step counters
		// stay in sync

		// 25% chance to revert to dirt
		if (_world.rand.NextInt(4) == 0) {
			_world.SetBlock(_pos, BLOCK_DIRT, 0);
		}
	};
	blockBehaviors[BLOCK_FARMLAND].onTick = [](WorldManager& _world, Int3 _pos, uint8_t _meta,
	                                           Java::Random& _random) -> void {
		if (_random.NextInt(5) != 0)
			return;

		// Check if we are hydrated
		auto waterNearby = [](WorldManager& _farmWorld, Int3 _farmPos) -> bool {
			for (int dx = -4; dx <= 4; dx++) {
				for (int dz = -4; dz <= 4; dz++) {
					for (int dy = 0; dy <= 1; dy++) {
						Int3 checkPos = { _farmPos.x + dx, _farmPos.y + dy, _farmPos.z + dz };
						if (_farmWorld.GetMaterial(checkPos) == Material::Water())
							return true;
					}
				}
			}
			return false;
		};

		// There is water so max hydration
		if (waterNearby(_world, _pos) || _world.CanRainHitSpot(_pos + Int3{ 0, 1, 0 })) {
			if (_meta < 7) {
				_world.SetBlockMeta(_pos, 7);
			}
			return;
		}

		// We still have room to dry out
		if (_meta > 0) {
			_world.SetBlockMeta(_pos, _meta - 1);
			return;
		}

		// We are completely dry, check if we have a crop on top of us
		if (_world.GetBlockType({ _pos.x, _pos.y + 1, _pos.z }) != BLOCK_CROP_WHEAT)
			_world.SetBlock(_pos, BLOCK_DIRT, 0);
	};

	// Plants
	blockBehaviors[BLOCK_CACTUS].onBlockPlaced = onCactusPlace;
	blockBehaviors[BLOCK_DANDELION].onBlockPlaced = onPlantPlace;
	blockBehaviors[BLOCK_ROSE].onBlockPlaced = onPlantPlace;
	blockBehaviors[BLOCK_SAPLING].onBlockPlaced = onPlantPlace;
	blockBehaviors[BLOCK_TALLGRASS].onBlockPlaced = onPlantPlace;
	blockBehaviors[BLOCK_MUSHROOM_BROWN].onBlockPlaced = onMushroomPlace;
	blockBehaviors[BLOCK_MUSHROOM_RED].onBlockPlaced = onMushroomPlace;
	blockBehaviors[BLOCK_CROP_WHEAT].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                                    Cardinal::Value _face, BlockType _blockType,
	                                                    uint8_t _meta) -> bool {
		const Int3 position = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);
		return position != Int3{ -1, -1, -1 } && CanCropsSurviveAt(_world, position) &&
		       GenericPlace(_world, _pos, _placer, _face, _blockType, _meta);
	};
	blockBehaviors[BLOCK_SUGARCANE].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                                   Cardinal::Value _face, BlockType _blockType,
	                                                   uint8_t _meta) -> bool {
		const Int3 position = CanPlace(_world, _pos, _placer, _face, _blockType, _meta);
		return position != Int3{ -1, -1, -1 } && CanSugarcaneSurviveAt(_world, position) &&
		       GenericPlace(_world, _pos, _placer, _face, _blockType, _meta);
	};
	blockBehaviors[BLOCK_CACTUS].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                        BlockType /*_blockId*/) -> void {
		if (!CanCactusSurviveAt(_world, _pos))
			BreakAndDropBlock(_world, _pos);
	};
	blockBehaviors[BLOCK_MUSHROOM_BROWN].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                                BlockType /*_blockId*/) -> void {
		if (!CanMushroomSurviveAt(_world, _pos))
			BreakAndDropBlock(_world, _pos);
	};
	blockBehaviors[BLOCK_MUSHROOM_RED].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                              BlockType /*_blockId*/) -> void {
		if (!CanMushroomSurviveAt(_world, _pos))
			BreakAndDropBlock(_world, _pos);
	};
	blockBehaviors[BLOCK_DANDELION].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                           BlockType /*_blockId*/) -> void {
		blockBehaviors[BLOCK_DANDELION].onTick(_world, _pos, _world.GetBlockMeta(_pos), _world.rand);
	};
	blockBehaviors[BLOCK_ROSE].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                      BlockType /*_blockId*/) -> void {
		blockBehaviors[BLOCK_ROSE].onTick(_world, _pos, _world.GetBlockMeta(_pos), _world.rand);
	};
	blockBehaviors[BLOCK_TALLGRASS].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                           BlockType /*_blockId*/) -> void {
		blockBehaviors[BLOCK_TALLGRASS].onTick(_world, _pos, _world.GetBlockMeta(_pos), _world.rand);
	};
	blockBehaviors[BLOCK_SAPLING].onNeighborBlockChange = [](WorldManager& _world, Int3 _pos,
	                                                         BlockType /*_blockId*/) -> void {
		const BlockType base = _world.GetBlockType({ _pos.x, _pos.y - 1, _pos.z });
		if (base != BLOCK_FARMLAND && base != BLOCK_DIRT && base != BLOCK_GRASS)
			BreakAndDropBlock(_world, _pos);
	};
	blockBehaviors[BLOCK_DANDELION].onTick = [](WorldManager& _world, Int3 _pos, uint8_t /*_meta*/,
	                                            Java::Random& /*_random*/) -> void {
		if (!CanGenericPlantSurviveAt(_world, _pos))
			BreakAndDropBlock(_world, _pos);
	};
	blockBehaviors[BLOCK_ROSE].onTick = [](WorldManager& _world, Int3 _pos, uint8_t /*_meta*/,
	                                       Java::Random& /*_random*/) -> void {
		if (!CanGenericPlantSurviveAt(_world, _pos))
			BreakAndDropBlock(_world, _pos);
	};
	blockBehaviors[BLOCK_TALLGRASS].onTick = [](WorldManager& _world, Int3 _pos, uint8_t /*_meta*/,
	                                            Java::Random& /*_random*/) -> void {
		if (!CanGenericPlantSurviveAt(_world, _pos))
			BreakAndDropBlock(_world, _pos);
	};
	blockBehaviors[BLOCK_CACTUS].onTick = [](WorldManager& _world, Int3 _pos, uint8_t _meta,
	                                         Java::Random& /*_random*/) -> void {
		TryTallPlantGrowth(_world, _pos, _meta, BLOCK_CACTUS);
	};

	blockBehaviors[BLOCK_SAPLING].onTick = [](WorldManager& _world, Int3 _pos, uint8_t _meta,
	                                          Java::Random& _random) -> void {
		if (_world.GetComboLightValue({ _pos.x, _pos.y + 1, _pos.z }) < 9)
			return;
		if (_random.NextInt(30) != 0)
			return;

		// Add onto age
		if ((_meta & 0b1100) < 0b1100) {
			_meta += 0b100;
			_world.SetBlockMeta(_pos, _meta);
			return;
		}

		TryGrowTree(_world, _pos);
	};

	// Grass spread / decay
	blockBehaviors[BLOCK_GRASS].onTick = [](WorldManager& _world, Int3 _pos, uint8_t /*_meta*/,
	                                        Java::Random& _random) -> void {
		Int3 aboveBlockPos = { _pos.x, _pos.y + 1, _pos.z };
		uint8_t lightLevel = _world.GetComboLightValue(aboveBlockPos);
		BlockType block = _world.GetBlockType(aboveBlockPos);
		auto opacity = blockProperties[block].lightOpacity;

		if (lightLevel < 4 && opacity > 2) {
			// Decay
			if (_random.NextInt(4) != 0)
				return;
			_world.SetBlock(_pos, BLOCK_DIRT);
		} else if (lightLevel >= 9) {
			// If we have enough light try and spread
			int dx = _pos.x + _random.NextInt(3) - 1;
			int dy = _pos.y + _random.NextInt(5) - 3;
			int dz = _pos.z + _random.NextInt(3) - 1;
			Int3 abovePos = { dx, dy + 1, dz };
			BlockType aboveBlock = _world.GetBlockType(abovePos);
			if (_world.GetBlockType({ dx, dy, dz }) == BLOCK_DIRT && _world.GetComboLightValue(abovePos) >= 4 &&
			    blockProperties[aboveBlock].lightOpacity <= 2) {
				_world.SetBlock({ dx, dy, dz }, BLOCK_GRASS);
			}
		}
	};

	// Leaf decay!
	blockBehaviors[BLOCK_LEAVES].onTick = [](WorldManager& _world, Int3 _pos, uint8_t _meta,
	                                         Java::Random& /*_random*/) -> void {
		// Are we marked to check for despawn?
		if ((_meta & 8) != 0) {
			if (!SearchForLog(0, _pos, _pos, _world)) {
				BreakAndDropBlock(_world, _pos);
				return;
			}
			_world.SetBlockMeta(_pos, _meta & ~8);
		}
	};
	blockBehaviors[BLOCK_LEAVES].onBlockDestroyedByPlayer = [](WorldManager& _world, Int3 _pos, Entity& _destroyer) {
		// Leaves drop themselves instead of their random loot table when broken with shears
		if (_destroyer.type != EntityType::PLAYER)
			return;
		PlayerEntity* pe = static_cast<PlayerEntity*>(&_destroyer);

		ItemStack* heldItem = pe->GetHeldItem();
		if (heldItem && heldItem->id == Items::Id::SHEARS) {
			// Isolate the leaf type
			BlockMeta thisMeta = (_world.GetBlockMeta(_pos) & 3);
			_world.SetBlock(_pos, BLOCK_AIR);
			DropBlockAt(_world, _pos, BLOCK_LEAVES, /*count=*/1, thisMeta);
			return;
		}
		GenericBreak(_world, _pos, _destroyer);
	};
	blockBehaviors[BLOCK_LEAVES].onBlockPlaced = [](WorldManager& _world, Int3 _pos, Entity& _placer,
	                                                Cardinal::Value _face, BlockType _blockType, uint8_t _meta) -> bool {
		return GenericPlace(_world, _pos, _placer, _face, _blockType, /*meta=*/(_meta & 0b11) | 8);
	};
	// Leaves and logs flag leaves to check for removal
	blockBehaviors[BLOCK_LOG].onBlockRemoval = [](WorldManager& _world, Int3 _pos) -> void {
		// Mark a 9x9 area dirty if they are leaves
		ForEachBlockInVolume(_pos, 4, [&](Int3 _blockPos) {
			Block leaves = _world.GetBlock(_blockPos);
			if (leaves.type == BLOCK_LEAVES) {
				BlockMeta meta = leaves.meta;
				if (!(meta & 8))
					_world.SetBlockMeta(_blockPos, meta |= 8);
			}
		});
	};
	blockBehaviors[BLOCK_LEAVES].onBlockRemoval = [](WorldManager& _world, Int3 _pos) -> void {
		// Mark a 3x3 area dirty if they are leaves
		ForEachBlockInVolume(_pos, 1, [&](Int3 _blockPos) {
			Block leaves = _world.GetBlock(_blockPos);
			if (leaves.type == BLOCK_LEAVES) {
				BlockMeta meta = leaves.meta;
				if (!(meta & 8))
					_world.SetBlockMeta(_blockPos, meta |= 8);
			}
		});
	};
}

}; // namespace Blocks
