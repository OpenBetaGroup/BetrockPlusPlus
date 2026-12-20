/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "occupancy.h"
#include "player/player_session.h"
#include <algorithm>
#include <cmath>

OccupancyHandler::PlayerDiff OccupancyHandler::DiffPlayers(std::span<const std::shared_ptr<PlayerSession>> _current) {
	PlayerDiff diff;

	// Build lookup sets
	std::unordered_set<std::shared_ptr<PlayerSession>> oldSet(occupants.begin(), occupants.end());
	std::unordered_set<std::shared_ptr<PlayerSession>> newSet(_current.begin(), _current.end());

	// Find added players
	for (const auto& player : _current) {
		if (!oldSet.contains(player)) {
			diff.added.push_back(player);
		}
	}

	// Find removed players
	for (const auto& player : occupants) {
		if (!newSet.contains(player)) {
			diff.removed.push_back(player);
		}
	}

	return diff;
}

void OccupancyHandler::Update(std::span<const std::shared_ptr<PlayerSession>> _current) {
	// Check the diff from last tick
	auto diff = DiffPlayers(_current);
	for (auto& add : diff.added) {
		AddOccupancy(add);
	}
	for (auto& remove : diff.removed) {
		RemoveOccupancy(remove);
	}
	if (!diff.added.empty() || !diff.removed.empty())
		dirty = true;

	// Check who needs update
	Int32_2 cpos;
	std::vector<std::shared_ptr<PlayerSession>> needsUpdate;
	std::unordered_set<Int32_2> toRemove;
	for (auto& element : occupantMap) {
		auto& players = element.second.playersInChunk;
		for (size_t i = 0; i < players.size();) {
			auto& player = players[i];
			cpos = { int32_t(std::floor(player->position.x)) >> 4, int32_t(std::floor(player->position.z)) >> 4 };

			if (cpos != element.first) {
				// Mark for refresh
				needsUpdate.push_back(player);

				players[i] = std::move(players.back());
				players.pop_back();
			} else {
				++i;
			}
		}

		if (players.size() == 0) {
			toRemove.insert(element.first);
		}
	}

	// Delete those who are empty
	for (auto& position : toRemove) {
		occupantMap.erase(position);
	}

	// Refresh those who need an update
	for (auto& player : needsUpdate) {
		AddOccupancy(player);
	}
	if (!needsUpdate.empty() || !toRemove.empty())
		dirty = true;

	// Only rebuild when something changed
	if (!dirty)
		return;
	dirty = false;

	// Add everything together
	occupied.clear();
	spawnable.clear();
	render.clear();
	for (const auto& [cpos, occ] : occupantMap) {
		occupied.insert(occ.occupiedChunks.begin(), occ.occupiedChunks.end());
		spawnable.insert(occ.spawnChunks.begin(), occ.spawnChunks.end());
		render.insert(occ.render.begin(), occ.render.end());
	}
}

void OccupancyHandler::AddOccupancy(std::shared_ptr<PlayerSession> _session) {
	// Convert to chunk coordinates
	Int32_2 cpos = { int32_t(std::floor(_session->position.x)) >> 4, int32_t(std::floor(_session->position.z)) >> 4 };
	auto& it = occupantMap[cpos];

	// Do we already exist?
	if (std::find(it.playersInChunk.begin(), it.playersInChunk.end(), _session) != it.playersInChunk.end())
		return;

	// If not, add ourselves
	it.playersInChunk.push_back(_session);
	occupants.insert(_session);
	dirty = true;

	// Refresh our occupied chunks
	RefreshOccupancy(cpos);
}

void OccupancyHandler::RemoveOccupancy(std::shared_ptr<PlayerSession> _session) {
	occupants.erase(_session);

	// The player may have moved since their last update, so search every cell
	for (auto it = occupantMap.begin(); it != occupantMap.end();) {
		auto& players = it->second.playersInChunk;
		players.erase(std::remove(players.begin(), players.end(), _session), players.end());

		if (players.empty()) {
			it = occupantMap.erase(it);
		} else {
			++it;
		}
	}
	dirty = true;
}

void OccupancyHandler::RefreshOccupancy(Int32_2 _cpos) {
	auto& it = occupantMap[_cpos];
	it.occupiedChunks.clear();
	it.spawnChunks.clear();
	it.render.clear();

	// Render distance, plus two rings for population and lighting
	for (int x = -renderDistance - 1; x <= renderDistance + 1; x++) {
		for (int z = -renderDistance - 1; z <= renderDistance + 1; z++) {
			it.render.insert({ x + _cpos.x, z + _cpos.z });
		}
	}

	// Add our distance
	for (int x = -occupancyDistance; x <= occupancyDistance; x++) {
		for (int z = -occupancyDistance; z <= occupancyDistance; z++) {
			it.occupiedChunks.insert({ x + _cpos.x, z + _cpos.z });
		}
	}

	// Mob spawning uses a smaller radius than ticking
	for (int x = -spawnDistance; x <= spawnDistance; x++) {
		for (int z = -spawnDistance; z <= spawnDistance; z++) {
			it.spawnChunks.insert({ x + _cpos.x, z + _cpos.z });
		}
	}
}

void OccupancyHandler::SetOccupancyDistance(int _simulationDistance, int _renderDistance) {
	occupancyDistance = _simulationDistance;
	renderDistance = _renderDistance;
	spawnDistance = std::min(8, _simulationDistance);
	for (auto& element : occupantMap) {
		RefreshOccupancy(element.first);
	}
	dirty = true;
}