/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once

#include "server.h"

#include "./internet/betacraft_heartbeat.h"
#include "./internet/online_auth.h"
#include "BS_thread_pool.hpp"
#include "config/config.h"
#include "console/server_console.h"
#include "tick_profiler.h"
#include <chrono>
#include <memory>
#include <string>
#include <vector>

class PublicServer : public Server {
public:
	PublicServer();
	~PublicServer() override;

	void Run() override;
	void Stop() override;

	PublicServer* AsPublicServer() noexcept override {
		return this;
	}

	std::optional<std::string> CheckLoginAllowed(const PlayerSessionMP& _session,
	                                             const std::string& _username) override;
	bool AllowFloodgatePrefix() override;
	bool IsOperator(const std::string& _username) const override;
#ifdef ONLINE_MODE_AUTHENTICATION
	Authentication* GetAuthentication() noexcept override {
		return &auth;
	}
#endif

	bool BeginTickSample(SampleMode _mode, int _ticks, PlayerSessionMP* _requester) override;
	bool PersistGamerule(const std::string& _name) override;

#ifdef ONLINE_MODE_AUTHENTICATION
	Authentication auth;
#endif
#ifdef BETACRAFT_HEARTBEAT
	BetacraftHeartbeat betacraftHeartbeat;
	std::chrono::steady_clock::time_point nextHeartbeatSnapshot{};
#endif
	Config config;
	Config gamerulesConfig;

	// Whitelist and Operator storage
	bool useWhitelist = false;
	std::vector<std::string> whitelistedUsernames = {};
	std::vector<std::string> operatorUsernames = {};
	std::vector<std::string> bannedUsernames = {};
	std::vector<std::string> bannedIps = {};

	void SetWhitelistEnabled(bool _enabled, bool _persist = true);
	void LoadWhitelist();
	void UnloadWhitelist();
	bool SaveWhitelist();
	bool SaveOperators();
	bool SaveBannedPlayers();
	bool SaveBannedIps();
	void ReloadWhitelist();

protected:
	void FlushOutgoing(std::vector<std::shared_ptr<PlayerSessionMP>>& _removedSessions) override;

private:
	void Tick();
	void Startup();
	void AcceptNewPlayers();

	// Config file stuff
	void LoadConfig();
	void LoadGamerules();

	bool whitelistLoaded = false;

	// Networking
	int serverSocket = -1;
	int serverPort = 25565;

	ServerConsole serverConsole;
	std::vector<std::string> playerNamesSnapshot;

	// Tick sampling (/tick health, /tick entities)
	TickProfiler tickProfiler;
	SampleMode pendingSampleMode = SampleMode::None;
	SampleMode activeSampleMode = SampleMode::None;
	int requestedSampleTicks = 0;
	int collectedSampleTicks = 0;
	std::weak_ptr<PlayerSessionMP> sampleRequester;
	bool sampleToConsole = false;
	bool samplingStartsNextTick = false;

	// Flushes session write buffers off the main tick thread.
	BS::thread_pool<> writePool{ 1 };
};
