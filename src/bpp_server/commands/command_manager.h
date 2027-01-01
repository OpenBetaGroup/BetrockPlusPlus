/*
 * Copyright (c) 2025-2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
*/

#pragma once
#include "../player_conn/player_session_mp.h"
#include "entities/entity.h"
#include "items/item_properties.h"
#include "strategos.h"
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class WorldManager;
struct Entity;
class Server;
class CommandManager;

struct CommandContext {
	PlayerSessionMP* session = nullptr;
	Entity* executionEntity = nullptr;
	WorldManager* world = nullptr;
	Server* server = nullptr;
	std::function<void(PlayerSessionMP&)> transferDimension;
	const strategos::BrigadierContext* dispatcher = nullptr;
	PlayerSessionMP* sender = nullptr;
	CommandManager* manager = nullptr;
	uint8_t executionDepth = 0;
	bool executionSucceeded = true;
};

inline CommandContext& CmdCtx(void* _userData) {
	return *static_cast<CommandContext*>(_userData);
}

class CommandManager {
public:
	void Init(Server* _server);
	std::vector<strategos::Suggestion> Suggest(std::string_view input, bool canOperate,
	                                           std::span<const std::string> players) const;
	bool Parse(std::string_view _cmdString, CommandContext& _ctx);
	strategos::BrigadierContext& Dispatcher() noexcept {
		return dispatcher;
	}

private:
	Server* server = nullptr;
	strategos::BrigadierContext dispatcher;
};
