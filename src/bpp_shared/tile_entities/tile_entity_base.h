/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include "enums/items.h"
#include "inventory/inventory.h"
#include "inventory/item_stack.h"
#include "items/item_properties.h"
#include "nbt/nbt_tag.h"
#include "numeric_structs.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

enum class TileType : uint8_t {
	CHEST,
	FURNACE,
	DISPENSER,
	SIGN,
	SPAWNER,
	NOTEBLOCK,
	JUKEBOX,
	PISTON_MOVING
};

// I hate doing inheritance but its simple to do for this
struct Chunk;
class WorldManager;
struct TileEntity {
	TileType type;
	Int3 position{ 0, 0, 0 }; // Global coordinates
	bool canTick = false;
	Chunk* chunk =
	    nullptr; // The chunk this tile entity is in; may not be best practice to have this as a raw pointer but it should be fine since the chunk will always exist while the tile entity exists

	TileEntity(TileType _pType, Int3 _pPosition) : type(_pType), position(_pPosition) {};

	virtual void Tick(WorldManager& _world);
	virtual Tag Serialize();
	virtual void Deserialize(const Tag& _tag);
	virtual ~TileEntity() = default;

	void LoadSlots(const Tag& _nbt, auto& _inventory) {
		if (!_nbt.Has("Items"))
			return;
		for (auto& item : _nbt.Get("Items").GetList()) {
			int8_t slot = item.Get("Slot").GetByte();
			int16_t itemId = item.Get("id").GetShort();
			int8_t count = item.Get("Count").GetByte();
			int16_t damage = item.Get("Damage").GetShort();
			if (slot >= 0 && slot < int8_t(_inventory.size())) {
				_inventory[size_t(slot)] = ItemStack{ itemId, count, damage };
			}
		}
	};
};

inline void SerializeInventory(Tag& _root, Inventory& _inventory) {
	auto items = Tag{ .type = TAG_LIST, .name = "Items", .value = int64_t{0}, .listType = TAG_COMPOUND };
	int8_t currentSlot = 0;
	for (auto& stack : _inventory.slots) {
		if (stack.id != Items::Id::INVALID) {
			auto item = Tag{ .type = TAG_COMPOUND, .name = "", .value = int64_t{0} };
			auto count = Tag{ .type = TAG_BYTE, .name = "Count", .value = int8_t(stack.count) };
			auto damage = Tag{ .type = TAG_SHORT, .name = "Damage", .value = int16_t(stack.data) };
			auto id = Tag{ .type = TAG_SHORT, .name = "id", .value = int16_t(stack.id) };
			auto slot = Tag{ .type = TAG_BYTE, .name = "Slot", .value = int8_t(currentSlot) };

			item.compound["Count"] = count;
			item.compound["Damage"] = damage;
			item.compound["id"] = id;
			item.compound["Slot"] = slot;

			items.list.push_back(item);
		}
		currentSlot++;
	}

	_root.compound["Items"] = items;
}