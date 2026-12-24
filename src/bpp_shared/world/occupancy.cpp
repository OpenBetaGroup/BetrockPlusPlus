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

void OccupancyHandler::Update(std::span<const std::shared_ptr<PlayerSession>> _current) {
	tick++;

	// Add any new players and check if their positions changed
	for (auto& p : _current) {
		const Int32_2 now = { int(std::floor(p->position.x)) >> 4, int(std::floor(p->position.z)) >> 4 };
		auto [it, joined] = viewers.try_emplace(p.get(), Viewer{ now, tick });
		Int32_2 old = it->second.center;
		if (joined) {
			// Register all chunks here
			AddAll(now);
		} else if (old != now) {
			// Add our new chunks
			AddAll(now);

			// Remove our old
			RemoveAll(old);

			it->second.center = now;
		}
		it->second.seenTick = tick;
	}

	// Check for any players that left
	toErase.clear();
	for (auto& p : viewers) {
		Viewer& view = p.second;

		// We weren't seen this tick
		if (view.seenTick != tick) {
			RemoveAll(view.center);
			toErase.push_back(p.first);
		}
	}
	for (auto& p : toErase) {
		viewers.erase(p);
	}
}

void OccupancyHandler::SetOccupancyDistance(int _simulationDistance, int _renderDistance) {
	occupied.radius = _simulationDistance;
	render.radius = _renderDistance + 1;
	spawnable.radius = std::min(8, _simulationDistance);
	RefreshAll();
}