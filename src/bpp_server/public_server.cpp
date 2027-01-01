/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "public_server.h"
#include "addon_api.h"
#include "commands/command.h"
#include "config/list_parser.h"
#include "gamerules.h"
#include "logger.h"
#include "networking/network_stream.h"
#include "server_socket.h"
#include "username.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iomanip>
#include <random>
#include <string>
#include <unordered_map>
#include <utility>

PublicServer::PublicServer() : config("server.properties"), gamerulesConfig("gamerules.txt") {
	LoadConfig();

	serverSocket = ServerSocketManager::CreateServerSocket(serverPort);
	if (serverSocket < 0) {
		Logger::Error << "**** FAILED TO CREATE SERVER SOCKET!" << "\n";
		exit(1);
	}
	Logger::Info << "Server initialized on port " << serverPort << "\n";
	InitializeGame(config.GetAsString("level-name", "world"), config.GetAsString("level-seed", "0"),
	               config.GetAsNumber("view-distance", BPP_DEFAULT_VIEW_DISTANCE));
}

PublicServer::~PublicServer() {
	PublicServer::Stop();
}

std::optional<std::string> PublicServer::CheckLoginAllowed(const PlayerSessionMP& _session,
                                                           const std::string& _username) {
	// User is banned, reject
	if (ContainsUsername(bannedUsernames, _username))
		return "You are banned from this server!";

	// User's IP is banned, reject
	if (!_session.ipAddress.empty() &&
	    std::find(bannedIps.begin(), bannedIps.end(), _session.ipAddress) != bannedIps.end())
		return "Your IP address is banned from this server!";

	// User isn't whitelisted, reject
	if (useWhitelist && !ContainsUsername(whitelistedUsernames, _username))
		return "You're not whitelisted!";

	const auto playerCount = std::count_if(players.begin(), players.end(), [&_username](const auto& _player) {
		return _player && _player->stream->IsConnected() && !UsernameEquals(_player->username, _username) &&
		       (_player->connState == ConnectionState::WaitingForSpawnChunks ||
		        _player->connState == ConnectionState::Playing);
	});
	if (playerCount >= maximumPlayers)
		return "Server is full!";

	return std::nullopt;
}

bool PublicServer::AllowFloodgatePrefix() {
	return config.GetAsBoolean("allow-floodgate-prefix");
}

bool PublicServer::IsOperator(const std::string& _username) const {
	return ContainsUsername(operatorUsernames, _username);
}

void PublicServer::Startup() {
	auto startupStart = std::chrono::steady_clock::now();
	Logger::Info << "Initializing server startup.. \n";

	// Init auth
#ifdef ONLINE_MODE_AUTHENTICATION
	if (!auth.onlineMode) {
		Logger::Warning << "**** SERVER IS RUNNING IN OFFLINE/INSECURE MODE!\n"
		                << "The server will make no attempt to authenticate usernames. Beware.\n"
		                << "While this makes the game possible to play without internet access,\n"
		                << "it also opens up the ability for hackers to connect with any username they choose.\n"
		                << "To change this, set \"online-mode\" to \"true\" in the server.properties file.\n";
	}
#endif

	// Load addons
	addonManager.Load();

	InitializeWorldHooks();
	PrepareSpawnChunks();

	float startupSeconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - startupStart).count();
	Logger::Info << "Startup Complete. (" << std::setprecision(4) << startupSeconds << "s)\n";
#ifdef BETACRAFT_HEARTBEAT
	betacraftHeartbeat.Start();
#endif
}

void PublicServer::Stop() {
	if (stopped)
		return;
	serverConsole.Stop();

#ifdef BETACRAFT_HEARTBEAT
	betacraftHeartbeat.Stop();
#endif
	// Kicks everyone, saves the level and closes the world
	Server::Stop();
	ServerSocketManager::CloseSocket(serverSocket);

	// Save operator, whitelist, and ban updates
	SaveWhitelist();
	SaveOperators();
	SaveBannedPlayers();
	SaveBannedIps();
}

void PublicServer::FlushOutgoing(std::vector<std::shared_ptr<PlayerSessionMP>>& _removedSessions) {
	// Flush pending outgoing data on the write thread so socket I/O never
	// holds up the main tick thread
	// One task for every session: no per-session promise/future allocations. The write
	// pool has a single thread anyway, and Tick() waits for it before touching streams again.
	std::vector<std::shared_ptr<PlayerSessionMP>> toFlush;
	for (auto& session : players) {
		if (!session->stream->GetRawWriteBuffer().empty())
			toFlush.push_back(session);
	}
	if (!toFlush.empty()) {
		writePool.detach_task([batch = std::move(toFlush)]() {
			for (auto& session : batch)
				session->stream->FlushWriteBuffer();
		});
	}

	// Sessions removed this tick get one final synchronous flush (their
	// pending data is small) before their shared_ptr drops and they are destroyed
	for (auto& session : _removedSessions)
		session->stream->FlushWriteBuffer();
}

void PublicServer::LoadConfig() {
	if (!config.LoadFromDisk()) {
		config.Overwrite({
		    { "level-name", "world" },
		    { "view-distance", std::to_string(BPP_DEFAULT_VIEW_DISTANCE) },
		    { "white-list", "false" },
		    //{"server-ip", ""},
		    //{"motd", "A Betrock++ Server"},
		    //{"pvp", "true"},
		    { "level-seed", std::to_string(std::mt19937_64(std::random_device()())()) },
		    { "spawn-animals", "true" },
		    { "spawn-monsters", "true" },
		    { "server-port", "25565" },
		    //{"allow-nether",true},
		    { "max-players", "20" },
		    { "allow-floodgate-prefix", "false" },
			{ "online-mode", "false" },
		    { "online-mode-proxy", "http://betacraft.ee:11705" },
#ifdef BETACRAFT_HEARTBEAT
		    { "betacraft-heartbeat", "false" },
		    { "betacraft-name", "A Betrock++ Server" },
		    { "betacraft-description", "" },
		    { "betacraft-socket", "" },
		    { "betacraft-private-key", "" },
		    { "betacraft-category", "beta" },
		    { "betacraft-game-version", "b1.7.3" },
		    { "betacraft-protocol", "beta_14" },
		    { "betacraft-v1-version", "b1.7.3" },
		    { "betacraft-send-players", "true" },
		    { "betacraft-icon", "icon.png" },
#endif
		    //{"allow-flight","false"}
		});
		config.SaveToDisk();
	}
	//chunkDistance = config.GetAsNumber<int32_t>("view-distance");
	serverPort = config.GetAsNumber<int32_t>("server-port", 25565);
#ifdef ONLINE_MODE_AUTHENTICATION
	auth.onlineMode = config.GetAsBoolean("online-mode", false);
	auth.proxy = config.GetAsString("online-mode-proxy", auth.proxy);
#endif
#ifdef BETACRAFT_HEARTBEAT
	betacraftHeartbeat.Load(config, serverPort);
#endif
	//motd = config.GetAsString("motd");
	const bool spawnAnimals = config.GetAsBoolean("spawn-animals", true);
	Gamerule::Set(Gamerule::Id::SpawnMobs, spawnAnimals);
	const bool spawnMonsters = config.GetAsBoolean("spawn-monsters", true);
	Gamerule::Set(Gamerule::Id::SpawnMonsters, spawnMonsters);
	maximumPlayers = config.GetAsNumber<uint16_t>("max-players", 20);
	//maximumThreads = config.GetAsNumber<int32_t>("max-generator-threads");
	useWhitelist = config.GetAsBoolean("white-list");
	operatorUsernames = ListParser::Read(ListParser::Target::Operator);
	// Bans are always enforced, unlike the whitelist, so we load them unconditionally
	bannedUsernames = ListParser::Read(ListParser::Target::BannedPlayers);
	bannedIps = ListParser::Read(ListParser::Target::BannedIps);
	if (useWhitelist) {
		LoadWhitelist();
		Logger::Info << "Whitelist enabled!\n";
	}
	// Loaded last so gamerules.txt takes priority over the legacy spawn-animals/spawn-monsters keys
	LoadGamerules();
}

void PublicServer::LoadGamerules() {
	if (!gamerulesConfig.LoadFromDisk()) {
		// No gamerules.txt yet, create it from the current (default) values
		Gamerule::WriteToConfig(gamerulesConfig);
		gamerulesConfig.SaveToDisk();
		return;
	}
	// Add any gamerules that are missing from the file (e.g. ones added in an update)
	if (Gamerule::ReadFromConfig(gamerulesConfig)) {
		Gamerule::WriteToConfig(gamerulesConfig);
		gamerulesConfig.SaveToDisk();
	}
}

bool PublicServer::PersistGamerule(const std::string& _name) {
	if (Gamerule::ToId(_name) == Gamerule::Id::Invalid)
		return false;
	gamerulesConfig.Set(_name, Gamerule::ValueToString(Gamerule::GetRaw(_name)));
	if (!gamerulesConfig.SaveKeyToDisk(_name)) {
		Logger::Error << "Failed to persist gamerule '" << _name << "' to gamerules.txt\n";
		return false;
	}
	return true;
}

void PublicServer::LoadWhitelist() {
	if (whitelistLoaded)
		return;
	whitelistedUsernames = ListParser::Read(ListParser::Target::Whitelist);
	whitelistLoaded = true;
}

void PublicServer::UnloadWhitelist() {
	whitelistedUsernames.clear();
	whitelistedUsernames.shrink_to_fit();
	whitelistLoaded = false;
}

void PublicServer::SetWhitelistEnabled(bool _enabled, bool _persist) {
	if (_enabled)
		LoadWhitelist();
	const bool changed = useWhitelist != _enabled;
	useWhitelist = _enabled;
	if (!_enabled)
		UnloadWhitelist();
	if (changed)
		Logger::Info << (useWhitelist ? "Whitelist enabled!\n" : "Whitelist disabled!\n");
	if (!_persist)
		return;
	config.Set("white-list", useWhitelist ? "true" : "false");
	if (!config.SaveKeyToDisk("white-list"))
		Logger::Error << "Failed to persist white-list to server.properties\n";
}

bool PublicServer::SaveWhitelist() {
	if (!whitelistLoaded)
		return true;
	return ListParser::Write(whitelistedUsernames, ListParser::Target::Whitelist);
}

bool PublicServer::SaveOperators() {
	return ListParser::Write(operatorUsernames, ListParser::Target::Operator);
}

bool PublicServer::SaveBannedPlayers() {
	return ListParser::Write(bannedUsernames, ListParser::Target::BannedPlayers);
}

bool PublicServer::SaveBannedIps() {
	return ListParser::Write(bannedIps, ListParser::Target::BannedIps);
}

void PublicServer::ReloadWhitelist() {
	if (!useWhitelist)
		return;
	whitelistedUsernames = ListParser::Read(ListParser::Target::Whitelist);
	whitelistLoaded = true;
}

void PublicServer::Run() {
	commandThreadId = std::this_thread::get_id();
	Startup();
	serverConsole.UpdatePlayerNames(playerNamesSnapshot);
	serverConsole.Start(commandManager);
	using Clock = std::chrono::steady_clock;

	std::chrono::nanoseconds avgTotalTickDuration{ 0 };
	int avgTickCount = 0;
	auto tpsWindowStart = Clock::now();
	int tpsWindowTicks = 0;
	uint64_t ticks = 0;
	auto nextTickTime = Clock::now();

	// Main Tick loop
	// Heavily based on https://github.com/Minestom/Minestom/blob/59406d5b54d5221df85f381f204fbc07fd861a43/src/main/java/net/minestom/server/thread/TickSchedulerThread.java
	while (!IsShutdownRequested()) {
		auto tickStart = Clock::now();
		Tick();
		auto tickEnd = Clock::now();

		// Sample and print average Tick data
		avgTotalTickDuration += (tickEnd - tickStart);
		++avgTickCount;
		++tpsWindowTicks;

		// Sample every ~2 seconds' worth of ticks (integer maths, so odd tick rates still work)
		const uint64_t intervalTicks = std::max<uint64_t>(1, static_cast<uint64_t>(std::llround(GetTickRate() * 2.0)));
		if (ticks % intervalTicks == 0) {
			const auto now = Clock::now();
			const double wallSec = std::chrono::duration<double>(now - tpsWindowStart).count();

			averageTickMs = std::chrono::duration<double, std::milli>(avgTotalTickDuration).count() /
			                double(avgTickCount);
			// Skip the first sample (ticks == 0): its window only covers one tick
			if (ticks > 0 && wallSec > 0.0)
				averageTickPerSecond = double(tpsWindowTicks) / wallSec;

			tpsWindowStart = now;
			tpsWindowTicks = 0;
			avgTotalTickDuration = std::chrono::nanoseconds{ 0 };
			avgTickCount = 0;
		}

		++ticks;
		const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / tickRate));
		nextTickTime += period;
		// Slice the wait so shutdownRequested is observed even if libc++
		// restarts sleep_until() after EINTR (musl + libcurl).
		while (!IsShutdownRequested() && Clock::now() < nextTickTime) {
			auto remaining = nextTickTime - Clock::now();
			auto slice = remaining < std::chrono::milliseconds(10) ? remaining : std::chrono::milliseconds(10);
			std::this_thread::sleep_for(slice);
		}
		if (IsShutdownRequested())
			break;

		// Check if the server can not keep up with the tickrate
		// if it gets too far behind, reset the ticks & baseTime
		// to avoid running too many ticks at once
		if (Clock::now() > nextTickTime + MAX_TICK_CATCH_UP * period) {
			auto overshoot = std::chrono::duration<double, std::milli>(Clock::now() - nextTickTime).count();
			nextTickTime = Clock::now();
			Logger::Warning << "Can't keep up with ticks! (tick avg " << averageTickMs.load() << "ms, overshoot "
			                << overshoot << "ms, budget " << std::chrono::duration<double, std::milli>(period).count()
			                << "ms)\n";
		}
	}

	// Wait for any in-flight write flushes before saving and cleaning up
	while (!writePool.wait_for(std::chrono::milliseconds(100))) {
		if (IsShutdownRequested())
			break;
	}

	// Shutdown was requested. Save and clean up on the main thread
	serverConsole.Stop();
	Stop();
	shutdownRequested.store(false); // Unblock the ctrl handler thread
}

void PublicServer::AcceptNewPlayers() {
	constexpr int K_MAX_ACCEPTS_PER_TICK = 16;
	// Connections that haven't finished logging in don't count towards max-players (so they can't
	// lock real players out), but they are capped globally and per IP so they can't pile up either.
	constexpr size_t K_MAX_PENDING_PER_IP = 4;
	constexpr size_t K_MAX_PENDING_TOTAL = 64;

	size_t pendingTotal = 0;
	std::unordered_map<std::string, size_t> pendingPerIp;
	auto isPending = [](const PlayerSessionMP& _s) {
		return _s.connState == ConnectionState::Handshaking || _s.connState == ConnectionState::LoggingIn;
	};
	for (const auto& player : players) {
		if (isPending(*player)) {
			++pendingTotal;
			++pendingPerIp[player->ipAddress];
		}
	}

	for (int i = 0; i < K_MAX_ACCEPTS_PER_TICK; ++i) {
		std::string clientIp;
		auto clientSocket = ServerSocketManager::CreateClientSocket(serverSocket, &clientIp);
		if (clientSocket < 0)
			return; // queue is empty
		auto session = std::make_shared<PlayerSessionMP>(std::make_unique<NetworkStream>(clientSocket),
		                                                 gameRuntime.recipeManager);
		if (pendingTotal >= K_MAX_PENDING_TOTAL || (!clientIp.empty() && pendingPerIp[clientIp] >= K_MAX_PENDING_PER_IP))
			continue; // dropping the session closes the socket; don't spend a kick packet on a flooder
		++pendingTotal;
		if (!clientIp.empty())
			++pendingPerIp[clientIp];
		session->ipAddress = clientIp;
		AddSession(std::move(session));
	}
}

bool PublicServer::BeginTickSample(SampleMode _mode, int _ticks, PlayerSessionMP* _requester) {
	if (pendingSampleMode != SampleMode::None || activeSampleMode != SampleMode::None)
		return false;
	sampleRequester.reset();
	sampleToConsole = _requester == nullptr;
	if (_requester) {
		for (const auto& session : players) {
			if (session.get() == _requester && session->connState == ConnectionState::Playing) {
				sampleRequester = session;
				break;
			}
		}
		if (sampleRequester.expired()) {
			sampleToConsole = false;
			return false;
		}
	}
	pendingSampleMode = _mode;
	requestedSampleTicks = _ticks;
	collectedSampleTicks = 0;
	samplingStartsNextTick = true;
	return true;
}

void PublicServer::Tick() {
	using Clock = std::chrono::steady_clock;
	Clock::time_point totalStart{};
	if (samplingStartsNextTick) {
		tickProfiler.Reset();
		tickProfiler.EnableEntityProfiling(pendingSampleMode == SampleMode::Entities);
		activeSampleMode = pendingSampleMode;
		pendingSampleMode = SampleMode::None;
		samplingStartsNextTick = false;
		collectedSampleTicks = 0;
	}
	const bool sampling = activeSampleMode != SampleMode::None;
	TickProfiler* profiler = sampling ? &tickProfiler : nullptr;
	if (sampling)
		totalStart = Clock::now();
	auto offTickStart = Clock::now();
	// Wait for the previous tick's write flushes to finish
	writePool.wait();

	std::vector<std::string> queuedCommands;
	serverConsole.DrainCommands(queuedCommands);

	for (const auto& command : queuedCommands) {
		if (IsShutdownRequested())
			break;
		ExecuteCommand(command, nullptr);
	}

	if (sampling)
		tickProfiler.Record(TickTask::OffTickTasks, Clock::now() - offTickStart);
	std::chrono::nanoseconds autosaveElapsed{ 0 };
	auto networkStart = Clock::now();
	AcceptNewPlayers();
	ProcessSessions();

	const bool advanceSimulation = ShouldAdvanceSimulation();
	if (IsAutosaveTick(advanceSimulation))
		autosaveElapsed = AutosavePlayers(profiler);
	const auto networkInputElapsed = Clock::now() - networkStart - autosaveElapsed;

	TickGameplay(advanceSimulation, profiler);

	auto networkOutputStart = Clock::now();
	TickNetworkOutput();
	if (sampling)
		tickProfiler.Record(TickTask::Network, networkInputElapsed + Clock::now() - networkOutputStart);

	// Autosave
	if (IsAutosaveTick(advanceSimulation)) {
		auto saveStart = Clock::now();
		SaveLevelFile();
		if (sampling)
			tickProfiler.Record(TickTask::Autosave, Clock::now() - saveStart);
	}

	// Countdown
	TickShutdownCountdown();

#ifdef BETACRAFT_HEARTBEAT
	// Wall-clock based, so it works with any tick rate and while ticking is frozen
	if (betacraftHeartbeat.Enabled() && Clock::now() >= nextHeartbeatSnapshot) {
		nextHeartbeatSnapshot = Clock::now() + std::chrono::seconds(1);
		BetacraftHeartbeatSnapshot snap;
		snap.maxPlayers = maximumPlayers;
		snap.onlineMode = config.GetAsBoolean("online-mode", false);
		for (const auto& session : players) {
			if (session->connState != ConnectionState::Playing)
				continue;
			++snap.onlinePlayers;
			if (!session->username.empty())
				snap.playerNames.push_back(session->username);
		}
		betacraftHeartbeat.UpdateSnapshot(snap);
	}
#endif
	if (sampling) {
		tickProfiler.Record(TickTask::TotalTick, Clock::now() - totalStart);
		++collectedSampleTicks;
		if (collectedSampleTicks >= requestedSampleTicks) {
			// The report writes to session streams, make sure the write thread is done with them
			writePool.wait();
			auto requester = sampleRequester.lock();
			const bool connected = sampleToConsole ||
			                       (requester && std::any_of(players.begin(), players.end(), [&](const auto& _player) {
				                        return _player == requester && _player->connState == ConnectionState::Playing;
			                        }));
			if (connected) {
				if (activeSampleMode == SampleMode::Health) {
					const std::array<std::pair<TickTask, const char*>, 13> tasks = {
						{ { TickTask::TotalTick, "Total Tick" },
						  { TickTask::Network, "Network" },
						  { TickTask::Autosave, "Autosave" },
						  { TickTask::OffTickTasks, "Off-Tick Tasks" },
						  { TickTask::MobSpawning, "Mob Spawning" },
						  { TickTask::ChunkLoading, "Chunk Loading" },
						  { TickTask::ChunkUnloading, "Chunk Unloading" },
						  { TickTask::BlockUpdates, "Block Updates" },
						  { TickTask::RandomTicks, "Random Ticks" },
						  { TickTask::EntityTicks, "Entity Ticks" },
						  { TickTask::BlockEntityTicks, "Block Entity Ticks" },
						  { TickTask::Environment, "Environment" },
						  { TickTask::Occupancy, "Occupancy" } }
					};
					for (const auto& [task, name] : tasks) {
						const double mean = std::chrono::duration<double, std::milli>(tickProfiler.Get(task)).count() /
						                    collectedSampleTicks;
						SendCommandFeedback(sampleToConsole ? nullptr : requester.get(),
						                    std::format("§7{}: {:.2f} ms/tick", name, mean));
					}
				} else {
					std::vector<std::pair<TickEntityKey, TickProfiler::EntitySample>> entities(
					    tickProfiler.EntitySamples().begin(), tickProfiler.EntitySamples().end());
					std::sort(entities.begin(), entities.end(),
					          [](const auto& _a, const auto& _b) { return _a.second.elapsed > _b.second.elapsed; });
					SendCommandFeedback(sampleToConsole ? nullptr : requester.get(), "§7Entity tick cost (top 10):");
					for (size_t i = 0; i < std::min<size_t>(10, entities.size()); ++i) {
						const auto& [key, sample] = entities[i];
						SendCommandFeedback(
						    sampleToConsole ? nullptr : requester.get(),
						    std::format("§7dim {} entity {} type {}: {} ticks, {:.3f} ms",
						                int(static_cast<int8_t>(key.dimension)), int32_t(key.id),
						                int(static_cast<uint8_t>(key.type)), sample.count,
						                std::chrono::duration<double, std::milli>(sample.elapsed).count()));
					}
				}
			}
			activeSampleMode = SampleMode::None;
			tickProfiler.Reset();
			sampleRequester.reset();
			sampleToConsole = false;
			requestedSampleTicks = collectedSampleTicks = 0;
		}
	}

	size_t eligibleCount = 0;
	bool namesChanged = false;

	for (const auto& session : players) {
		if (!session || !session->stream->IsConnected() || session->connState != ConnectionState::Playing ||
		    !session->entity)
			continue;
		if (eligibleCount >= playerNamesSnapshot.size() || playerNamesSnapshot[eligibleCount] != session->username)
			namesChanged = true;
		++eligibleCount;
	}

	if (eligibleCount != playerNamesSnapshot.size())
		namesChanged = true;

	if (namesChanged) {
		std::vector<std::string> names;
		names.reserve(eligibleCount);

		for (const auto& session : players) {
			if (session && session->stream->IsConnected() && session->connState == ConnectionState::Playing &&
			    session->entity)
				names.push_back(session->username);
		}

		playerNamesSnapshot = std::move(names);
		serverConsole.UpdatePlayerNames(playerNamesSnapshot);
	}
	// Flush logger output to file, if applicable
	Logger::Flush();
}

