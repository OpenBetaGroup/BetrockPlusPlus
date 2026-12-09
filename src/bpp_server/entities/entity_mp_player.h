/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, jomner <github.com/jomner>
 * Copyright (c) 2026, Tad Walter <spacethaddeus@gmail.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include "base_types.h"
#include "damage_types.h"
#include "entities/entity.h"
#include "entities/entity_player.h"
#include "inventory/item_stack.h"
#include "numeric_structs.h"
#include <cstdint>
#include <string>

struct PlayerSessionMP;
struct EntityMPPlayer : public PlayerEntity {
	PlayerSessionMP* session = nullptr;
	EntityHealth lastNotifiedHealth = health;
	bool movedThisTick : 1 = false;
	int ticksInAir = 0;
	int32_t ticksSinceTeleportSent = 0;
	double accumulatedUpDistance = 0.0;
	double simulatedFallDistance = 0.0;
	Vec3 firstUpPosition = {};
	Vec3 previousVelocity = {};

	EntityMPPlayer() : PlayerEntity() {
		hasPhysics = false;
	}

	EntityMPPlayer(std::string _username) : PlayerEntity(_username) {
		hasPhysics = false;
	}

	~EntityMPPlayer() {
		session = nullptr;
	}
	virtual void Tick() override;
	void Move(Vec3& _velocity) override;
	void Teleport(Vec3 _newpos, Vec2 _newrot = { 0, 0 }) override;
	bool PickupItem(ItemStack& _stack, EntityId _entityId) override;
	void UpdateFallState(float _movedY) override;
	void OnDeath(Entity* _killer, DamageType _type) override;
	bool DropItem(ItemStack _stack) override;
	void HandlePositionChecks();
	void DropInventory() override;
	void OnMountEntity() override;
	void OnDismountEntity() override;
	void UsePortal() override;
	void OnEnterPortal() override;
	ItemStack* GetHeldItem() override;
	virtual SleepFailureReason TrySleep(Int3 _pos) override;
	virtual void WakeUp(bool _confirmSpawn = true) override;
	void NotifyBedMissing() override;
};