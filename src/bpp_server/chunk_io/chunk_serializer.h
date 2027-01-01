/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#pragma once
#include "chunk.h"
#include "constants.h"
#include "helpers/deflate_pool.h"
#include "subchunk.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace ChunkSerializer {

inline bool Deserialize(Chunk& _chunk, const std::vector<uint8_t>* _data, size_t _xmin = 0, size_t _xmax = CHUNK_WIDTH,
                        size_t _ymin = 0, size_t _ymax = CHUNK_HEIGHT, size_t _zmin = 0, size_t _zmax = CHUNK_WIDTH) {
	if (!_data || _xmin >= _xmax || _ymin >= _ymax || _zmin >= _zmax || _xmax > CHUNK_WIDTH || _ymax > CHUNK_HEIGHT ||
	    _zmax > CHUNK_WIDTH) {
		Logger::Warning << "Received chunk data with an invalid region!\n";
		return false;
	}

	const size_t sizeX = _xmax - _xmin;
	const size_t sizeY = _ymax - _ymin;
	const size_t sizeZ = _zmax - _zmin;

	const size_t blocks = sizeX * sizeY * sizeZ;
	const size_t nibbles = (blocks + 1) / 2;
	const size_t total = blocks + nibbles * 3;

	auto decompressed = Deflate::Decompress(Deflate::Format::Zlib, *_data, total);
	if (!decompressed.has_value()) {
		Logger::Warning << "Received malformed chunk data!\n";
		return false;
	}
	const auto& raw = decompressed.value();
	if (raw.size() < total) {
		Logger::Warning << "Received chunk data is too short (" << raw.size() << " of " << total << " bytes)!\n";
		return false;
	}

	// blocks -> meta -> blockLight -> skyLight
	const uint8_t* typeArray = raw.data();
	const uint8_t* metaArray = typeArray + blocks;
	const uint8_t* blockLight = metaArray + nibbles;
	const uint8_t* skyLight = blockLight + nibbles;

	for (size_t slabStart = _ymin; slabStart < _ymax;) {
		const size_t slabEnd = std::min<size_t>(_ymax, (slabStart | (SUB_CHUNK_SIZE - 1)) + 1);
		SubChunk& sub = _chunk.subChunks[slabStart >> 4];
		for (size_t x = _xmin; x < _xmax; x++) {
			for (size_t z = _zmin; z < _zmax; z++) {
				size_t i = ((x - _xmin) * sizeZ + (z - _zmin)) * sizeY + (slabStart - _ymin);
				for (size_t y = slabStart; y < slabEnd; y++, i++) {
					const size_t byte = i >> 1;
					const unsigned shift = (i & 1) ? 4u : 0u;
					const int local = SubChunk::LocalIndex({ uint8_t(x), uint8_t(y), uint8_t(z) });

					sub.SetBlockType(local, static_cast<BlockType>(typeArray[i]));
					sub.SetBlockMeta(local, uint8_t((metaArray[byte] >> shift) & 0x0Fu));
					sub.SetBlockLight(local, uint8_t((blockLight[byte] >> shift) & 0x0Fu));
					sub.SetSkyLight(local, uint8_t((skyLight[byte] >> shift) & 0x0Fu));
				}
			}
		}
		slabStart = slabEnd;
	}
	_chunk.isModified = true;
	_chunk.Compact();
	return true;
}

inline std::vector<uint8_t> Serialize(std::shared_ptr<Chunk> _chunk, size_t _xmin = 0, size_t _xmax = CHUNK_WIDTH,
                                      size_t _ymin = 0, size_t _ymax = CHUNK_HEIGHT, size_t _zmin = 0,
                                      size_t _zmax = CHUNK_WIDTH) {
	const size_t sizeX = _xmax - _xmin;
	const size_t sizeY = _ymax - _ymin;
	const size_t sizeZ = _zmax - _zmin;

	const size_t blocks = sizeX * sizeY * sizeZ;
	const size_t nibbles = (blocks + 1) / 2;
	const size_t total = blocks + nibbles * 3;

	// NOTE: This means each per-thread chunk serializer grows as big as its biggest allocation.
	// So for a long-running server, which gets abused to the max (via explosions, for example),
	// this'd be ~5MB in the worst case (128x128x128) per thread.
	// TODO: Maybe shrink these after a few ticks?
	// Most chunk serializations should only take a few KB on average!
	thread_local std::vector<uint8_t> raw;
	raw.assign(size_t(total), 0);
	uint8_t* typeArray = raw.data();
	uint8_t* metaArray = typeArray + blocks;
	uint8_t* blockLight = metaArray + nibbles;
	uint8_t* skyLight = blockLight + nibbles;

	auto packNibble = [](uint8_t& _byte, uint8_t _val, bool _high) {
		if (_high)
			_byte = uint8_t((_byte & 0x0F) | ((_val & 0x0F) << 4));
		else
			_byte = uint8_t((_byte & 0xF0) | (_val & 0x0F));
	};

	for (size_t slabStart = _ymin; slabStart < _ymax;) {
		const size_t slabEnd = std::min<size_t>(_ymax, (slabStart | (SUB_CHUNK_SIZE - 1)) + 1);
		const SubChunk& sub = _chunk->subChunks[slabStart >> 4];

		const SubChunk::BlockLayer* blockLayer = sub.blocks.get();
		const SubChunk::NibbleLayer* metaLayer = sub.meta.get();
		const SubChunk::NibbleLayer* blockLightLayer = sub.blockLight.get();
		const SubChunk::NibbleLayer* skyLightLayer = sub.skyLight.get();
		const uint8_t blockFill = uint8_t(sub.blockFill);
		const uint8_t metaFill = sub.metaFill;
		const uint8_t blockLightFill = sub.blockLightFill;
		const uint8_t skyLightFill = sub.skyLightFill;

		for (size_t x = _xmin; x < _xmax; x++) {
			for (size_t z = _zmin; z < _zmax; z++) {
				size_t i = ((x - _xmin) * sizeZ + (z - _zmin)) * sizeY + (slabStart - _ymin);
				for (size_t y = slabStart; y < slabEnd; y++, i++) {
					const int32_t idx = SubChunk::LocalIndex({ uint8_t(x), uint8_t(y), uint8_t(z) });
					typeArray[i] = blockLayer ? uint8_t(blockLayer->types[size_t(idx)]) : blockFill;
					// The buffer is zero-initialised, so a zero meta fill needs no write
					if (metaLayer)
						packNibble(metaArray[i >> 1], metaLayer->Get(idx), i & 1);
					else if (metaFill != 0)
						packNibble(metaArray[i >> 1], metaFill, i & 1);
					packNibble(blockLight[i >> 1], blockLightLayer ? blockLightLayer->Get(idx) : blockLightFill, i & 1);
					packNibble(skyLight[i >> 1], skyLightLayer ? skyLightLayer->Get(idx) : skyLightFill, i & 1);
				}
			}
		}
		slabStart = slabEnd;
	}

	return Deflate::Compress(Deflate::Format::Zlib, raw, 1);
}
} // namespace ChunkSerializer