/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include "helpers/deflate_pool.h"
#include "helpers/file_handle.h"
#include "constants.h"
#include "java_math.h"
#include "logger.h"
#include "logstream.h"
#include "nbt/nbt.h"
#include "nbt/nbt_tag.h"
#include "numeric_structs.h"
#include "platform/fs_compat.h"
#include "platform/platform_caps.h"
#include "utilities.h"
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winsock2.h>
#else
#include <fcntl.h>
#ifdef BPP_HAS_FLOCK
#include <sys/file.h>
#endif
#include <unistd.h>
#endif

enum class LevelInitFailureReason : uint8_t {
	SUCCESS,
	ALPHA_FORMATTED,
	NEW_SAVE,
	MISSING_FOLDERS,
	INVALID_LOCK,
	LEVELDAT_FAILURE
};

struct LevelData {
	int64_t randomSeed = 0;
	Int3 spawnPoint{ 0, 0, 0 };
	int rainTime = 0;
	int thunderTime = 0;
	int8_t raining = 0;
	int64_t time = 0;
	int8_t thundering = 0;
	int version = 19132;
	int64_t lastPlayed = 0;
	std::string levelName = "world";
	int64_t sizeOnDisk = 0;
};

struct SessionLock {
#ifdef _WIN32
	HANDLE handle = INVALID_HANDLE_VALUE;
#else
	int fd = -1;
#endif

	bool Acquire(const std::string& _path) {
#ifdef _WIN32
		handle = CreateFileA(_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
		                     FILE_ATTRIBUTE_NORMAL, nullptr);
		if (handle == INVALID_HANDLE_VALUE)
			return false;
#else
		fd = open(_path.c_str(), O_RDWR | O_CREAT, 0644);
		if (fd < 0)
			return false;
#ifdef BPP_HAS_FLOCK
		if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
			close(fd);
			fd = -1;
			return false;
		}
#endif // Consoles have no flock(); there's only ever one process there
#endif
		WriteTimestamp();
		return true;
	}

	void Release() {
#ifdef _WIN32
		if (handle != INVALID_HANDLE_VALUE) {
			CloseHandle(handle);
			handle = INVALID_HANDLE_VALUE;
		}
#else
		if (fd >= 0) {
#ifdef BPP_HAS_FLOCK
			flock(fd, LOCK_UN);
#endif
			close(fd);
			fd = -1;
		}
#endif
	}

	~SessionLock() {
		Release();
	}

private:
	void WriteTimestamp() {
		int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
		                  std::chrono::system_clock::now().time_since_epoch())
		                  .count();
		uint8_t bytes[8];
		for (int i = 7; i >= 0; i--) {
			bytes[i] = now & 0xFF;
			now >>= 8;
		}
#ifdef _WIN32
		DWORD written;
		WriteFile(handle, bytes, 8, &written, nullptr);
#else
		write(fd, bytes, 8);
#endif
	}
};

struct SaveManager {
	LevelInitFailureReason Initialize(const std::string& _pSaveName, bool /*_isMultiplayerSave*/ = false) {
		saveDirectory = _pSaveName;

		// Make sure session lock and level.dat are valid
		if (!sessionLock.Acquire(saveDirectory + "/session.lock"))
			return LevelInitFailureReason::INVALID_LOCK;
		if (!std::filesystem::exists(saveDirectory + "/level.dat")) {
			Logger::Warning << "level.dat couldn't be found!\n";
			if (!std::filesystem::exists(saveDirectory + "/level.dat_old")) {
				Logger::Warning << "level.dat_old couldn't be found!\n";
				return LevelInitFailureReason::LEVELDAT_FAILURE;
			}
			if (!Platform::FS::CopyFileOverwrite(saveDirectory + "/level.dat_old", saveDirectory + "/level.dat"))
				return LevelInitFailureReason::LEVELDAT_FAILURE;
		}
		worldFile = std::make_unique<FileHandle>(saveDirectory + "/level.dat");
		if (!worldFile->Get().is_open())
			return LevelInitFailureReason::LEVELDAT_FAILURE;

		// See if we are an alpha level
		if (Utilities::isAlphaLevel(_pSaveName)) {
			return LevelInitFailureReason::ALPHA_FORMATTED;
		}

		// Check for missing directories
		int necessaryFolders = 0;
		necessaryFolders += std::filesystem::create_directories(saveDirectory + "/players");
		necessaryFolders += std::filesystem::create_directories(saveDirectory + "/region");
		necessaryFolders += std::filesystem::create_directories(saveDirectory + "/DIM-1/region");
		necessaryFolders += std::filesystem::create_directories(saveDirectory + "/data");
		if (necessaryFolders)
			Logger::Warning << "Failed to load " << necessaryFolders
			                << " necessary folder(s) for level " + _pSaveName + ".\n";

		return LevelInitFailureReason::SUCCESS;
	}

	bool TryBackupLevelData() {
		if (!std::filesystem::exists(saveDirectory + "/level.dat_old"))
			return false;

		worldFile = nullptr;
		if (!Platform::FS::CopyFileOverwrite(saveDirectory + "/level.dat_old", saveDirectory + "/level.dat"))
			return false;

		worldFile = std::make_unique<FileHandle>(saveDirectory + "/level.dat");
		return LoadLevelData(/*tryFallback=*/false);
	}

	bool LoadLevelData(bool _tryFallback = true) {
		if (!worldFile || !worldFile->Get().is_open())
			return false;

		std::fstream& stream = worldFile->Get();

		// Read entire file into buffer
		stream.seekg(0, std::ios::end);
		size_t fileSize = stream.tellg();
		stream.seekg(0, std::ios::beg);
		std::vector<uint8_t> compressed(fileSize);
		stream.read(reinterpret_cast<char*>(compressed.data()), fileSize);

		// Decompress gzip
		auto raw = Deflate::Decompress(Deflate::Format::Gzip, compressed);
		if (!raw)
			return _tryFallback ? TryBackupLevelData() : false; // Uh oh!

		// Parse NBT
		NBTParser parser(raw->data(), raw->size());
		auto& data = parser.root.Get("Data");

		currentLevelData.randomSeed = data.Get("RandomSeed").GetLong(0);
		currentLevelData.spawnPoint.x = data.Get("SpawnX").GetInt(0);
		currentLevelData.spawnPoint.y = data.Get("SpawnY").GetInt(64);
		currentLevelData.spawnPoint.z = data.Get("SpawnZ").GetInt(0);
		currentLevelData.rainTime = data.Get("rainTime").GetInt(0);
		currentLevelData.thunderTime = data.Get("thunderTime").GetInt(0);
		currentLevelData.raining = data.Get("raining").GetBool(false);
		currentLevelData.time = data.Get("Time").GetLong(0);
		currentLevelData.thundering = data.Get("thundering").GetBool(false);
		currentLevelData.version = data.Get("version").GetInt(19132);
		currentLevelData.lastPlayed = data.Get("LastPlayed").GetLong(0);
		currentLevelData.levelName = data.Get("LevelName").GetString("world");
		currentLevelData.sizeOnDisk = data.Get("SizeOnDisk").GetLong(0);

		return true;
	}

	LevelData& GetLevelData() {
		return currentLevelData;
	}

	bool CreateNewWorld(const LevelData& _data) {
		std::error_code ec;
		std::filesystem::create_directories(saveDirectory + "/players", ec);
		std::filesystem::create_directories(saveDirectory + "/region", ec);
		std::filesystem::create_directories(saveDirectory + "/DIM-1/region", ec);
		std::filesystem::create_directories(saveDirectory + "/data", ec);
		return SaveLevelFile(_data);
	}

	bool SaveLevelFile(const LevelData& _levelData) {
		// Back up existing level.dat if present
		if (!levelBackupDone && std::filesystem::exists(saveDirectory + "/level.dat")) {
			if (!Platform::FS::CopyFileOverwrite(saveDirectory + "/level.dat", saveDirectory + "/level.dat_old"))
				Logger::Warning << "Couldn't back up level.dat to level.dat_old.\n";
			levelBackupDone = true;
		}

		Tag data(TAG_COMPOUND, "Data");
		data.Set("RandomSeed", Tag(_levelData.randomSeed));
		data.Set("SpawnX", Tag(_levelData.spawnPoint.x));
		data.Set("SpawnY", Tag(_levelData.spawnPoint.y));
		data.Set("SpawnZ", Tag(_levelData.spawnPoint.z));
		data.Set("rainTime", Tag(_levelData.rainTime));
		data.Set("thunderTime", Tag(_levelData.thunderTime));
		data.Set("raining", Tag(_levelData.raining));
		data.Set("Time", Tag(_levelData.time));
		data.Set("thundering", Tag(_levelData.thundering));
		data.Set("version", Tag(_levelData.version));
		data.Set("LastPlayed", Tag(_levelData.lastPlayed));
		data.Set("LevelName", Tag(_levelData.levelName));
		data.Set("SizeOnDisk", Tag(_levelData.sizeOnDisk));
		Tag root(TAG_COMPOUND);
		root.Set("Data", std::move(data));

		std::vector<uint8_t> raw;
		NBTwriter writer(raw, root);
		std::vector<uint8_t> compressed = Deflate::Compress(Deflate::Format::Gzip, raw);
		if (compressed.size() <= 0)
			return false;

		// Write to a temp file and rename it into place
		const std::string finalPath = saveDirectory + "/level.dat";
		const std::string tmpPath = finalPath + ".tmp";
		{
			std::ofstream file(tmpPath, std::ios::binary | std::ios::trunc);
			if (!file.is_open())
				return false;
			file.write(reinterpret_cast<const char*>(compressed.data()), compressed.size());
			file.flush();
			if (!file.good())
				return false;
		}

		// Release our handle first, an open file can't be replaced on Windows
		worldFile.reset();
		const bool replaced = Platform::FS::ReplaceFileOverwrite(tmpPath, finalPath);
		if (!replaced)
			Logger::Error << "Failed to move " << tmpPath << " into place.\n";

		// Reopen as FileHandle for future use
		try {
			worldFile = std::make_unique<FileHandle>(finalPath);
		} catch (const std::exception& e) {
			Logger::Error << "Couldn't reopen level.dat: " << e.what() << "\n";
		}
		return replaced;
	}

	static int64_t SeedFromString(const std::string& _input) {
		// If it's a plain number, use it directly
		try {
			size_t pos;
			int64_t numeric = std::stoll(_input, &pos);
			if (pos == _input.size())
				return numeric;
		} catch (...) {
		}

		// Otherwise hash it
		return HashCode(_input);
	}

	Tag GetPlayerNbt(const std::string& _playerName) { // return by value
		std::string playerPath = saveDirectory + "/players/" + _playerName + ".dat";

		if (!std::filesystem::exists(playerPath)) {
			Tag fresh = GetNewPlayerNbt();
			SavePlayerNbt(_playerName, fresh);
			return fresh;
		}

		// Load existing player file
		std::ifstream file(playerPath, std::ios::binary);
		if (!file.is_open())
			return GetNewPlayerNbt();

		std::vector<uint8_t> compressed((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		auto raw = Deflate::Decompress(Deflate::Format::Gzip, compressed);
		if (!raw)
			return GetNewPlayerNbt();
		NBTParser parser(raw->data(), raw->size());
		return std::move(parser.root);
	}

	Tag GetNewPlayerNbt() {
		Tag root(TAG_COMPOUND);
		// Initialize our velocity with a default
		{
			Tag motion(TAG_LIST, TAG_DOUBLE);
			auto& motionItems = motion.GetList().entries;
			motionItems.push_back(Tag(0.0));
			motionItems.push_back(Tag(0.0));
			motionItems.push_back(Tag(0.0));
			root.Set("Motion", motion);
		}
		// Initialize our rotation with a default
		{
			Tag rotation(TAG_LIST, TAG_FLOAT);
			auto& rotationItems = rotation.GetList().entries;
			rotationItems.push_back(Tag(0.0f));
			rotationItems.push_back(Tag(0.0f));
			root.Set("Rotation", rotation);
		}
		// Initialize our position with a default
		{
			Tag pos(TAG_LIST, TAG_DOUBLE);
			auto& posItems = pos.GetList().entries;
			posItems.push_back(Tag(NEW_PLAYER_POS_X));
			posItems.push_back(Tag(NEW_PLAYER_POS_Y));
			posItems.push_back(Tag(NEW_PLAYER_POS_Z));
			root.Set("Pos", pos);
		}
		root.Set("SleepTimer", Tag(int16_t{0}));
		root.Set("Health", Tag(int16_t{20}));
		root.Set("Air", Tag(int16_t{300}));
		root.Set("OnGround", Tag(int8_t{0}));
		root.Set("Dimension", Tag(int32_t{0}));
		root.Set("FallDistance", Tag(0.0f));
		root.Set("Sleeping", Tag(int8_t{0}));
		root.Set("DeathTime", Tag(int16_t{0}));
		root.Set("Fire", Tag(int16_t{-20}));
		root.Set("HurtTime", Tag(int16_t{0}));
		root.Set("AttackTime", Tag(int16_t{0}));
		root.Set("Inventory", Tag(TAG_LIST, TAG_COMPOUND));
		return root;
	}

	bool SavePlayerNbt(const std::string& _playerName, Tag& _playerData) const {
		try {
			// Check to see if we have a root compound tag
			if (_playerData.GetType() != TAG_COMPOUND) {
				return false;
			}
			std::vector<uint8_t> raw;
			NBTwriter writer(raw, _playerData);
			auto compressed = Deflate::Compress(Deflate::Format::Gzip, raw);
			if (compressed.size() <= 0)
				return false;

			std::string finalPath = saveDirectory + "/players/" + _playerName + ".dat";
			std::string tmpPath = finalPath + ".tmp";

			std::ofstream file(tmpPath, std::ios::binary);
			if (!file.is_open())
				return false;
			file.write(reinterpret_cast<const char*>(compressed.data()), compressed.size());
			file.flush();
			if (!file.good())
				return false;
			file.close();

			if (!Platform::FS::ReplaceFileOverwrite(tmpPath, finalPath)) {
				Logger::Error << "Failed to move " << tmpPath << " into place.\n";
				return false;
			}
			return true;
		} catch (const std::exception& e) {
			Logger::Error << "Failed to save player NBT for " << _playerName << ": " << e.what() << "\n";
		} catch (...) {
			Logger::Error << "Failed to save player NBT for " << _playerName << ": unknown exception\n";
		}
		return false;
	}

	void Release() {
		sessionLock.Release();
		worldFile.reset();
	}

	~SaveManager() {
		Release();
	}

private:
	std::string saveDirectory;
	std::unique_ptr<FileHandle> worldFile;
	bool levelBackupDone = false;
	SessionLock sessionLock;
	LevelData currentLevelData;
};