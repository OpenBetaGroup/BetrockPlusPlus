/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, jomner <github.com/jomner>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include "gamerules.h"
#include "config/config.h"
#include "logger.h"
#include "logstream.h"
#include <cassert>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <climits>
#include <cstdlib>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#include <cmath>

namespace Gamerule {
namespace {

struct Registry {
	std::vector<Entry> rules;
	std::map<std::string, Id, std::less<>> byName;
	int nextCustom = static_cast<int>(Id::Max);

	void Register(Id _id, const std::string& _name, const std::string& _description, Type _value, std::optional<Type> _min = std::nullopt, std::optional<Type> _max = std::nullopt) {
		assert(!_min || _min->index() == _value.index());
		assert(!_max || _max->index() == _value.index());

		rules[static_cast<size_t>(_id)] = Entry{ _name, _description, std::move(_value), std::move(_min), std::move(_max) };
		byName[_name] = _id;
	}

	Registry() {
		rules.resize(static_cast<size_t>(Id::Max));
		// Drops
		//Register(Id::BlockDrops, "block_drops", true);
		//Register(Id::EntityDrops, "entity_drops", true);
		//Register(Id::MobDrops, "mob_drops", true);
		Register(Id::BlockExplosionDropDecay, "block_explosion_drop_decay", "If exploded blocks should only have a chance to drop", true); // Vanilla: true
		
		// Misc
		//Register(Id::MaxMinecartSpeed, "max_minecart_speed", "The limit of how fast a minecart can move per tick", 8);
		Register(Id::ThreadedPopulation, "threaded_population", "Whether population is multithreaded, requires a server restart", true); // Vanilla: false
		Register(Id::TntExplodes, "tnt_explodes", "If TNT can explode", true);                        // Vanilla: true
		Register(Id::Nightmares, "nightmares", "If monsters can spawn near a sleeping player", true); // Vanilla: true
		Register(Id::NetherBedsExplode, "nether_beds_explode", "If beds should explode in the nether",
		         true); // Vanilla: true
		Register(Id::SpawnProtectionRadius, "spawn_protection_radius",
		         "How large the radius in which blocks can't be placed is", 16, 0); // Vanilla: 16
		Register(Id::ZeroDamageKnockback, "zero_damage_knockback",
		         "Whether 0 damage attack (snowballs, eggs) do knockback", false); // Vanilla: false
		Register(Id::OverwriteDataCorruption, "overwrite_data_corruption",
		         "Whether to regenerate chunks instead of crashing on FatalIO", false);
		Register(Id::BoatDropFix, "boat_drop_fix",
		         "Whether boats drop themself as an item (true), or break into sticks and planks (false)",
		         false);                                                                              // Vanilla: false
		/*Register(Id::DoubleDoorFix, "double_door_fix",
		         "Whether double doors should be handled like in later versions",
		         false);*/                                                                                                               // Vanilla: false
		Register(Id::DecayLockedChests, "decay_locked_chests",
		         "If locked chests should decay like leaves",
		         true);                                             // Vanilla: true
		Register(Id::BlockBreakGrace, "block_break_grace",
		"What percentage needs to have passed on the server-side for a client to succcessfully break a block",
		70, 0, 100);
		
		// Mobs
		//Register(Id::ForgiveDeadPlayers, "forgive_dead_players", "If aggro'd mobs forgive a player after dying", true);
		Register(Id::MobGriefing, "mob_griefing",
		         "If mobs can damage the environment (e.g. creeper explosions destroying blocks)",
		         true); // Vanilla: true
		Register(Id::AccurateDespawnRules, "accurate_despawn_rules",
		         "If squids, ghasts and slimes should never despawn", false); // Vanilla: true
		Register(Id::SpawnChunks, "spawn_chunks",
		         "If spawn chunks should be and remain loaded (requires restart to take effect)", true); // Vanilla: true
		Register(Id::RespectUsernameCapitalization, "respect_username_capitalization",
		         "If the capitalization of a username should be respected (forces to lowercase otherwise)",
		         false);                                                                               // Vanilla: false
		Register(Id::AutosaveInterval, "autosave_interval", "Time in seconds between autosaves", 2.0, 0.1); // Vanilla: 2.0
		Register(Id::CapWandering, "cap_wandering", "When enabled, disables wondering on mobs > 32 blocks from a player", false); // Vanilla: false

		// Player
		Register(Id::AllowEnteringNetherUsingPortals, "allow_entering_nether_using_portals",
		         "If players should be able to travel to the Nether via a Portal from the Overworld",
		         true); // Vanilla: true
		Register(Id::DrowningDamage, "drowning_damage", "If players should take drowning damage", true); // Vanilla: true
		Register(Id::FallDamage, "fall_damage", "If players should take fall damage", true); // Vanilla: true
		Register(Id::FireDamage, "fire_damage", "If players should take fire damage", true); // Vanilla: true
		//Register(Id::ImmediateRespawn, "immediate_respawn", "If a player should be respawned immediately instead of getting the death screen first", false); // Vanilla: false
		Register(Id::KeepInventory, "keep_inventory",
		         "If players should keep their inventory after dying instead of dropping it", false); // Vanilla: false
		Register(Id::PlayerMovementCheck, "player_movement_check",
		         "If the server should do movement checks on players (anti-cheat)", true); // Vanilla: true
		Register(Id::PlayersSleepingPercentage, "players_sleeping_percentage", "What percentage of players needs to be asleep for the server to skip to the next morning", 100, 1); // Vanilla: 100
		//Register(Id::Pvp, "pvp", "If players are able to damage one another", true); // Vanilla: true
		Register(Id::RespawnRadius, "respawn_radius", "In what radius from world spawn players are able to spawn at",
		         10, 0); // Vanilla: 10
		
		// Spawning
		Register(Id::SpawnMobs, "spawn_mobs", "If mobs should spawn (e.g. pigs, sheep, cows)", true); // Vanilla: true
		Register(Id::SpawnMonsters, "spawn_monsters", "If monsters should spawn (e.g. zombies, creepers)",
		         true); // Vanilla: true
		
		// World Updates
		Register(Id::AdvanceTime, "advance_time", "If the time of day should advance", true); // Vanilla: true
		Register(Id::AdvanceWeather, "advance_weather", "If the weather ticks should advance", true); // Vanilla: true
		Register(Id::FireSpread, "fire_spread", "If fire should spread", true);                       // Vanilla: true
		//Register(Id::LavaSourceConversion, "lava_source_conversion", "If lava should be able to form new source blocks", false); // Vanilla: false
		//Register(Id::MaxSnowAccumulationHeight, "max_snow_accumulation_height", "How much snow layers are allowed to accumulate", 3); // Vanilla: Unsure
		//Register(Id::RandomTickSpeed, "random_tick_speed", 3); // TODO: Remove?
		//Register(Id::WaterSourceConversion, "water_source_conversion", "If lava should be able to form new source blocks", true);  // Vanilla: true
		
		// Debug
		Register(Id::PopulationPerTick, "population_per_tick", "How many chunks should be attempted to populate per tick", 16, 0); // Vanilla: n/a
		Register(Id::LightUpdatesPerTick, "light_updates_per_tick", "How many light updates should be processed per tick", INT_MAX, 0); // Vanilla: n/a
		Register(Id::BlockCoordinateLimit, "block_coordinate_limit", "Avoids sending blocks and chunks past the 32-bit integer limit, which crashes vanilla clients", true); // Vanilla: false
	}

	Entry* Find(Id _id) {
		const auto i = static_cast<size_t>(_id);
		if (i >= rules.size() || rules[i].name.empty())
			return nullptr;
		return &rules[i];
	}
};

// Function-local static avoids static-init-order problems across TUs
Registry& R() {
	static Registry r;
	return r;
}

} // namespace

// Access via ID
Entry* GetEntry(const Id _id) {
	return R().Find(_id);
}

const Type& GetRaw(const Id _id) {
	const Entry* e = R().Find(_id);
	return e ? e->value : Type{};
}

bool SetRaw(const Id _id, const Type& _value) {
	Entry* e = R().Find(_id);
	if (!e) return false;
	// Reject type changes
	if (e->value.index() != _value.index()) return false;
	// Reject out-of-range values
    if (!e->InRange(_value)) return false;
	e->value = _value;
	return true;
}

// Access via string
Entry* GetEntry(const std::string& _name) {
	return GetEntry(ToId(_name));
}
const Type& GetRaw(const std::string& _name) {
	return GetRaw(ToId(_name));
}
bool SetRaw(const std::string& _name, const Type& _value) {
	return SetRaw(ToId(_name), _value);
}

bool Add(const std::string& _name, const std::string& _description, const Type& _value, std::optional<Type> _min = std::nullopt, std::optional<Type> _max = std::nullopt) {
	auto& r = R();
	if (r.byName.contains(_name))
		return false;
	const Id id = static_cast<Id>(r.rules.size());
	r.rules.push_back(Entry{ _name, _description, _value, _min, _max });
	r.byName[_name] = id;
	return true;
}

bool Remove(const std::string& _name) {
	auto& r = R();
	auto it = r.byName.find(_name);
	if (it == r.byName.end())
		return false;
	r.rules[static_cast<size_t>(it->second)] = Entry{}; // tombstone
	r.byName.erase(it);
	return true;
}

std::string ToString(const Id _id) {
	const Entry* e = R().Find(_id);
	return e ? e->name : "";
}

Id ToId(const std::string& _name) {
	auto& r = R();
	auto it = r.byName.find(_name);
	return it == r.byName.end() ? Id::Invalid : it->second;
}

const std::vector<Entry>& GetAll() {
	return R().rules;
}

const std::map<std::string, Id, std::less<>>& GetAllNames() {
	return R().byName;
}

std::string ValueToString(const Type& _value) {
	return std::visit(
	    [](const auto& _x) -> std::string {
		    using T = std::decay_t<decltype(_x)>;
		    if constexpr (std::is_same_v<T, bool>)
			    return _x ? "true" : "false";
		    else if constexpr (std::is_same_v<T, std::string>)
			    return _x;
		    else
			    return std::to_string(_x);
	    },
	    _value);
}

std::optional<Type> ParseLike(const Type& _current, std::string_view _text) {
	return std::visit(
	    [&](const auto& _cur) -> std::optional<Type> {
		    using T = std::decay_t<decltype(_cur)>;
		    if constexpr (std::is_same_v<T, bool>) {
			    if (_text == "true")
				    return Type{ true };
			    if (_text == "false")
				    return Type{ false };
			    return std::nullopt;
		    } else if constexpr (std::is_same_v<T, std::string>) {
			    return Type{ std::string(_text) };
		    } else if constexpr (std::is_floating_point_v<T>) {
			    // std::from_chars for floating point is unavailable on macOS < 26
			    if (_text.empty() || std::isspace(static_cast<unsigned char>(_text.front())))
				    return std::nullopt;
			    const std::string str(_text);
			    char* endPtr = nullptr;
			    errno = 0;
			    const double val = std::strtod(str.c_str(), &endPtr);
			    if (endPtr != str.c_str() + str.size() || errno == ERANGE || !std::isfinite(val))
				    return std::nullopt;
			    return Type{ static_cast<T>(val) };
		    } else {
			    T out{};
			    const char* end = _text.data() + _text.size();
			    auto [ptr, ec] = std::from_chars(_text.data(), end, out);
			    if (ec != std::errc{} || ptr != end)
				    return std::nullopt;
			    return Type{ out };
		    }
	    },
	    _current);
}

bool ReadFromConfig(Config& _config) {
	bool missing = false;
	for (Entry& e : R().rules) {
		if (e.name.empty())
			continue; // unregistered / tombstone
		if (!_config.Has(e.name)) {
			missing = true;
			continue;
		}
		std::string text = _config.GetAsString(e.name);
		// Config only trims the front of values, so drop stray trailing whitespace (e.g. CRLF files)
		text.erase(text.find_last_not_of(" \t\r\n\f\v") + 1);
		const auto parsed = ParseLike(e.value, text);
		if (!parsed) {
			Logger::Warning << "Invalid value '" << text << "' for gamerule '" << e.name
			                << "' in gamerules.txt, keeping " << ValueToString(e.value) << "\n";
			continue;
		}
		e.value = *parsed;
	}
	return missing;
}

void WriteToConfig(Config& _config) {
	for (const Entry& e : R().rules) {
		if (e.name.empty())
			continue;
		_config.Set(e.name, ValueToString(e.value));
	}
}

} // namespace Gamerule
