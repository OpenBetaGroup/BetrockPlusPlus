/*
 * Copyright (c) 2025-2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
*/

#include "../command.h"
#include "../command_manager.h"
#include "../command_registry.h"
#include "commands/strategos.h"
#include "server.h"
#include "username.h"
#include <memory>
#include <optional>
#include <string>

namespace {
// TODO: Still needs to have chat formatting + who sent it!!!!!
void SayMessage(const strategos::CmdNode& _cmd, void* _userData) {
	auto& ctx = CmdCtx(_userData);
	auto message = _cmd.get_arg<std::string>("message");
	if (!message) {
		SendErrorFeedback(ctx, "Empty message!");
		return;
	}
	ctx.server->SendGlobalChatMessage(*message);
}


void TellMessage(const strategos::CmdNode& _cmd, void* _userData) {
	auto& ctx = CmdCtx(_userData);
	auto targetName = ResolveCmdTargetName(_cmd, ctx);
	if (!targetName) {
		SendErrorFeedback(ctx, ERROR_PLAYER_NAME_REQUIRED);
		return;
	}
	std::string name = *targetName;
	if (!IsValidUsername(name)) {
		SendErrorFeedback(ctx, "Invalid username!");
		return;
	}
	auto session = ctx.server->GetSessionByUsername(name);
	if (!session) {
		SendErrorFeedback(ctx, "Target not found!");
		return;
	}

	auto message = _cmd.get_arg<std::string>("message");
	if (!message) {
		SendErrorFeedback(ctx, "Empty message!");
		return;
	}
	const std::string sender = ctx.sender ? ctx.sender->username : "Server";
	SendFeedback(ctx, "§7You whisper to " + session->username + ": " + *message);
	SendCommandFeedback(session.get(), "§7" + sender + " whispers to you: " + *message);
}

} // namespace

void RegisterChat(strategos::BrigadierContext& _dispatcher) {
	_dispatcher.add_command(strategos::Node::literal("say")
	                            .describe("Sends a message in the chat to other players")
	                            .then(strategos::Node::greedy_string("message").executes(SayMessage)));
	_dispatcher.add_command(strategos::Node::literal("tell")
	                            .describe("Sends a private message to one player")
	                            // TODO: Should accept a list of players, maybe?
	                            .then(strategos::Node::string("username")
	                                      .then(strategos::Node::greedy_string("message").executes(TellMessage))));
}
