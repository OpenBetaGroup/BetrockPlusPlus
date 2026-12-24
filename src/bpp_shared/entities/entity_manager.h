/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include "base_types.h"
#include "blocks/block_properties.h"
#include "entities.h"
#include "entity.h"
#include "helpers/aabb.h"
#include "helpers/java/java_math.h"
#include "nbt/nbt_tag.h"
#include "numeric_structs.h"
#include "tick_profiler.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct EntityBucket {
	// 16 blocks tall
	std::vector<Entity*> entities;
	std::vector<Entity*> worldCollidableEntities;
};

struct EntityContainer {
	Int2 bucketPos = { 0, 0 };
	std::array<EntityBucket, 10>
	    buckets; // 0 = lowest bucket (below the world), 1 = Y lvl 0; 8 = y lvl 127, 9 = above the world
};

// For ticking all entities and keeping track of them in the world
struct PlayerEntity;
struct EntityManager {
	EntityId* nextEntityId = nullptr;              // Vanilla seems to reserve 0 and 1
	std::vector<std::shared_ptr<Entity>> entities;
	std::unordered_map<EntityId, std::shared_ptr<Entity>> entitiesById;
	std::vector<std::weak_ptr<Entity>> players;
	std::unordered_map<Int2, EntityContainer> entityContainers;
	WorldManager* world = nullptr; // we need to bind a pointer to this later

	// Callbacks that we can link into
	std::function<void(std::shared_ptr<Entity>)> onEntitySpawn;
	std::function<void(std::shared_ptr<Entity>)> onEntityDespawn;

	// For quick collider lookups
	std::vector<Entity*> GetCollidablesWithinAabb(const AABB& _box, EntityId _excludedId = -1);

	std::vector<Entity*> GetEntitiesWithinAabbExcluding(const AABB& _box, const EntityId _entityId);
	std::vector<Entity*> GetEntitiesWithinAabb(const AABB& _box);
	std::vector<Entity*> GetEntitiesWithinAabbOfType(const AABB& _box, EntityType& _type);
	std::vector<Entity*> GetEntitiesWithinAabbExcludingTypes(const AABB& _box,
	                                                         const std::vector<EntityType>& _excludedTypes);
	std::vector<Tag> CollectEntitiesForSave(Int2 _cpos, bool _clearCollectedEntities = false);
	std::optional<std::string> GetEntityNbtId(EntityType _type);
	void Tick(TickProfiler* _profiler = nullptr);
	void AddEntity(std::shared_ptr<Entity> _entity, EntityId _forceEntityId = -1);
	void RemoveEntity(EntityId _id);
	void CreateEntityFromNbt(Tag& _nbt);
	void UpdateEntityBucket(Entity* _entity);

private:
	struct PlayerPos {
		Vec3 position;
		std::weak_ptr<Entity> entity;
	};
	std::vector<PlayerPos> playerPositions;
	void DetachEntity(const std::shared_ptr<Entity>& _entity);
	void RemoveDeadEntities();
	void TickEntityAndPassenger(const std::shared_ptr<Entity>& _entity, TickProfiler* _profiler);
	void RefreshPlayerPositions() {
		playerPositions.clear();
		for (const auto& weak : players)
			if (auto player = weak.lock())
				playerPositions.push_back({ player->position, weak });
	}
	constexpr bool IsMonster(const EntityType _type) {
		switch (_type) {
		case EntityType::CREEPER:
		case EntityType::ZOMBIE:
		case EntityType::SKELETON:
		case EntityType::SPIDER:
		case EntityType::GIANT_ZOMBIE:
		case EntityType::SLIME:
		case EntityType::GHAST:
		case EntityType::ZOMBIE_PIGMAN:
			return true;
		default:
			return false;
		}
	}
	constexpr bool IsAnimal(const EntityType _type) {
		switch (_type) {
		case EntityType::PIG:
		case EntityType::SHEEP:
		case EntityType::COW:
		case EntityType::CHICKEN:
			return true;
		default:
			return false;
		}
	}

public:
	static Int3 ComputeBucketPos(Vec3 _position) {
		Int3 bucketPos = { MathHelper::FloorDouble(_position.x / 16.0), MathHelper::FloorDouble(_position.z / 16.0),
			               MathHelper::FloorDouble(_position.y / 16.0) };

		// Entity collisions below and above the world are just gonna be inefficient
		bucketPos.z = std::clamp<int32_t>(bucketPos.z, 0, 9);
		return bucketPos;
	}

	static bool IsContainerEmpty(const EntityContainer& _container) {
		for (const auto& bucket : _container.buckets) {
			if (!bucket.entities.empty())
				return false;
		}
		return true;
	}

	bool ChunkHasEntities(Int2 _cpos) const {
		auto it = entityContainers.find(_cpos);
		if (it == entityContainers.end())
			return false;
		return !IsContainerEmpty(it->second);
	}

	// Drop empty containers so lookups never permanently inflate the map.
	void PruneEmptyContainer(Int2 _cpos) {
		auto it = entityContainers.find(_cpos);
		if (it != entityContainers.end() && IsContainerEmpty(it->second))
			entityContainers.erase(it);
	}

	void EraseContainer(Int2 _cpos) {
		entityContainers.erase(_cpos);
	}

	std::shared_ptr<Entity> GetEntityByIdShared(EntityId _id) {
		auto it = entitiesById.find(_id);
		return it != entitiesById.end() ? it->second : nullptr;
	}

	EntityId GetNextEntityId() {
		if (!nextEntityId)
			return -1;
		return (*nextEntityId)++;
	}

	int CountEntitiesOfType(EntityType _type) {
		int count = 0;
		for (auto& entity : entities) {
			if (entity->type == _type)
				count++;
		}
		return count;
	}

	template <typename T>
	std::shared_ptr<Entity> GetClosestPlayerWithin(T _pos, int _distance) {
		double best = _distance < 0 ? std::numeric_limits<double>::infinity() : double(_distance) * _distance;
		const PlayerPos* closest = nullptr;

		for (const auto& p : playerPositions) {
			const double dx = double(_pos.x) - p.position.x;
			const double dy = double(_pos.y) - p.position.y;
			const double dz = double(_pos.z) - p.position.z;
			const double dist = dx * dx + dy * dy + dz * dz;
			if (closest ? dist < best : dist <= best) {
				best = dist;
				closest = &p;
			}
		}
		return closest ? closest->entity.lock() : nullptr;
	}

	std::shared_ptr<PlayerEntity> GetPlayerWithName(std::string _name);
	std::vector<Entity*> GetLivingEntitiesWithinAabb(const AABB& _box);
	void AlertWolves(PlayerEntity& _player, Entity& _target, bool _ignoreSitting = false);
};