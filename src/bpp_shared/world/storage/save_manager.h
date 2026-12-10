/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include "helpers/deflate_pool.h"
#include "helpers/file_handle.h"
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

	bool LoadLevelData() {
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
			return false;

		// Parse NBT
		NBTParser parser(raw->data(), raw->size());
		Tag data = parser.root.Get("Data");

		auto CheckAndAssignDefault = [&](std::string tagName, TagType type, auto defaultValue) {
			if (!data.compound.count(tagName)) {
				Logger::Warning << "Tag " << tagName << " not found in level.dat!\n";
				Tag tag;
				tag.type = type;
				tag.name = std::move(tagName);
				tag.Set(defaultValue);
				data.compound[tag.name] = std::move(tag);
			}
		};

		// Check to make sure we have valid tags
		CheckAndAssignDefault("RandomSeed", TAG_LONG, 0);
		CheckAndAssignDefault("SpawnX", TAG_INT, 0);
		CheckAndAssignDefault("SpawnY", TAG_INT, 64);
		CheckAndAssignDefault("SpawnZ", TAG_INT, 0);
		CheckAndAssignDefault("rainTime", TAG_INT, 0);
		CheckAndAssignDefault("thunderTime", TAG_INT, 0);
		CheckAndAssignDefault("raining", TAG_BYTE, 0);
		CheckAndAssignDefault("Time", TAG_LONG, 0);
		CheckAndAssignDefault("thundering", TAG_BYTE, 0);
		CheckAndAssignDefault("version", TAG_INT, 19132);
		CheckAndAssignDefault("LastPlayed", TAG_LONG, 0);
		CheckAndAssignDefault("LevelName", TAG_STRING, "world");
		CheckAndAssignDefault("SizeOnDisk", TAG_LONG, 0);

		currentLevelData.randomSeed = data.Get("RandomSeed").GetLong();
		currentLevelData.spawnPoint.x = data.Get("SpawnX").GetInt();
		currentLevelData.spawnPoint.y = data.Get("SpawnY").GetInt();
		currentLevelData.spawnPoint.z = data.Get("SpawnZ").GetInt();
		currentLevelData.rainTime = data.Get("rainTime").GetInt();
		currentLevelData.thunderTime = data.Get("thunderTime").GetInt();
		currentLevelData.raining = data.Get("raining").GetByte();
		currentLevelData.time = data.Get("Time").GetLong();
		currentLevelData.thundering = data.Get("thundering").GetByte();
		currentLevelData.version = data.Get("version").GetInt();
		currentLevelData.lastPlayed = data.Get("LastPlayed").GetLong();
		currentLevelData.levelName = data.Get("LevelName").GetString();
		currentLevelData.sizeOnDisk = data.Get("SizeOnDisk").GetLong();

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

		Tag root;
		root.type = TAG_COMPOUND;
		root.name = "";

		Tag data;
		data.type = TAG_COMPOUND;
		data.name = "Data";

		Tag randomSeed;
		randomSeed.type = TAG_LONG;
		randomSeed.name = "RandomSeed";
		randomSeed.Set<int64_t>(_levelData.randomSeed);
		Tag spawnX;
		spawnX.type = TAG_INT;
		spawnX.name = "SpawnX";
		spawnX.Set<int32_t>(_levelData.spawnPoint.x);
		Tag spawnY;
		spawnY.type = TAG_INT;
		spawnY.name = "SpawnY";
		spawnY.Set<int32_t>(_levelData.spawnPoint.y);
		Tag spawnZ;
		spawnZ.type = TAG_INT;
		spawnZ.name = "SpawnZ";
		spawnZ.Set<int32_t>(_levelData.spawnPoint.z);
		Tag rainTime;
		rainTime.type = TAG_INT;
		rainTime.name = "rainTime";
		rainTime.Set<int32_t>(_levelData.rainTime);
		Tag thunderTime;
		thunderTime.type = TAG_INT;
		thunderTime.name = "thunderTime";
		thunderTime.Set<int32_t>(_levelData.thunderTime);
		Tag raining;
		raining.type = TAG_BYTE;
		raining.name = "raining";
		raining.Set<int8_t>(_levelData.raining);
		Tag time;
		time.type = TAG_LONG;
		time.name = "Time";
		time.Set<int64_t>(_levelData.time);
		Tag thundering;
		thundering.type = TAG_BYTE;
		thundering.name = "thundering";
		thundering.Set<int8_t>(_levelData.thundering);
		Tag version;
		version.type = TAG_INT;
		version.name = "version";
		version.Set<int32_t>(_levelData.version);
		Tag lastPlayed;
		lastPlayed.type = TAG_LONG;
		lastPlayed.name = "LastPlayed";
		lastPlayed.Set<int64_t>(_levelData.lastPlayed);
		Tag levelName;
		levelName.type = TAG_STRING;
		levelName.name = "LevelName";
		levelName.Set(_levelData.levelName);
		Tag sizeOnDisk;
		sizeOnDisk.type = TAG_LONG;
		sizeOnDisk.name = "SizeOnDisk";
		sizeOnDisk.Set<int64_t>(_levelData.sizeOnDisk);

		data.compound["RandomSeed"] = randomSeed;
		data.compound["SpawnX"] = spawnX;
		data.compound["SpawnY"] = spawnY;
		data.compound["SpawnZ"] = spawnZ;
		data.compound["rainTime"] = rainTime;
		data.compound["thunderTime"] = thunderTime;
		data.compound["raining"] = raining;
		data.compound["Time"] = time;
		data.compound["thundering"] = thundering;
		data.compound["version"] = version;
		data.compound["LastPlayed"] = lastPlayed;
		data.compound["LevelName"] = levelName;
		data.compound["SizeOnDisk"] = sizeOnDisk;
		root.compound["Data"] = data;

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
		return parser.root;
	}

	Tag GetNewPlayerNbt() {
		Tag root;
		root.type = TAG_COMPOUND;
		root.name = "";

		Tag motion;
		motion.type = TAG_LIST;
		motion.name = "Motion";
		motion.listType = TAG_DOUBLE;
		Tag sleepTimer;
		sleepTimer.type = TAG_SHORT;
		sleepTimer.name = "SleepTimer";
		sleepTimer.Set<int16_t>(0);
		Tag health;
		health.type = TAG_SHORT;
		health.name = "Health";
		health.Set<int16_t>(20);
		Tag air;
		air.type = TAG_SHORT;
		air.name = "Air";
		air.Set<int16_t>(300);
		Tag onGround;
		onGround.type = TAG_BYTE;
		onGround.name = "OnGround";
		onGround.Set<int8_t>(0);
		Tag dimension;
		dimension.type = TAG_INT;
		dimension.name = "Dimension";
		dimension.Set<int32_t>(0);
		Tag rotation;
		rotation.type = TAG_LIST;
		rotation.name = "Rotation";
		rotation.listType = TAG_FLOAT;
		Tag fallDistance;
		fallDistance.type = TAG_FLOAT;
		fallDistance.name = "FallDistance";
		fallDistance.Set<float>(0.0f);
		Tag sleeping;
		sleeping.type = TAG_BYTE;
		sleeping.name = "Sleeping";
		sleeping.Set<int8_t>(0);
		Tag pos;
		pos.type = TAG_LIST;
		pos.name = "Pos";
		pos.listType = TAG_DOUBLE;
		Tag deathTime;
		deathTime.type = TAG_SHORT;
		deathTime.name = "DeathTime";
		deathTime.Set<int16_t>(0);
		Tag fire;
		fire.type = TAG_SHORT;
		fire.name = "Fire";
		fire.Set<int16_t>(-20);
		Tag hurtTime;
		hurtTime.type = TAG_SHORT;
		hurtTime.name = "HurtTime";
		hurtTime.Set<int16_t>(0);
		Tag attackTime;
		attackTime.type = TAG_SHORT;
		attackTime.name = "AttackTime";
		attackTime.Set<int16_t>(0);
		Tag inventory;
		inventory.type = TAG_LIST;
		inventory.name = "Inventory";
		inventory.listType = TAG_COMPOUND;

		// Initialize our position with a default
		Tag posX;
		posX.type = TAG_DOUBLE;
		posX.Set<double>(-1);
		Tag posY;
		posY.type = TAG_DOUBLE;
		posY.Set<double>(-1000000);
		Tag posZ;
		posZ.type = TAG_DOUBLE;
		posZ.Set<double>(-1);
		pos.list.push_back(posX);
		pos.list.push_back(posY);
		pos.list.push_back(posZ);

		Tag rotX;
		rotX.type = TAG_FLOAT;
		rotX.Set<float>(0.0f);
		Tag rotY;
		rotY.type = TAG_FLOAT;
		rotY.Set<float>(0.0f);
		rotation.list.push_back(rotX);
		rotation.list.push_back(rotY);

		// Initialize our velocity with a default
		Tag movX;
		movX.type = TAG_DOUBLE;
		movX.Set<double>(0.0);
		Tag movY;
		movY.type = TAG_DOUBLE;
		movY.Set<double>(0.0);
		Tag movZ;
		movZ.type = TAG_DOUBLE;
		movZ.Set<double>(0.0);
		motion.list.push_back(movX);
		motion.list.push_back(movY);
		motion.list.push_back(movZ);

		root.compound["Motion"] = motion;
		root.compound["SleepTimer"] = sleepTimer;
		root.compound["Health"] = health;
		root.compound["Air"] = air;
		root.compound["OnGround"] = onGround;
		root.compound["Dimension"] = dimension;
		root.compound["Rotation"] = rotation;
		root.compound["FallDistance"] = fallDistance;
		root.compound["Sleeping"] = sleeping;
		root.compound["Pos"] = pos;
		root.compound["DeathTime"] = deathTime;
		root.compound["Fire"] = fire;
		root.compound["HurtTime"] = hurtTime;
		root.compound["AttackTime"] = attackTime;
		root.compound["Inventory"] = inventory;
		return root;
	}

	bool SavePlayerNbt(const std::string& _playerName, Tag& _playerData) const {
		try {
			// Check to see if we have a root compound tag
			if (_playerData.type != TAG_COMPOUND) {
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