/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include <cstdint>
#pragma once

// Contains the necessary offsets and enum for figuring out statistic values

namespace Statistic {
// Offsets
constexpr int32_t GAME_STATE_OFFSET = 1000;
constexpr int32_t INTERACTION_OFFSET = 2000;
constexpr int32_t BLOCK_BREAK_OFFSET = 0x1000000;
constexpr int32_t ITEM_CRAFTED_OFFSET = 0x1010000;
constexpr int32_t ITEM_USED_OFFSET = 0x1020000;
constexpr int32_t ITEM_BROKEN_OFFSET = 0x1030000;

enum Stat : int32_t {
// Offset 0
	TakingInventory = 0,
	GettingWood = 1,
	Benchmarking = 2,
	TimeToMine = 3,
	HotTopic = 4,
	AcquireHardware = 5,
	TimeToFarm = 6,
	BakeBread = 7,
	TheLie = 8,
	GettingAnUpgrade = 9,
	DeliciousFish = 10,
	OnARail = 11,
	TimeToStrike = 12,
	MonsterHunter = 13,
	CowTipper = 14,
	WhenPigsFly = 15,
// Offset 1000
	TimesPlayed = 0 + GAME_STATE_OFFSET,
	WorldsPlayed = 1 + GAME_STATE_OFFSET,
	SavesLoaded = 2 + GAME_STATE_OFFSET,
	MultiplayerJoins = 3 + GAME_STATE_OFFSET,
	GamesQuit = 4 + GAME_STATE_OFFSET,
	MinutesPlayed = 5 + GAME_STATE_OFFSET,
// Offset 2000
	DistanceWalked = 0 + INTERACTION_OFFSET,
	DistanceSwum = 1 + INTERACTION_OFFSET,
	DistanceFallen = 2 + INTERACTION_OFFSET,
	DistanceClimbed = 3 + INTERACTION_OFFSET,
	DistanceFlown = 4 + INTERACTION_OFFSET,
	DistanceDove = 5 + INTERACTION_OFFSET,
	DistanceByMinecart = 6 + INTERACTION_OFFSET,
	DistanceByBoat = 7 + INTERACTION_OFFSET,
	DistanceByPig = 8 + INTERACTION_OFFSET,
	// 9
	Jumps = 10 + INTERACTION_OFFSET,
	ItemsDropped = 11 + INTERACTION_OFFSET,
	// 12-19
	DamageDealt = 20 + INTERACTION_OFFSET,
	DamageTaken = 21 + INTERACTION_OFFSET,
	NumberOfDeaths = 22 + INTERACTION_OFFSET,
	MobKills = 23 + INTERACTION_OFFSET,
	PlayerKills = 24 + INTERACTION_OFFSET,
	FishCaught = 25 + INTERACTION_OFFSET
};
}; // namespace Statistic