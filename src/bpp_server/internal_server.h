/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once

#include "networking/local_stream.h"
#include "server.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class InternalServer : public Server {
public:
	InternalServer(const std::string& _levelName, const std::string& _seed = "",
	               int _viewDistance = BPP_DEFAULT_VIEW_DISTANCE);
	~InternalServer() override;

	// Spawns the server thread, which runs Run() until Shutdown()
	void Start();

	// Asks the server to stop, then waits for its thread to save and exit
	void Shutdown();

	// Called on the server thread by Start().
	void Run() override;

	// Thread-safe
	void ConnectLocalClient(LocalNetworkStream& _clientEnd);

	bool IsOperator(const std::string& /*_username*/) const override {
		return cheatsEnabled.load();
	}
	std::atomic<bool> cheatsEnabled{ true };

private:
	void Tick();
	void AcceptLocalClients();

	std::thread thread;
	std::mutex pendingMutex;
	std::vector<std::unique_ptr<LocalNetworkStream>> pendingClients;
};
