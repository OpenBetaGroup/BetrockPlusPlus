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

struct OccupancyHandler {
	void Update(std::span<const std::shared_ptr<PlayerSession>> _current);
	void AddOccupancy(std::shared_ptr<PlayerSession> _session);
	void RemoveOccupancy(std::shared_ptr<PlayerSession> _session);
	void RefreshOccupancy(Int32_2 _cpos);
	void SetOccupancyDistance(int _simulationDistance, int _renderDistance);
	const std::unordered_set<Int32_2>& GetOccupied() const {
		return occupied;
	}
	const std::unordered_set<Int32_2>& GetSpawnable() const {
		return spawnable;
	}
	const std::unordered_set<Int32_2>& GetRender() const {
		return render;
	}

private:
	struct ChunkOccupancy {
		std::vector<std::shared_ptr<PlayerSession>> playersInChunk;
		std::unordered_set<Int32_2> occupiedChunks;
		std::unordered_set<Int32_2> spawnChunks;
		std::unordered_set<Int32_2> render;
	};

	struct PlayerDiff {
		std::vector<std::shared_ptr<PlayerSession>> added;
		std::vector<std::shared_ptr<PlayerSession>> removed;
	};
	std::unordered_map<Int32_2, ChunkOccupancy> occupantMap;
	std::unordered_set<std::shared_ptr<PlayerSession>> occupants;

	PlayerDiff DiffPlayers(std::span<const std::shared_ptr<PlayerSession>> _current);
	int occupancyDistance = 0;
	int spawnDistance = 0;
	int renderDistance = 0;
	std::unordered_set<Int32_2> occupied;
	std::unordered_set<Int32_2> spawnable;
	std::unordered_set<Int32_2> render;
	bool dirty = true;
};