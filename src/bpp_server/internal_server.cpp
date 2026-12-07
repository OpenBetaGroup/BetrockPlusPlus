/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "internal_server.h"
#include "logger.h"
#include <chrono>

InternalServer::InternalServer(const std::string& _levelName, const std::string& _seed, int _viewDistance) {
	timeoutSeconds = 0;
	InitializeGame(_levelName, _seed, _viewDistance);
}

InternalServer::~InternalServer() {
	Shutdown();
	InternalServer::Stop();
}

void InternalServer::Start() {
	if (thread.joinable())
		return;
	thread = std::thread([this] { Run(); });
}

void InternalServer::Shutdown() {
	RequestShutdown();
	if (thread.joinable())
		thread.join();
}

void InternalServer::ConnectLocalClient(LocalNetworkStream& _clientEnd) {
	auto serverEnd = std::make_unique<LocalNetworkStream>();
	LocalNetwork::BindLocalStreams(*serverEnd, _clientEnd);

	std::lock_guard lock(pendingMutex);
	pendingClients.push_back(std::move(serverEnd));
}

void InternalServer::AcceptLocalClients() {
	std::vector<std::unique_ptr<LocalNetworkStream>> incoming;
	{
		std::lock_guard lock(pendingMutex);
		incoming.swap(pendingClients);
	}
	for (auto& stream : incoming)
		AddSession(std::make_shared<PlayerSessionMP>(std::move(stream), gameRuntime.recipeManager));
}

void InternalServer::Run() {
	commandThreadId = std::this_thread::get_id();
	InitializeWorldHooks();
	PrepareSpawnChunks();

	using Clock = std::chrono::steady_clock;
	auto nextTickTime = Clock::now();
	while (!IsShutdownRequested()) {
		Tick();

		const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / tickRate));
		nextTickTime += period;
		// Sleep in slices so a shutdown request is picked up quickly
		while (!IsShutdownRequested() && Clock::now() < nextTickTime) {
			auto remaining = nextTickTime - Clock::now();
			std::this_thread::sleep_for(std::min<Clock::duration>(remaining, std::chrono::milliseconds(10)));
		}

		// Too far behind: don't try to run a burst of catch-up ticks
		if (Clock::now() > nextTickTime + MAX_TICK_CATCH_UP * period)
			nextTickTime = Clock::now();
	}

	Stop();
}

void InternalServer::Tick() {
	AcceptLocalClients();
	ProcessSessions();

	const bool advanceSimulation = ShouldAdvanceSimulation();
	if (IsAutosaveTick(advanceSimulation))
		AutosavePlayers();

	TickGameplay(advanceSimulation);
	TickNetworkOutput();

	if (IsAutosaveTick(advanceSimulation))
		SaveLevelFile();

	TickShutdownCountdown();
}
