/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#pragma once
#include "blocks/block_behaviors.h"
#include "direction.h"
#include "helpers/java/java_math.h"
#include "numeric_structs.h"

class WorldManager;

namespace Blocks {

inline int GetDirectionFromYaw(float _yaw, int _directionCount) {
	return MathHelper::FloorDouble((_yaw * _directionCount / 360.0f) + 0.5f) & 3;
}

void RegisterFluidBehaviors();
void RegisterRailBehaviors();
void RegisterRedstoneBehaviors();
void RegisterPlantBehaviors();
void RegisterDoorBehaviors();
void RegisterBedBehaviors();
void RegisterChestBehaviors();
void RegisterFallingBlockBehaviors();
void RegisterMiscBehaviors();
void RegisterFireBehaviors();
void RegisterBlockDrops();
void RegisterPistonBehaviors();
void RegisterPortalBehaviors();

// Defined in common.cpp
bool IsReplaceable(WorldManager& _world, Int3 _pos);
bool IsSupported(WorldManager& _world, Int3 _pos, Cardinal::Value _dir);

// Defined in plants.cpp
void TryGrowTree(WorldManager& _world, Int3 _pos);

// Defined in portal.cpp
void TryCreatePortal(WorldManager& _world, Int3 _pos);

// Defined in fire.cpp
bool CanBlockCatchFire(WorldManager& _world, Int3 _pos);
bool CanNeighborBurn(WorldManager& _world, Int3 _pos);
bool CanFireStay(WorldManager& _world, Int3 _pos);
}; // namespace Blocks
