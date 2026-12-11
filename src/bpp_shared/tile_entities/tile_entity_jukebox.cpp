/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "tile_entity_jukebox.h"
#include "tile_entity_base.h"
#include <cstdint>
#include <string>
#include <unordered_map>

void TileEntityJukebox::Deserialize(const Tag& _tag) {
	if (_tag.Has("Record"))
		recordItemId = static_cast<ItemId>(_tag.Get("Record").GetInt());
}

Tag TileEntityJukebox::Serialize() {
	auto root = TileEntity::Serialize();
	root.GetCompound()["Record"] = Tag(static_cast<int32_t>(recordItemId), "Record");
	return root;
}