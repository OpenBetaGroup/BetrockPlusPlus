/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 */
#include "entity_item.h"
#include "blocks.h"
#include "blocks/block_properties.h"
#include "blocks/materials.h"
#include "entity.h"
#include "entity_manager.h"
#include "entity_player.h"
#include "helpers/java/java_math.h"
#include "world/world.h"
#include <algorithm>
#include <memory>
#include <string>
#include <unordered_map>

void ItemEntity::LoadFromNbt(Tag& _nbt) {
	Entity::LoadFromNbt(_nbt);

	// Load item specific stuff
	auto& compound = _nbt.GetCompound();
	this->health = compound["Health"].GetShort();
	this->ticksExisted = compound["Age"].GetShort();

	// Load our item
	const auto& itemCompound = compound["Item"].GetCompound();
	this->itemStack = { itemCompound.at("id").GetShort(), itemCompound.at("Count").GetByte(),
		                itemCompound.at("Damage").GetShort() };
}

std::optional<Tag> ItemEntity::SerializeToNbt() {
	auto tag = Entity::SerializeToNbt();
	if (!tag)
		return std::nullopt;

	// Construct the item nbt
	Tag itemTag(TAG_COMPOUND, "Item");
	auto& itemCompound = itemTag.GetCompound();
	itemCompound["id"] = Tag(this->itemStack.id, "id");
	itemCompound["Count"] = Tag(this->itemStack.count, "Count");
	itemCompound["Damage"] = Tag(this->itemStack.data, "Damage");

	// Add our additions to the base tag
	auto& tagCompound = tag->GetCompound();
	tagCompound["Health"] = Tag(int16_t(this->health), "Health");
	tagCompound["Age"] = Tag(int16_t(this->ticksExisted), "Age");
	tagCompound["Item"] = itemTag;

	return tag;
}

void ItemEntity::OnCollideWithPlayer(PlayerEntity& _entity) {
	if (pickupCooldown)
		return;
	auto beforeCount = itemStack.count;
	_entity.PickupItem(this->itemStack, this->id);
	if (beforeCount == itemStack.count)
		return;

	if (this->itemStack.count > 0) {
		// Spawn a new partial item
		std::shared_ptr<ItemEntity> item = std::make_shared<ItemEntity>(this->position);
		item->itemStack = this->itemStack;
		item->pickupCooldown = this->pickupCooldown;
		item->health = this->health;
		item->velocity = this->velocity;
		item->ticksExisted = this->ticksExisted;
		this->world->entityManager.AddEntity(item);
	}
	itemStack = {};
	this->isDead = true;
}

void ItemEntity::UpdateFallState(float /*_movedY*/) {
	fallDistance = 0;
}

void ItemEntity::Tick() {
	// Item entities have differing physics
	Entity::Tick();
	pickupCooldown--;
	pickupCooldown = std::max(int8_t(0), pickupCooldown);

	velocity.y -= 0.04;

	if (world->GetMaterial({ MathHelper::FloorDouble(position.x), MathHelper::FloorDouble(position.y),
	                         MathHelper::FloorDouble(position.z) }) == Material::Lava()) {
		velocity.y = 0.2;
		velocity.x = double((rand.NextFloat() - rand.NextFloat()) * 0.2F);
		velocity.z = double((rand.NextFloat() - rand.NextFloat()) * 0.2F);
	}

	PushOutOfBlocks({ position.x, (collider.minY + collider.maxY) / 2.0, position.z });
	Move(this->velocity);

	float horizontalDrag = 0.98f;
	if (onGround) {
		horizontalDrag = 0.58800006f;

		// Look up the block below us
		int bx = MathHelper::FloorDouble(position.x);
		int by = MathHelper::FloorDouble(collider.minY) - 1;
		int bz = MathHelper::FloorDouble(position.z);
		auto blockId = world->GetBlockId({ bx, by, bz });
		belowBlock = Blocks::blockProperties[blockId];

		if (blockId > BLOCK_AIR)
			horizontalDrag = belowBlock.slipperiness * 0.98f;
	}

	velocity.x *= double(horizontalDrag);
	velocity.y *= 0.9800000190734863;
	velocity.z *= double(horizontalDrag);

	// Bounce when we land
	if (onGround)
		velocity.y *= -0.5;

	if (ticksExisted >= 6000)
		isDead = true;
}