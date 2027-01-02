/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
*/

#pragma once
#include "base_types.h"
#include "events.h"
#include "inventory.h"
#include "item_stack.h"
#include "logger.h"
#include "logstream.h"
#include <cstdint>

enum class InvMap : uint8_t {
	ARMOR,
	INVENTORY,
	HOTBAR,
	CRAFTING_AREA,
	CRAFTING_RESULT,
	INVALID
};

// Network format (The rest of the inventories are self explanatory this is the only one that is semi-convoluted):
// Slots 5 -> 8 are for armor
// Slots 36 -> 44 are the hotbar
// Slots 9 -> 35 are the main inventory
// Slots 1 -> 4 are the crafting grid
// Slot 0 is the crafting result
struct InventoryPlayer : Inventory {
public:
	int activeHotbarSlot = 0;
	EventEmitter<ItemStack*> heldItemUpdate;
	int currentItem = 0;

	InventoryPlayer() : Inventory(45) {
		name = "Inventory";
	}

	void SetHeldItem(ItemStack* _stack) {
		heldItemUpdate.Call(_stack);
	}

	ItemStack* GetCurrentItem() {
		if (currentItem < 0 || currentItem >= 9)
			return nullptr;
		return GetStackInSlot(currentItem);
	}

	ItemStack* GetHeldItem() {
		if (activeHotbarSlot < 0 || activeHotbarSlot >= 9)
			return nullptr;
		return GetStackInSlot(activeHotbarSlot + 36);
	}

	InvMap GetInventoryAreaFromSlot(int _slot) {
		if (_slot == 0)
			return InvMap::CRAFTING_RESULT;
		if (_slot >= 1 && _slot <= 4)
			return InvMap::CRAFTING_AREA;
		if (_slot >= 5 && _slot <= 8)
			return InvMap::ARMOR;
		if (_slot >= 36 && _slot <= 44)
			return InvMap::HOTBAR;
		if (_slot >= 9 && _slot <= 35)
			return InvMap::INVENTORY;
		Logger::Error << "Invalid Inventory area slot! (" << _slot << ")\n";
		return InvMap::INVALID; // Fallback,
	}

	NbtSlotId GetNbtSlotId(NetworkSlotId _slot) {
		// See https://openbeta.group/beta-wiki/general/inventory
		if (_slot >= 9 && _slot <= 35)
			return static_cast<int8_t>(_slot.value);
		if (_slot >= 5 && _slot <= 8)
			return static_cast<int8_t>((5 + (8 - _slot)) + 95);
		if (_slot >= 36 && _slot <= 44)
			return static_cast<int8_t>(_slot - 36);
		return static_cast<int8_t>(-1);
	}

	NetworkSlotId GetNetworkSlotId(NbtSlotId _slot) const override {
		// See https://openbeta.group/beta-wiki/general/inventory
		if (_slot >= 100 && _slot <= 103)
			return 5 + (8 - (_slot - 95));
		if (_slot >= 9 && _slot <= 35)
			return _slot.value;
		if (_slot >= 0 && _slot <= 8)
			return _slot + 36;
		return -1;
	}

	// Tries to "pickup" an item. Returns if anything was picked up
	bool PickupItem(ItemStack& _stack) {
		const ItemAmount countBefore = _stack.count;

		// Top up matching stacks BEFORE using any empty slot
		// 0 = first hotbar slot, 8 = last hotbar slot 
		// 9 = top left inventory slot, 35 = bottom right inventory slot
		for (int i = 0; i < 36 && _stack.count > 0; i++) {
			NetworkSlotId slot = GetNetworkSlotId(i);
			if (CanMergeItemStackInInventory(_stack, false, slot, slot))
				MergeItemStackInInventory(_stack, false, slot, slot);
		}

		for (int i = 0; i < 36 && _stack.count > 0; i++) {
			NetworkSlotId slot = GetNetworkSlotId(i);
			MergeItemStackInInventory(_stack, false, slot, slot);
		}

		return _stack.count != countBefore;
	}
};

struct InventoryChest : Inventory {
	InventoryChest() : Inventory(27) {
		name = "Chest";
	}
};

// Just a wrapper for two chest inventories
struct InventoryLargeChest : Inventory {
	InventoryChest* upper;
	InventoryChest* lower;

	InventoryLargeChest(InventoryChest* _upper, InventoryChest* _lower) : Inventory(0), upper(_upper), lower(_lower) {
		name = "Large Chest";
	}

	int GetSizeInventory() const override {
		return upper->GetSizeInventory() + lower->GetSizeInventory();
	}

	ItemStack* GetStackInSlot(int _slot) override {
		int upperSize = upper->GetSizeInventory();
		if (_slot < upperSize)
			return upper->GetStackInSlot(_slot);
		return lower->GetStackInSlot(_slot - upperSize);
	}

	ItemStack DecreaseStackSize(int _slot, int _count) override {
		int upperSize = upper->GetSizeInventory();
		if (_slot < upperSize)
			return upper->DecreaseStackSize(_slot, _count);
		return lower->DecreaseStackSize(_slot - upperSize, _count);
	}

	void SetInventorySlotContents(int _slot, ItemStack* _stack) override {
		int upperSize = upper->GetSizeInventory();
		if (_slot < upperSize)
			upper->SetInventorySlotContents(_slot, _stack);
		else
			lower->SetInventorySlotContents(_slot - upperSize, _stack);
	}

	void OnInventoryChanged() override {
		upper->OnInventoryChanged();
		lower->OnInventoryChanged();
	}
};

struct InventoryCraftingTable : Inventory {
	InventoryCraftingTable() : Inventory(10) {
		name = "Crafting";
	}
};

struct InventoryDispenser : Inventory {
	InventoryDispenser() : Inventory(9) {
		name = "Trap";
	}
};

// TODO: Maybe make an enum for this?
// Slots: 0 = input, 1 = fuel, 2 = output.
struct InventoryFurnace : Inventory {
	InventoryFurnace() : Inventory(3) {
		name = "Furnace";
	}
};