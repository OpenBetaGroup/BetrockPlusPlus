/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#pragma once
#include "numeric_structs.h"
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>
struct PlayerSession;

namespace {
struct ChunkOccupancy {
	std::vector<std::shared_ptr<PlayerSession>> playersInChunk;
	std::unordered_set<Int32_2> occupiedChunks;
	std::unordered_set<Int32_2> spawnChunks;
};

struct PlayerDiff {
	std::vector<std::shared_ptr<PlayerSession>> added;
	std::vector<std::shared_ptr<PlayerSession>> removed;
};
} // namespace

struct OccupancyHandler {
	std::unordered_map<Int32_2, ChunkOccupancy> occupantMap;
	std::unordered_set<std::shared_ptr<PlayerSession>> occupants;

	PlayerDiff DiffPlayers(std::span<const std::shared_ptr<PlayerSession>> _current);
	void Update(std::span<const std::shared_ptr<PlayerSession>> _current);
	void AddOccupancy(std::shared_ptr<PlayerSession> _session);
	void RemoveOccupancy(std::shared_ptr<PlayerSession> _session);
	void RefreshOccupancy(Int32_2 _cpos);
	void SetOccupancyDistance(int _distance);
	const std::unordered_set<Int32_2>& GetOccupied() const {
		return occupied;
	}
	const std::unordered_set<Int32_2>& GetSpawnable() const {
		return spawnable;
	}

private:
	int occupancyDistance = 0;
	int spawnDistance = 0;
	std::unordered_set<Int32_2> occupied;
	std::unordered_set<Int32_2> spawnable;
	bool dirty = true;
};