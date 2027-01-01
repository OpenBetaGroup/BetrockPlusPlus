/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#pragma once
#include "base_types.h"
#include "numeric_structs.h"
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct PlayerSession; // Forward decl

struct Viewer {
	Int32_2 center;
	TickTime seenTick;
};

struct ChunkCounts {
	int radius = 0;
	std::unordered_map<Int32_2, uint16_t> counts;

	void Add(Int32_2 _cpos) {
		for (int x = -radius; x <= radius; ++x)
			for (int z = -radius; z <= radius; ++z)
				counts[{ _cpos.x + x, _cpos.z + z }]++;
	}
	void Remove(Int32_2 _cpos) {
		for (int x = -radius; x <= radius; ++x)
			for (int z = -radius; z <= radius; ++z)
				if (auto it = counts.find({ _cpos.x + x, _cpos.z + z }); it != counts.end() && --it->second == 0)
					counts.erase(it);
	}

	void Refresh() {
		counts.clear();
	}
};

struct OccupancyHandler {
	void Update(std::span<const std::shared_ptr<PlayerSession>> _current);
	void SetOccupancyDistance(int _simulationDistance, int _renderDistance);
	
	void AddAll(Int32_2 _cpos) {
		occupied.Add(_cpos);
		spawnable.Add(_cpos);
		render.Add(_cpos);
	}

	void RemoveAll(Int32_2 _cpos) {
		occupied.Remove(_cpos);
		spawnable.Remove(_cpos);
		render.Remove(_cpos);
	}

	void RefreshAll() {
		occupied.Refresh();
		spawnable.Refresh();
		render.Refresh();
		viewers.clear();
	}

	const std::unordered_map<Int32_2, uint16_t>& GetOccupied() const {
		return occupied.counts;
	}
	const std::unordered_map<Int32_2, uint16_t>& GetSpawnable() const {
		return spawnable.counts;
	}
	const std::unordered_map<Int32_2, uint16_t>& GetRender() const {
		return render.counts;
	}

private:
	ChunkCounts occupied;
	ChunkCounts spawnable;
	ChunkCounts render;
	TickTime tick = 0;
	std::vector<const PlayerSession*> toErase;

	std::unordered_map<const PlayerSession*, Viewer> viewers;
};