/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

// WorldManager: collision boxes and fluid/material queries against AABBs.

#include "world.h"
#include "blocks/block_behaviors.h"
#include "tile_entities/tile_entity_piston.h"
#include <algorithm>
#include <cmath>

namespace {

// Integer block bounds covered by an AABB, max exclusive
struct BlockBounds {
	int minX, maxX, minY, maxY, minZ, maxZ;

	explicit BlockBounds(const AABB& _box)
	    : minX(MathHelper::FloorDouble(_box.minX)), maxX(MathHelper::FloorDouble(_box.maxX + 1.0)),
	      minY(MathHelper::FloorDouble(_box.minY)), maxY(MathHelper::FloorDouble(_box.maxY + 1.0)),
	      minZ(MathHelper::FloorDouble(_box.minZ)), maxZ(MathHelper::FloorDouble(_box.maxZ + 1.0)) {}
};

// Calls _pred(chunk, localPos) for every block inside _box that lies in a valid chunk, stopping at the first
// that returns true. Unloaded chunks are skipped (treated as air).
template <typename Pred>
bool AnyBlockInAabb(WorldManager& _world, const AABB& _box, Pred&& _pred) {
	const BlockBounds b(_box);
	for (int x = b.minX; x < b.maxX; x++) {
		for (int z = b.minZ; z < b.maxZ; z++) {
			Chunk* chunk = _world.GetChunkRaw({ x >> 4, z >> 4 });
			if (!WorldManager::IsChunkValid(chunk))
				continue;
			for (int y = b.minY; y < b.maxY; y++) {
				if (_pred(*chunk, UInt8_3{ uint8_t(x & 15), uint8_t(y), uint8_t(z & 15) }))
					return true;
			}
		}
	}
	return false;
}

} // namespace

bool WorldManager::IsLiquidInAabb(const AABB& _collider) {
	return AnyBlockInAabb(*this, _collider, [](const Chunk& _chunk, UInt8_3 _local) {
		return Blocks::blockProperties[_chunk.GetBlockType(_local)].material.isLiquid;
	});
}

bool WorldManager::IsMaterialInAabb(const AABB& _collider, const Material& _material) {
	return AnyBlockInAabb(*this, _collider, [&](const Chunk& _chunk, UInt8_3 _local) {
		return Blocks::blockProperties[_chunk.GetBlockType(_local)].material == _material;
	});
}

bool WorldManager::IsAabbInFluidLevel(const AABB& _collider, const Material& _material) {
	return AnyBlockInAabb(*this, _collider, [&](const Chunk& _chunk, UInt8_3 _local) {
		if (!(Blocks::blockProperties[_chunk.GetBlockType(_local)].material == _material))
			return false;
		// Fluid levels 0-7 sit below the top of the block; 8+ (falling) is full height
		BlockMeta meta = _chunk.GetBlockMeta(_local);
		double surface = double(_local.y + 1);
		if (meta < 8)
			surface -= double(meta) / 8.0;
		return surface >= _collider.minY;
	});
}

bool WorldManager::HandleFluidAcceleration(const AABB& _collider, const Material& _material, Entity& _entity) {
	// Handles the fluid push physics, only counts fluids of the same material
	// Returns whether the entity is in the material
	// This is almost entirely used for water
	const BlockBounds b(_collider);
	if (!AABBinValidChunks({ double(b.minX), double(b.minY), double(b.minZ), double(b.maxX), double(b.maxY),
	                         double(b.maxZ) }))
		return false;

	bool inMaterial = false;
	Vec3 pushVector = { 0, 0, 0 };

	for (int x = b.minX; x < b.maxX; x++)
		for (int y = b.minY; y < b.maxY; y++)
			for (int z = b.minZ; z < b.maxZ; z++) {
				BlockType blockType = GetBlockType({ x, y, z });
				if (!(Blocks::blockProperties[blockType].material == _material))
					continue;
				double fluidHeight = double(float(y + 1) - Blocks::GetFluidPercentAir(GetBlockMeta({ x, y, z })));
				if (double(b.maxY) < fluidHeight)
					continue;
				// We are definitely in this material; add how it contributes to our flow vector
				inMaterial = true;
				if (auto velocityFunction = Blocks::blockBehaviors[blockType].velocityToAddToEntity)
					velocityFunction(*this, { x, y, z }, pushVector);
			}

	// Normalize and apply the vector
	auto magnitude = std::sqrt(pushVector.x * pushVector.x + pushVector.y * pushVector.y + pushVector.z * pushVector.z);
	if (magnitude > 0.0) {
		pushVector.x /= magnitude;
		pushVector.y /= magnitude;
		pushVector.z /= magnitude;

		double pushForce = 0.014;
		_entity.velocity += pushVector * pushForce;
	}

	return inMaterial;
}

std::vector<AABB> WorldManager::GetCollidingBoundingBoxes(const AABB& _area, Entity* _mover) {
	std::vector<AABB> collidingBoxes;

	int minX = Java::DoubleToInt32(std::floor(_area.minX));
	int maxX = Java::DoubleToInt32(std::floor(_area.maxX + 1.0));
	int minY = Java::DoubleToInt32(std::floor(_area.minY));
	int maxY = Java::DoubleToInt32(std::floor(_area.maxY + 1.0));
	int minZ = Java::DoubleToInt32(std::floor(_area.minZ));
	int maxZ = Java::DoubleToInt32(std::floor(_area.maxZ + 1.0));

	int startY = std::max<int>(0, minY - 1);
	int endY = std::min<int>(CHUNK_HEIGHT - 1, maxY);

	for (int x = minX; x < maxX; x++) {
		for (int z = minZ; z < maxZ; z++) {
			// Get the chunk once for this X/Z column; unloaded chunks are treated as air
			Chunk* chunk = GetChunkRaw({ x >> 4, z >> 4 });
			if (!IsChunkValid(chunk))
				continue;

			uint8_t localX = uint8_t(x & 15);
			uint8_t localZ = uint8_t(z & 15);

			for (int y = startY; y <= endY; ++y) {
				BlockType blockType = chunk->GetBlockType({ localX, uint8_t(y), localZ });
				if (blockType == BlockType::BLOCK_AIR || !Blocks::blockProperties[blockType].isCollidable)
					continue;
				BlockMeta blockMeta = chunk->GetBlockMeta({ localX, uint8_t(y), localZ });
				if (blockType == BLOCK_PISTON_MOVING) {
					// Moving pistons use a full block collider instead of the multi segment collider
					auto* te = GetTileEntityAs<TileEntityPistonMoving>({ x, y, z });
					if (!te)
						continue;
					float p = te->lastProgress;
					if (te->extending)
						p = 1.0f - p;
					if (auto box = te->GetCollider(p).GetBounds(); box && box->Intersects(_area))
						collidingBoxes.push_back(*box);
					continue;
				}
				CollisionShape worldCollider = Blocks::blockBehaviors[blockType].getCollider(blockMeta).Offset(x, y, z);
				for (auto& box : worldCollider.boxes)
					if (box.Intersects(_area))
						collidingBoxes.push_back(box);
			}
		}
	}

	// Do we have the mover flag set?
	bool needsFullEntityScan = _mover ? _mover->GetMoverCollisionOverride(*_mover).has_value() : false;

	// Collect entities in this area, excluding the mover itself
	AABB entitySearchArea = { double(minX), double(minY), double(minZ), double(maxX), double(maxY), double(maxZ) };
	std::vector<Entity*> entitiesInArea =
	    needsFullEntityScan
	        ? entityManager->GetEntitiesWithinAabbExcluding(entitySearchArea, _mover->id)
	        : entityManager->GetCollidablesWithinAabb(entitySearchArea, _mover ? _mover->id : EntityId(-1));

	for (auto& entity : entitiesInArea) {
		if (entity->actsAsWorldCollider && entity->collider.Intersects(_area))
			collidingBoxes.push_back(entity->collider.Expand(-0.1, -0.1, -0.1));

		if (needsFullEntityScan) {
			auto moverOverrideBox = _mover->GetMoverCollisionOverride(*entity);
			if (moverOverrideBox && moverOverrideBox->Intersects(_area))
				collidingBoxes.push_back(*moverOverrideBox);
		}
	}

	return collidingBoxes;
}

bool WorldManager::IsAABBClear(AABB& _collider) {
	for (auto& entity : entityManager->GetEntitiesWithinAabb(_collider)) {
		if (!entity->isDead && entity->preventEntitySpawning)
			return false;
	}
	return true;
}
