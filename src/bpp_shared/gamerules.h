/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

class Config;

namespace Gamerule {

// Since Beta lacks gamerules, a lot of these have been lifted
// from the modern game both in name and functionality.
enum class Id {
	// Drops
	BlockDrops,
	EntityDrops,
	MobDrops,
	BlockExplosionDropDecay,
	// Misc
	OverwriteDataCorruption,
	MaxMinecartSpeed,
	ThreadedPopulation,
	TntExplodes,
	Nightmares,
	NetherBedsExplode,
	SpawnProtectionRadius,
	SpawnChunks,
	RespectUsernameCapitalization,
	AutosaveInterval,
	ZeroDamageKnockback,
	BoatDropFix,
	DoubleDoorFix,
	DecayLockedChests,
	BlockBreakGrace,
	// Mobs
	ForgiveDeadPlayers,
	MobGriefing,
	AccurateDespawnRules,
	CapWandering,
	// Player
	AllowEnteringNetherUsingPortals,
	DrowningDamage,
	FallDamage,
	FireDamage,
	ImmediateRespawn,
	KeepInventory,
	PlayerMovementCheck,
	PlayersSleepingPercentage,
	Pvp,
	RespawnRadius,
	// Spawning
	SpawnMobs,
	SpawnMonsters,
	// World Updates
	AdvanceTime,
	AdvanceWeather,
	FireSpread,
	LavaSourceConversion,
	MaxSnowAccumulationHeight,
	RandomTickSpeed,
	WaterSourceConversion,
	// Debug
	PopulationPerTick,
	LightUpdatesPerTick,
	BlockCoordinateLimit,

	// NOTE: Last entry!
	// This value is not used by any of our gamerules
	// It just marks the max value our gamerules could have
	// This will mostly be used by later added gamerules,
	// aka ones added via commands or similar.
	// They'll all be after this index!
	Max,
	// NOTE: Should NEVER be used! Only there to indicate non-existent gamerule!!!!
	Invalid
};

using Type = std::variant<bool,
                          int32_t, // Should we allow 64-bit ints ?
                          double,
                          std::string // Do we need strings for any gamerules?
                          >;

struct Entry {
	std::string name;
	std::string description;
	Type value;
    // Unset means unbounded
	// If set, must hold the same type as value
    std::optional<Type> min;
    std::optional<Type> max;

    bool InRange(const Type& _v) const {
        return _v.index() == value.index()
            && (!min || _v >= *min)
            && (!max || _v <= *max);
    }
};

// TODO: Maybe ok to pass by value?
// Just wanna avoid the RARE race-condition where an addon-added gamerule gets removed as its being printed,
// and then we run into a nullptr Entry as we're printing the info to the client.
Entry* GetEntry(const Id _id);
Entry* GetEntry(const std::string& _name);
const Type& GetRaw(const Id _id);
const Type& GetRaw(const std::string& _name);
bool SetRaw(const Id _id, const Type& _value);
bool SetRaw(const std::string& _name, const Type& _value);

// Access via ID
template <typename T>
const T& Get(const Id _id, const T& _default = T{}) {
	const Type& v = GetRaw(_id);
	if (const T* p = std::get_if<T>(&v))
		return *p;
	return _default;
}
template <typename T>
bool Set(const Id _id, const T& _value) {
	using Stored = std::conditional_t<std::is_convertible_v<T, std::string>, std::string, T>;
	return SetRaw(_id, Type{ Stored(_value) });
}
// Access via string
template <typename T>
const T& Get(const std::string& _name, const T& _default = T{}) {
	const Type& v = GetRaw(_name);
	if (const T* p = std::get_if<T>(&v))
		return *p;
	return _default;
}
template <typename T>
bool Set(const std::string& _name, const T& _value) {
	using Stored = std::conditional_t<std::is_convertible_v<T, std::string>, std::string, T>;
	return SetRaw(_name, Type{ Stored(_value) });
}
// Add and remove for Addon system
bool Add(const std::string& _name, const Type& _value, std::optional<Type> _min = std::nullopt, std::optional<Type> _max = std::nullopt);
bool Remove(const std::string& _name);
// Conversion to and from string/id (SLOW!)
std::string ToString(const Gamerule::Id _id);
Gamerule::Id ToId(const std::string& _name);
const std::vector<Entry>& GetAll();
const std::map<std::string, Id, std::less<>>& GetAllNames();

std::string ValueToString(const Type& _value);
// Parses _text into the same type _current holds. nullopt on failure.
std::optional<Type> ParseLike(const Type& _current, std::string_view _text);

bool ReadFromConfig(Config& _config);
void WriteToConfig(Config& _config);
} // namespace Gamerule