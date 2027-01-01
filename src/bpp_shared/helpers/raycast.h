/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
*/

#pragma once
#include "../direction.h"
#include "aabb.h"
#include "base_structs.h"
#include "blocks.h"
#include "blocks/block_behaviors.h"
#include "blocks/block_properties.h"
#include "blocks/materials.h"
#include "helpers/java/java_math.h"
#include "numeric_structs.h"
#include <cmath>
#include <cstdint>
#include <optional>

class WorldManager;

enum class RayCastMode : uint8_t {
	IGNORE_FLUIDS,
	ACCEPT_SOURCES,
	ACCEPT_ANY
};

struct RayCastResult {
	bool hit = false;
	Block hitBlock = {};
	Int3 blockPosition = {};
	Cardinal::Value face = Cardinal::Value::None;
	Vec3 hitPosition = {};
};

// Name is a bit obvious isn't it?
namespace Raycast {

// Whether the fluid block should be treated as solid for this raycast mode.
inline bool ShouldConsiderFluid(RayCastMode _mode, uint8_t _meta) {
	switch (_mode) {
	case RayCastMode::IGNORE_FLUIDS:
		return false;
	case RayCastMode::ACCEPT_SOURCES:
		return _meta == 0;
	case RayCastMode::ACCEPT_ANY:
	default:
		return true;
	}
}

RayCastResult Raycast(WorldManager& _world, Vec3 _startPos, Vec3 _endPos, RayCastMode _mode,
                      bool _ignoreNonCollidable = false);

} // namespace Raycast