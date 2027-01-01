/*
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
*/

#include "../command.h"
#include "../command_manager.h"
#include "../command_registry.h"
#include "entities/entity_boat.h"
#include "entities/entity_chicken.h"
#include "entities/entity_cow.h"
#include "entities/entity_creeper.h"
#include "entities/entity_fireball.h"
#include "entities/entity_ghast.h"
#include "entities/entity_minecart.h"
#include "entities/entity_painting.h"
#include "entities/entity_pig.h"
#include "entities/entity_sheep.h"
#include "entities/entity_skeleton.h"
#include "entities/entity_slime.h"
#include "entities/entity_spider.h"
#include "entities/entity_squid.h"
#include "entities/entity_wolf.h"
#include "entities/entity_zombie.h"
#include "entities/entity_zombie_pig.h"
#include "nbt/nbt_textifier.h"
#include "networking/packets.h"
#include <exception>

#include <memory>
#include <utility>

namespace {

std::shared_ptr<Entity> GetEntityShared(EntityType _type) {
	switch (_type) {
	case EntityType::CREEPER:
		return std::make_shared<CreeperEntity>();
	case EntityType::ZOMBIE:
		return std::make_shared<ZombieEntity>();
	case EntityType::ZOMBIE_PIGMAN:
		return std::make_shared<ZombiePigEntity>();
	case EntityType::SKELETON:
		return std::make_shared<SkeletonEntity>();
	case EntityType::SPIDER:
		return std::make_shared<SpiderEntity>();
	case EntityType::SHEEP:
		return std::make_shared<SheepEntity>();
	case EntityType::COW:
		return std::make_shared<CowEntity>();
	case EntityType::PIG:
		return std::make_shared<PigEntity>();
	case EntityType::CHICKEN:
		return std::make_shared<ChickenEntity>();
	case EntityType::SQUID:
		return std::make_shared<SquidEntity>();
	case EntityType::BOAT:
		return std::make_shared<BoatEntity>();
	case EntityType::MINECART:
		return std::make_shared<MinecartEntity>();
	case EntityType::SLIME:
		return std::make_shared<SlimeEntity>();
	case EntityType::WOLF:
		return std::make_shared<WolfEntity>();
	case EntityType::FIREBALL:
		return std::make_shared<FireballEntity>();
	case EntityType::GHAST:
		return std::make_shared<GhastEntity>();
	default:
		return nullptr;
	}
}

std::optional<Tag> ParseSummonNbt(const strategos::CmdNode& _cmd) {
	auto nbtText = _cmd.get_arg<std::string>("nbt");
	if (!nbtText)
		return std::nullopt;

	try {
		TextNBTifier parser;
		auto nbt = parser.Parse(*nbtText);

		if (nbt.GetType() != TAG_COMPOUND)
			throw std::runtime_error("NBT root must be a compound");

		return nbt;
	} catch (const std::exception& exception) {
		throw std::runtime_error(std::string("Invalid entity NBT: ") + exception.what());
	}
}

void SummonEntity(const strategos::CmdNode& _cmd, void* _userData) {
	auto& ctx = CmdCtx(_userData);
	auto entityType = _cmd.get_arg<std::string>("entityType");
	if (!entityType) {
		SendErrorFeedback(ctx, ERROR_REASON_PARAMETERS);
		return;
	}
	if (!ctx.executionEntity) {
		SendErrorFeedback(ctx, ERROR_PLAYER_REQUIRED);
		return;
	}

	Vec3 spawnPos = ctx.executionEntity->position;
	spawnPos.y += 1.0; // Spawn above the executor, who is one of my favorite pokemon.

	auto eTypeEnum = GetEntityTypeFromString(*entityType);
	if (eTypeEnum == EntityType::NONE) {
		SendErrorFeedback(ctx, "Unknown entity: " + *entityType);
		return;
	}
	auto entity = GetEntityShared(eTypeEnum);
	if (!entity) {
		SendErrorFeedback(ctx, "Failed to create entity: " + *entityType);
		return;
	}

	try {
		if (auto nbt = ParseSummonNbt(_cmd))
			entity->LoadFromNbt(*nbt);
	} catch (const std::exception& exception) {
		SendErrorFeedback(ctx, exception.what());
		return;
	}

	entity->Teleport(spawnPos);

	ctx.world->entityManager->AddEntity(entity);

	SendFeedback(ctx, std::format("§eSpawned entity at {}!", spawnPos.Str()));
}

void SummonEntityAtPos(const strategos::CmdNode& _cmd, void* _userData) {
	auto& ctx = CmdCtx(_userData);
	auto entityType = _cmd.get_arg<std::string>("entityType");
	auto pos = _cmd.get_arg<strategos::Vec3>("pos");
	if (!entityType || !pos) {
		SendErrorFeedback(ctx, ERROR_REASON_PARAMETERS);
		return;
	}

	auto position = ResolveCmdPos(ctx, *pos);
	if (!position) {
		SendErrorFeedback(ctx, position.error());
		return;
	}
	Vec3 ePos = *position;
	auto eTypeEnum = GetEntityTypeFromString(*entityType);
	if (eTypeEnum == EntityType::NONE) {
		SendErrorFeedback(ctx, "Unknown entity: " + *entityType);
		return;
	}
	auto entity = GetEntityShared(eTypeEnum);
	if (!entity) {
		SendErrorFeedback(ctx, "Failed to create entity: " + *entityType);
		return;
	}

	try {
		if (auto nbt = ParseSummonNbt(_cmd))
			entity->LoadFromNbt(*nbt);
	} catch (const std::exception& exception) {
		SendErrorFeedback(ctx, exception.what());
		return;
	}

	entity->Teleport(ePos);

	ctx.world->entityManager->AddEntity(entity);

	SendFeedback(ctx, std::format("§eSpawned entity at {}!", ePos.Str()));
}

} // namespace

void RegisterSummon(strategos::BrigadierContext& _dispatcher) {
	_dispatcher.add_command(
	    strategos::Node::literal("summon")
	        .describe("Summons a smart entity")
	        .op()
	        .then(strategos::Node::string("entityType")
	                  .executes(SummonEntity)
	                  .then(strategos::Node::greedy_string("nbt").executes(SummonEntity))
	                  .then(strategos::Node::vec3("pos")
	                            .executes(SummonEntityAtPos)
	                            .then(strategos::Node::greedy_string("nbt").executes(SummonEntityAtPos)))));
}