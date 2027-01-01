/*
 * Copyright (c) 2025-2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
*/

#include "command.h"
#include "../../bpp_shared/helpers/identifiers.h"
#include "../entities/entity_mp_player.h"
#include "../public_server.h"
#include "base_types.h"
#include "command_manager.h"
#include "entities/entity_manager.h"
#include "items/item_properties.h"
#include "java_random.h"
#include "logger.h"
#include "nbt/nbt_tag.h"
#include "nbt/nbt_textifier.h"
#include "networking/network_stream.h"
#include "player/player_session.h"
#include "player_conn/player_session_mp.h"
#include "strategos.h"
#include "trackers/entity_tracker.h"
#include "username.h"
#include "world.h"
#include "world/dimension/dimension.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

bool IsOperator(PlayerSessionMP& _session, Server& _server) {
	return _server.IsOperator(_session.username);
}

PublicServer* RequirePublicServer(const CommandContext& _ctx) {
	PublicServer* server = _ctx.server ? _ctx.server->AsPublicServer() : nullptr;
	if (!server)
		SendErrorFeedback(_ctx, "This command is only available on dedicated servers.");
	return server;
}

bool IsOperator(const CommandContext& _ctx) {
	return !_ctx.sender || (_ctx.server && IsOperator(*_ctx.sender, *_ctx.server));
}

void SendCommandFeedback(PlayerSessionMP* _recipient, const std::string& _message) {
	if (_recipient) {
		if (!_recipient->stream->IsConnected())
			return;
		SendChat(*_recipient, _message);
		return;
	}
	Logger::LogStyled(_message);
}

void SendFeedback(const CommandContext& _ctx, const std::string& _message) {
	SendCommandFeedback(_ctx.sender, _message);
}

void SendErrorFeedback(const CommandContext& _ctx, const std::string& _message) {
	SendFeedback(_ctx, "§c" + _message);
}

ItemStack ParseItemStack(const std::string& _itemArg, std::optional<int> _count) {
	ItemStack item;

	if (auto it = IDENTIFIER_TO_ID.find(_itemArg); it != IDENTIFIER_TO_ID.end()) {
		item.id = it->second.id;
		item.data = it->second.meta;
	} else {
		const size_t colonPos = _itemArg.find(':');
		const std::string baseString = _itemArg.substr(0, colonPos);

		std::optional<int16_t> explicitMeta;
		if (colonPos != std::string::npos) {
			const std::string metaString = _itemArg.substr(colonPos + 1);
			if (!metaString.empty()) {
				explicitMeta = static_cast<int16_t>(std::stoi(metaString));
			}
		}

		if (auto it2 = IDENTIFIER_TO_ID.find(baseString); it2 != IDENTIFIER_TO_ID.end()) {
			item.id = it2->second.id;
			item.data = it2->second.meta;
		} else {
			item.id = static_cast<int16_t>(std::stoi(baseString));
			item.data = 0;
		}

		// Explicit meta, if given, overrides the default
		if (explicitMeta) {
			item.data = *explicitMeta;
		}
	}

	// TODO: Maybe allow arbitrary sizes here, and just put excess items into other slots?
	// Limit count to 127 max (to avoid overflowing into negatives)
	item.count = _count ? static_cast<int8_t>(std::min<int>(INT8_MAX, int(*_count))) : Items::GetMaxStack(item.id);
	return item;
}

void SendChunkedList(const CommandContext& _ctx, const std::string& _header, const std::vector<std::string>& _entries) {
	SendFeedback(_ctx, _header);
	std::string line = "§7";
	for (size_t i = 0; i < _entries.size(); i++) {
		const auto& entry = _entries[i];
		const std::string suffix = i + 1 < _entries.size() ? ", " : "";
		if (line.size() + entry.size() + suffix.size() > 64 && line != "§7") {
			SendFeedback(_ctx, line);
			line = "§7";
		}
		line += entry + suffix;
	}
	if (line != "§7")
		SendFeedback(_ctx, line);
}

std::optional<std::string> ResolveCmdTargetName(const strategos::CmdNode& _cmd, const CommandContext& _ctx) {
	if (auto name = _cmd.get_arg<std::string>("username"))
		return name;
	if (_ctx.session)
		return _ctx.session->username;
	return std::nullopt;
}

namespace {

struct SelectorArguments {
	std::optional<EntityType> type;
	bool negateType = false;
	std::optional<double> minDistance;
	std::optional<double> maxDistance;
	std::vector<std::pair<Tag, bool>> nbt;
};

std::string_view TrimSelector(std::string_view _value) {
	while (!_value.empty() && std::isspace(static_cast<unsigned char>(_value.front())))
		_value.remove_prefix(1);
	while (!_value.empty() && std::isspace(static_cast<unsigned char>(_value.back())))
		_value.remove_suffix(1);
	return _value;
}

std::optional<EntityType> ParseSelectorEntityType(std::string_view _name) {
	const EntityType type = GetEntityTypeFromString(_name);
	if (type == EntityType::NONE)
		return std::nullopt;
	return type;
}

std::expected<SelectorArguments, std::string> ParseSelectorArguments(std::string_view _arguments) {
	SelectorArguments result;
	if (TrimSelector(_arguments).empty())
		return result;

	size_t start = 0;
	while (start < _arguments.size()) {
		size_t end = start, equal = std::string_view::npos;
		std::vector<char> closers;

		enum class Quote : char {
			None,
			Single,
			Double
		};
		Quote quote = Quote::None;
		bool escaped = false;

		for (; end < _arguments.size(); ++end) {
			const char c = _arguments[end];
			switch (quote) {
			case Quote::Single:
			case Quote::Double:
				if (escaped)
					escaped = false;
				else if (c == '\\')
					escaped = true;
				else if ((quote == Quote::Single && c == '\'') || (quote == Quote::Double && c == '"'))
					quote = Quote::None;
				break;
			case Quote::None:
				if (c == '"')
					quote = Quote::Double;
				else if (c == '\'')
					quote = Quote::Single;
				else if (c == '[' || c == '{')
					closers.push_back(c == '[' ? ']' : '}');
				else if (c == ']' || c == '}') {
					if (closers.empty() || c != closers.back())
						return std::unexpected("Malformed selector");
					closers.pop_back();
				} else if (closers.empty()) {
					if (c == ',')
						goto argument_end;
					if (c == '=' && equal == std::string_view::npos)
						equal = end;
				}
				break;
			}
		}
	argument_end:
		if (quote != Quote::None || !closers.empty() || equal == std::string_view::npos)
			return std::unexpected("Malformed selector");

		auto key = TrimSelector(_arguments.substr(start, equal - start));
		auto value = TrimSelector(_arguments.substr(equal + 1, end - equal - 1));

		if (key.empty() || value.empty())
			return std::unexpected("Malformed selector");
		if (key == "type") {
			if (result.type)
				return std::unexpected("Duplicate selector argument: type");
			if (value.front() == '!') {
				result.negateType = true;
				value.remove_prefix(1);
			}
			if (value.empty())
				return std::unexpected("Malformed selector");

			result.type = ParseSelectorEntityType(value);
			if (!result.type)
				return std::unexpected("Unknown selector entity type: " + std::string(value));
		} else if (key == "distance") {
			if (result.minDistance || result.maxDistance)
				return std::unexpected("Duplicate selector argument: distance");
			const auto invalid = [&] {
				return std::unexpected("Invalid selector distance: " + std::string(value));
			};

			auto bound = [](std::string_view _text) -> std::optional<double> {
				if (_text.empty() || _text.front() == '+' ||
				    _text.find_first_not_of("0123456789.eE+-") != std::string_view::npos)
					return std::nullopt;

				const std::string buffer(_text); // strtod needs a null-terminated string
				char* parsedEnd = nullptr;
				errno = 0;
				const double number = std::strtod(buffer.c_str(), &parsedEnd);
				if (parsedEnd != buffer.c_str() + buffer.size() || errno == ERANGE || !std::isfinite(number) ||
				    number < 0)
					return std::nullopt;
				return number;
			};
			const auto dots = value.find("..");
			if (value.find("...") != std::string_view::npos)
				return invalid();
			if (dots == std::string_view::npos) {
				result.minDistance = result.maxDistance = bound(value);
				if (!result.minDistance)
					return invalid();
			} else {
				const auto min = value.substr(0, dots), max = value.substr(dots + 2);
				if (min.empty() && max.empty())
					return invalid();

				if (!min.empty()) {
					result.minDistance = bound(min);
					if (!result.minDistance)
						return invalid();
				}

				if (!max.empty()) {
					result.maxDistance = bound(max);
					if (!result.maxDistance)
						return invalid();
				}
				if (result.minDistance && result.maxDistance && *result.minDistance > *result.maxDistance)
					return invalid();
			}
		} else if (key == "nbt") {
			bool negate = value.front() == '!';
			if (negate)
				value.remove_prefix(1);
			if (value.empty() || (value.front() != '{' && value.front() != '[') ||
			    (value.front() == '{' && value.back() != '}') || (value.front() == '[' && value.back() != ']'))
				return std::unexpected("Malformed selector");

			try {
				result.nbt.emplace_back(TextNBTifier{}.Parse(std::string(value)), negate);
			} catch (const std::runtime_error& error) {
				return std::unexpected("Invalid selector NBT: " + std::string(error.what()));
			}
		} else
			return std::unexpected("Unknown selector argument: " + std::string(key));

		if (end == _arguments.size())
			break;
		start = end + 1;
		if (TrimSelector(_arguments.substr(start)).empty())
			return std::unexpected("Malformed selector");
	}
	return result;
}

} // namespace

EntityType GetEntityTypeFromString(std::string_view _name) {
	if (_name.starts_with("minecraft:"))
		_name.remove_prefix(10);
	static constexpr std::pair<std::string_view, EntityType> TYPES[] = {
		{ "item", EntityType::ITEM },
		{ "player", EntityType::PLAYER },
		{ "fish", EntityType::FISH },
		{ "fireball", EntityType::FIREBALL },
		{ "boat", EntityType::BOAT },
		{ "minecart", EntityType::MINECART },
		{ "storage_minecart", EntityType::STORAGE_MINECART },
		{ "furnace_minecart", EntityType::FURNACE_MINECART },
		{ "lit_tnt", EntityType::LIT_TNT },
		{ "arrow", EntityType::ARROW },
		{ "thrown_snowball", EntityType::THROWN_SNOWBALL },
		{ "thrown_egg", EntityType::THROWN_EGG },
		{ "falling_sand", EntityType::FALLING_SAND },
		{ "falling_gravel", EntityType::FALLING_GRAVEL },
		{ "fishing_bobber", EntityType::FISHING_BOBBER },
		{ "creeper", EntityType::CREEPER },
		{ "skeleton", EntityType::SKELETON },
		{ "spider", EntityType::SPIDER },
		{ "giant_zombie", EntityType::GIANT_ZOMBIE },
		{ "zombie", EntityType::ZOMBIE },
		{ "slime", EntityType::SLIME },
		{ "ghast", EntityType::GHAST },
		{ "zombie_pigman", EntityType::ZOMBIE_PIGMAN },
		{ "pig", EntityType::PIG },
		{ "sheep", EntityType::SHEEP },
		{ "cow", EntityType::COW },
		{ "chicken", EntityType::CHICKEN },
		{ "squid", EntityType::SQUID },
		{ "wolf", EntityType::WOLF },
		{ "painting", EntityType::PAINTING },
		{ "lightning_bolt", EntityType::LIGHTNING_BOLT },
	};
	for (const auto& [name, type] : TYPES)
		if (name == _name)
			return type;
	return EntityType::NONE;
}

std::expected<std::vector<CommandTarget>, std::string> ResolveCmdPlayerTargets(std::string_view _target,
                                                                               const CommandContext& _ctx,
                                                                               std::string_view _command) {
	auto targets = ResolveCmdTargets(_target, _ctx);

	if (!targets)
		return std::unexpected(targets.error());

	std::vector<CommandTarget> players;
	players.reserve(targets->size());

	for (const CommandTarget& target : *targets) {
		if (!target.session) {
			SendFeedback(_ctx, std::string(_command) + " requires a player target; skipped non-player entity.");
			continue;
		}
		players.push_back(target);
	}
	return players;
}

std::expected<std::vector<CommandTarget>, std::string> ResolveCmdTargets(std::string_view _target,
                                                                         const CommandContext& _ctx) {
	if (_target.empty() || _target.front() != '@') {
		auto player = _ctx.server->GetSessionByUsername(std::string(_target));
		if (!player || !player->entity || player->entity->isDead || player->connState != ConnectionState::Playing ||
		    !player->stream->IsConnected())
			return std::unexpected(std::string(_target) + " is not connected!");

		return std::vector<CommandTarget>{ { player->entity.get(), player.get() } };
	}

	std::string_view selector = _target;
	std::string_view arguments;
	const size_t bracket = selector.find('[');
	if (bracket != std::string_view::npos) {
		if (bracket < 2 || selector.back() != ']')
			return std::unexpected("Malformed selector");
		arguments = selector.substr(bracket + 1, selector.size() - bracket - 2);
		selector = selector.substr(0, bracket);
		if (TrimSelector(arguments).empty())
			return std::unexpected("Malformed selector");
	} else if (selector.find(']') != std::string_view::npos || selector.find('{') != std::string_view::npos ||
	           selector.find('}') != std::string_view::npos)
		return std::unexpected("Malformed selector");

	const bool known = selector == "@p" || selector == "@r" || selector == "@a" || selector == "@e" ||
	                   selector == "@s" || selector == "@n";

	if (!known)
		return std::unexpected("Unknown selector");
	auto filters = ParseSelectorArguments(arguments);
	if (!filters)
		return std::unexpected(filters.error());
	if (!_ctx.world)
		return std::vector<CommandTarget>{};

	const auto fromEntity = [](Entity* _entity) {
		auto* player = dynamic_cast<EntityMPPlayer*>(_entity);
		return CommandTarget{ _entity, player ? player->session : nullptr };
	};

	std::vector<CommandTarget> eligible;
	if (selector == "@a" || selector == "@r" || selector == "@p") {
		for (const auto& session : _ctx.server->GetPlayers()) {
			if (!session || !session->stream->IsConnected() || session->connState != ConnectionState::Playing ||
			    !session->entity || session->entity->isDead ||
			    _ctx.server->GetWorldForDimension(session->dimension) != _ctx.world)
				continue;
			eligible.push_back({ session->entity.get(), session.get() });
		}
	} else if (selector == "@e" || selector == "@n") {
		for (const auto& entity : _ctx.world->entityManager->entities)
			if (entity && !entity->isDead)
				eligible.push_back(fromEntity(entity.get()));
	} else if (selector == "@s" && _ctx.executionEntity && !_ctx.executionEntity->isDead &&
	           _ctx.executionEntity->world == _ctx.world) {
		eligible.push_back(fromEntity(_ctx.executionEntity));
	}

	const Vec3 origin = _ctx.executionEntity ? _ctx.executionEntity->position : Vec3{};
	const auto distance = [&origin](Entity* _entity) {
		return _entity->position.DistanceSquared(origin);
	};

	const double squareLimit = std::sqrt(std::numeric_limits<double>::max());
	std::erase_if(eligible, [&](const CommandTarget& _candidate) {
		if (filters->type && ((_candidate.entity->type == *filters->type) == filters->negateType))
			return true;
		if (filters->minDistance || filters->maxDistance) {
			const double squared = distance(_candidate.entity);

			if (filters->minDistance &&
			    (*filters->minDistance > squareLimit || squared < *filters->minDistance * *filters->minDistance))
				return true;
			if (filters->maxDistance && *filters->maxDistance <= squareLimit &&
			    squared > *filters->maxDistance * *filters->maxDistance)
				return true;
		}

		if (!filters->nbt.empty()) {
			std::optional<Tag> actual;

			if (_candidate.entity->entityManager) {
				if (_candidate.session)
					actual = _candidate.session->SerializeToNbt();
				else
					actual = _candidate.entity->SerializeToNbt();
			}

			const bool represented = actual && actual->GetType() == TAG_COMPOUND;

			for (const auto& [pattern, negate] : filters->nbt) {
				const bool matches = represented && actual->Matches(pattern);
				if (matches == negate)
					return true;
			}
		}
		return false;
	});

	if (selector == "@r") {
		if (eligible.empty())
			return eligible;
		auto* tracker = _ctx.server->GetEntityTrackerForDimension(_ctx.world->dimension->id);
		return std::vector<CommandTarget>{
			eligible[static_cast<size_t>(tracker->rand.NextInt(static_cast<int32_t>(eligible.size())))]
		};
	}

	if (selector == "@p" || selector == "@n") {
		std::sort(eligible.begin(), eligible.end(), [&distance](const CommandTarget& _a, const CommandTarget& _b) {
			const double da = distance(_a.entity), db = distance(_b.entity);
			return da == db ? _a.entity->id < _b.entity->id : da < db;
		});
		if (eligible.size() > 1)
			eligible.resize(1);
	}
	return eligible;
}

std::expected<Vec3, std::string> ResolveCmdPos(const CommandContext& _ctx, const strategos::Vec3& _position) {
	if (!_ctx.executionEntity &&
	    (_position.is_relative(strategos::Axis::X) || _position.is_relative(strategos::Axis::Y) ||
	     _position.is_relative(strategos::Axis::Z)))
		return std::unexpected(ERROR_RELATIVE_REQUIRES_PLAYER);
	const Vec3 origin = _ctx.executionEntity ? _ctx.executionEntity->position : Vec3{};
	return ResolveCmdVec3(_position, origin);
}
