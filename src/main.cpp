/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#if !defined(BUILD_SERVER) && !defined(BUILD_CLIENT)
#define BUILD_SERVER
#endif

#include "addon/addon_manager.h"
#include "addon_api.h"
#include "logstream.h"
#include "platform/platform_caps.h"
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <thread>

#if defined(_WIN32) || defined(_WIN64)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winsock2.h>
#endif

#if defined(BPP_HAS_POSIX_SIGNALS)
#include <pthread.h>
#include <signal.h>
#endif

#ifdef CRASH_LOGGING
#ifdef _MSC_VER
// Vendored third-party header: unreferenced parameter on non-POSIX paths
#pragma warning(push)
#pragma warning(disable : 4100)
#endif
#include "CrashCatch.hpp"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#endif

// Shared Libs
#include "bpp_shared/helpers/java/java_math.h"
#include "bpp_shared/logger/logger.h"
#include "bpp_shared/platform/platform.h"
#include "bpp_shared/platform/platform_label.h"
#include "version.h"

// libcurl setup (the header is empty unless a curl feature is enabled)
#include "internet/curl_runtime.h"

// Server includes
#ifdef BUILD_SERVER
#include "public_server.h"
#endif

// Client includes
#ifdef BUILD_CLIENT
#include "internet/uuid.h"
#include "bpp_client/client.h"
#endif

// Globals
std::atomic<bool> shutdownRequested{ false };
#ifdef BUILD_SERVER
static Server* server = nullptr;
#endif
#ifdef BUILD_CLIENT
static Client* client = nullptr;
#endif

// TODO: command line arguments

// Shutdown / Signal handling
static void SignalHandler(int /*sig*/) {
	shutdownRequested.store(true);
}

// Windows stuff
#if defined(_WIN32) || defined(_WIN64)
static BOOL WINAPI ConsoleCtrlHandler(DWORD dwCtrlType) {
	switch (dwCtrlType) {
	case CTRL_C_EVENT:
	case CTRL_BREAK_EVENT:
	case CTRL_CLOSE_EVENT:
	case CTRL_SHUTDOWN_EVENT:
	case CTRL_LOGOFF_EVENT:
		shutdownRequested.store(true);
		// Block so the OS doesn't kill us before the main thread finishes saving
		while (shutdownRequested.load())
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		return TRUE;
	default:
		return FALSE;
	}
}
#endif

#if defined(BPP_HAS_POSIX_SIGNALS)
static void BlockStopSignals() {
	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGINT);
	sigaddset(&set, SIGTERM);
	pthread_sigmask(SIG_BLOCK, &set, nullptr);
}

// Dedicated waiter so SIGINT/SIGTERM cannot be swallowed by libcurl/OpenSSL
static void SignalWatchThread() {
	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGINT);
	sigaddset(&set, SIGTERM);
	int sig = 0;
	if (sigwait(&set, &sig) == 0)
		shutdownRequested.store(true);
	// Don't block repeated Ctrl + C for force-shutdown in case save gets stuck
	if (sigwait(&set, &sig) == 0)
		std::_Exit(128 + sig);
}
#endif

static void InstallProcessSignalHandlers() {
#if !defined(BPP_HAS_POSIX_SIGNALS)
	std::signal(SIGINT, SignalHandler);
	std::signal(SIGTERM, SignalHandler);
#else
	struct sigaction sa{};
	sa.sa_handler = SignalHandler;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;
	sigaction(SIGINT, &sa, nullptr);
	sigaction(SIGTERM, &sa, nullptr);
#endif
#ifdef SIGPIPE
	std::signal(SIGPIPE, SIG_IGN);
#endif
}

// One-stop setup, called from main().
static void InitShutdownHandling() {
#if defined(BPP_HAS_POSIX_SIGNALS)
	BlockStopSignals();
	std::thread(SignalWatchThread).detach();
#endif
	InstallProcessSignalHandlers();
#if defined(_WIN32) || defined(_WIN64)
	SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);
#endif
}

// Crash logging
#ifdef CRASH_LOGGING
static void InitCrashHandler(const std::string& _platformString) {
	CrashCatch::Config config{ .dumpFolder = "./",
		                       .enableTextLog = true,
		                       .autoTimestamp = true,
#if defined(BUILD_SERVER)
		                       .showCrashDialog = false,
#else
		                       .showCrashDialog = true,
#endif
		                       .appVersion = std::string(PROJECT_VERSION_FULL_STRING),
		                       .buildConfig = _platformString,
							   .additionalNotes = {}
							};

	config.onCrash = [](const CrashCatch::CrashContext& _ctx) {
		Logger::Error << "========== CRASH ==========\n";
		Logger::Error << "Signal/Code: " << _ctx.signalOrCode << "\n";

		// Pull the report into memory so it can be both printed and handed to addons.
		std::string report;
		std::string reportPath;
		if (!_ctx.logFilePath.empty()) {
			reportPath = _ctx.logFilePath.string();
			Logger::Error << "Crash report: " << reportPath << "\n";

			std::ifstream file(_ctx.logFilePath);
			if (file) {
				std::ostringstream buffer;
				buffer << file.rdbuf();
				report = buffer.str();
				Logger::Error << report << "\n";
			} else {
				Logger::Error << "Failed to open crash report file!\n";
			}
		}

#ifdef BUILD_SERVER
		try {
			if (server) {
				std::string versionString(PROJECT_VERSION_FULL_STRING);
				const bp_crash_event event{ .crash_log = report.c_str(),
					                        .crash_log_path = reportPath.c_str(),
					                        .version_string = versionString.c_str() };
				server->GetAddonManager().Broadcast(&bp_addon_events::crash, event);
			}
		} catch (...) {
			Logger::Error << "An addon threw while handling the crash event!\n";
		}
#endif
	};

	CrashCatch::initialize(config);
}
#endif

// Entry points
#ifdef BUILD_SERVER
static void RunServer() {
#if defined(ONLINE_MODE_AUTHENTICATION) || defined(BETACRAFT_HEARTBEAT)
	// Initialize libcurl before the server starts its thread pools. First-login
	// curl_easy_init() would otherwise do this unsafely and can block SIGTERM.
	if (!Curl::Init())
		Logger::Warning << "libcurl global init failed; online-mode auth and Betacraft heartbeat may not work.\n";
	//auto strOpt = Uuid::UsernameToUuid("PixelBrushArt");
	//std::cout << strOpt.value_or("empty") << std::endl;
	// libcurl/OpenSSL may have replaced our handlers; put them back.
	InstallProcessSignalHandlers();
#if defined(BPP_HAS_POSIX_SIGNALS)
	BlockStopSignals();
#endif
#endif

	PublicServer serv;
	// if (args.enableWhitelist)
	//	serv.SetWhitelistEnabled(true, false);
	server = &serv;
	serv.Run();
	server = nullptr; // don't leave a dangling pointer for the crash handler

#if defined(ONLINE_MODE_AUTHENTICATION) || defined(BETACRAFT_HEARTBEAT)
	Curl::Cleanup();
#endif
}
#endif

#ifdef BUILD_CLIENT
static void RunClient() {
	// Initialize libcurl before the client starts its thread pools. First-login
	// curl_easy_init() would otherwise do this unsafely and can block SIGTERM.
	if (!Curl::Init())
		Logger::Warning << "libcurl global init failed; online-mode auth may not work.\n";
	// libcurl/OpenSSL may have replaced our handlers; put them back.
	InstallProcessSignalHandlers();
#if defined(BPP_HAS_POSIX_SIGNALS)
	BlockStopSignals();
#endif
	Client cl;
	client = &cl;
	client->Run();
	client = nullptr;
}
#endif

int main(int /*argc*/, char** /*argv*/) {
	Platform::Init();
	Logger::Init();
	const std::string platformString = std::format("{} ({}, {})", PLATFORM_NAME, BUILD_MODE, ARCH_NAME);
#ifdef CRASH_LOGGING
	InitCrashHandler(platformString);
#endif
	InitShutdownHandling();
	// Parse CLI Args
	// Args args{ { argc, argv } };
	MathHelper::InitSinTable();

	// Everything is ready to go!
	Logger::Info << "Running on " << platformString << "\n";
#ifdef BUILD_SERVER
	RunServer();
#else
	RunClient();
#endif

	// Prep everything for shutdown
	Logger::Close();
	Platform::Shutdown();
	return 0;
}