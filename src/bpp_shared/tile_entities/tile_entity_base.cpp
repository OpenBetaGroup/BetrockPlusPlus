/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include "nbt/nbt_tag.h"
#include "tile_entity_base.h"
#include "world/world.h"
#include <string>
#include <unordered_map>

void TileEntity::Deserialize(const Tag& /*_tag*/) {
	// no-op
	return;
}

// TODO: Move all these into separate files just like InventoryInteraction
void TileEntity::Tick(WorldManager& /*_world*/) {
	// no-op
	return;
}

constexpr std::string GetTileNbtId(TileType _type) {
	switch (_type) {
	case TileType::CHEST:
		return "Chest";
	case TileType::DISPENSER:
		return "Trap";
	case TileType::FURNACE:
		return "Furnace";
	case TileType::SIGN:
		return "Sign";
	case TileType::SPAWNER:
		return "MobSpawner";
	case TileType::JUKEBOX:
		return "RecordPlayer";
	case TileType::NOTEBLOCK:
		return "Music";
	case TileType::PISTON_MOVING:
		return "Piston";
	}
	// Invalid type, empty string
	return "";
}

Tag TileEntity::Serialize() {
	auto root = Tag(TAG_COMPOUND);
	
	auto& compoundEntries = root.GetCompound();
	compoundEntries["id"] = Tag(GetTileNbtId(type), "id");
	compoundEntries["x"] = Tag(position.x, "x");
	compoundEntries["y"] = Tag(position.y, "y");
	compoundEntries["z"] = Tag(position.z, "z");

	return root;
}
