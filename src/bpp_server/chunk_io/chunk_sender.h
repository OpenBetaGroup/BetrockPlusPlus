/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include "../player_conn/player_session_mp.h"
#include "BS_thread_pool.hpp"
#include "chunk.h"
#include "chunk_serializer.h"
#include "constants.h"
#include "helpers/concurrency.h"
#include "helpers/valid_range.h"
#include "lighter.h"
#include "networking/packets.h"
#include "numeric_structs.h"
#include "tile_entities/tile_entity_base.h"
#include "tile_entities/tile_entity_sign.h"
#include "world/pending_block.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <future>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class WorldManager;

// ChunkSender offloads zlib chunk serialization onto a thread-pool
struct ChunkSender {
	// One result slot per in-flight chunk.
	struct PendingChunk {
		Int32_2 pos;
		std::shared_future<Packet::ChunkData> data; // shared!! async compression result
		std::weak_ptr<Chunk> chunkRef;              // world may unload; lock only when flushing
	};

	// One result slot per in-flight sub-region block update (>= 10 changes).
	struct PendingSubRegion {
		Int32_2 chunkPos;
		Packet::ChunkData header; // pre-filled, compressedData empty until ready
		std::future<std::vector<uint8_t>> data;
	};

	// Per-session queue of in-flight full-chunk serialization jobs.
	std::unordered_map<PlayerSessionMP*, std::vector<PendingChunk>> inFlight;

	// Per-session queue of in-flight sub-region compression jobs.
	// Drained in-order by flush() after the full-chunk queue.
	std::unordered_map<PlayerSessionMP*, std::vector<PendingSubRegion>> subRegionFlight;

	BS::thread_pool<> pool{ ThreadAmount::CHUNK_SENDER };

	// reuse chunk packets across clients for 1 tick.
	std::unordered_map<const Chunk*, std::shared_future<Packet::ChunkData>> tickPackets;

	void BeginTick() {
		tickPackets.clear();
	}

	void Cancel(PlayerSessionMP& _session, Int32_2 _p) {
		auto it = inFlight.find(&_session);
		if (it != inFlight.end())
			std::erase_if(it->second, [&](const PendingChunk& _pc) { return _pc.pos == _p; });
	}

	void Invalidate(const Chunk* _chunk) {
		tickPackets.erase(_chunk);
	}

	size_t Enqueue(PlayerSessionMP& _session, WorldManager& _world, int _batchSize = -1);

	void SendBlockUpdates(PlayerSessionMP& _session, const Int32_2& _chunk, const std::vector<PendingBlock>& _changes,
	                      std::shared_ptr<const Chunk> _chunkRef = nullptr);

	// Drains every job that is already done and writes the resulting
	// SetChunkVisibility + ChunkData packets to the session stream.
	// Jobs that aren't finished yet stay in the queue for the next Tick.
	void Flush(PlayerSessionMP& _session);

	// Remove all in-flight state for a disconnected session.
	void Remove(PlayerSessionMP& _session) {
		inFlight.erase(&_session);
		subRegionFlight.erase(&_session);
	}
};