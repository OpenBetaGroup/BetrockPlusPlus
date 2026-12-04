/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
*/
#pragma once
#include "entities/entity_player.h"
#include "inventory/interactions/crafting.h"
#include "inventory/inventories.h"
#include "runtime.h"

struct PlayerInventoryInteraction : CraftingInventoryInteraction {
	InventoryPlayer* playerInventory;

	PlayerInventoryInteraction(InventoryPlayer* _inv, RecipeManager& _recipes);
	bool CanExist(PlayerEntity& player) override;
	void OnLeftClick(int _slot) override;
	void OnRightClick(int _slot) override;
	void RightClick(int _slot);
	void OnInteractionClosed(PlayerEntity& player) override;

protected:
	void ShiftClickResult() override;
	void ShiftClickOther(int _slot) override;
};