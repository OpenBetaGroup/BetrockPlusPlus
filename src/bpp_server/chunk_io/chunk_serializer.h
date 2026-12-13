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
	// Adds the data to the passed in chunk
	// Call chunk.Clear() for a fresh chunk, or if you don't want overlapping data
	inline void Deserialize(Chunk& _chunk, std::vector<uint8_t>* _data, uint8_t _xmin = 0, uint8_t _xmax = CHUNK_WIDTH,
							uint8_t _ymin = 0, uint8_t _ymax = CHUNK_HEIGHT, uint8_t _zmin = 0, uint8_t _zmax = CHUNK_WIDTH) {
		auto decompressed = Deflate::Decompress(Deflate::Format::Zlib, *_data, _data->size() * 1.98);

		if (!decompressed.has_value()) {
			Logger::Warning << "Recieved malformed chunk data in deserializer!\n";
		    return;
		}

		// Get sizes
		const uint8_t sizeX = _xmax - _xmin;
		const uint8_t sizeY = _ymax - _ymin;
		const uint8_t sizeZ = _zmax - _zmin;

		const size_t blocks = sizeX * sizeY * sizeZ;
		const size_t nibbles = (blocks + 1) / 2;
		const size_t total = blocks + nibbles * 3;

		// The order of the bytes is a little bit confusing..
		// blocks bytes worth of block id's, followed by metadata which is length nibbles
		// Then that is followed by block light which is length nibbles, and sky light which is length nibbles
		// ends up looking like:
		// blocks -> meta -> blockLight -> skyLight
		// NOTE: Nibble size is even
		auto& raw = decompressed.value();
		uint8_t* blockData = raw.data();
		uint8_t* metaData = blockData + blocks;
		uint8_t* blockLight = metaData + nibbles;
		uint8_t* skyLight = blockLight + nibbles;

		auto unpackNibble = [](uint8_t& _byte, bool _high) -> uint8_t {
			if (_high)
				return (_byte >> 4) & 0x0Fu;
			return _byte & 0x0Fu;
		};

		size_t i = 0;
		for (uint8_t x = _xmin; x < _xmax; x++) {
			for (uint8_t z = _zmin; z < _zmax; z++) {
				for (uint8_t y = _ymin; y < _ymax; y++) {
					UInt8_3 bpos = { x, y, z };
					size_t nibbleIndex = i / 2;
					bool isHigh = nibbleIndex & 2;

					uint8_t meta = unpackNibble(metaData[nibbleIndex], isHigh);
					uint8_t bLight = unpackNibble(blockLight[nibbleIndex], isHigh);
					uint8_t sLight = unpackNibble(skyLight[nibbleIndex], isHigh);
				    _chunk.SetBlock(bpos, static_cast<BlockType>(blockData[i]));
					_chunk.SetMeta(bpos, meta);
					_chunk.SetBlockLight(bpos, bLight);
					_chunk.SetSkyLight(bpos, sLight);

					i++;
				}
			}
		}
		_chunk.Compact();
	}

	inline std::vector<uint8_t> Serialize(const Chunk& _chunk, uint8_t _xmin = 0, uint8_t _xmax = CHUNK_WIDTH,
                                          uint8_t _ymin = 0, uint8_t _ymax = CHUNK_HEIGHT, uint8_t _zmin = 0,
                                          uint8_t _zmax = CHUNK_WIDTH) {
		const uint8_t sizeX = _xmax - _xmin;
		const uint8_t sizeY = _ymax - _ymin;
		const uint8_t sizeZ = _zmax - _zmin;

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
		uint8_t* blockData = raw.data();
		uint8_t* metaData = blockData + blocks;
		uint8_t* blockLight = metaData + nibbles;
		uint8_t* skyLight = blockLight + nibbles;

		auto packNibble = [](uint8_t& _byte, uint8_t _val, bool _high) {
			if (_high)
				_byte = uint8_t((_byte & 0x0F) | ((_val & 0x0F) << 4));
			else
				_byte = uint8_t((_byte & 0xF0) | (_val & 0x0F));
		};

		int32_t i = 0;
		for (uint8_t x = _xmin; x < _xmax; x++) {
			for (uint8_t z = _zmin; z < _zmax; z++) {
				for (uint8_t y = _ymin; y < _ymax;) {
					const int32_t slabEnd = std::min<int>(_ymax, (y | (SUB_CHUNK_SIZE - 1)) + 1);
					const SubChunk& sub = _chunk.subChunks[size_t(y >> 4)];

					const SubChunk::BlockLayer* blockLayer = sub.blocks.get();
					const SubChunk::NibbleLayer* metaLayer = sub.meta.get();
					const SubChunk::NibbleLayer* blockLightLayer = sub.blockLight.get();
					const SubChunk::NibbleLayer* skyLightLayer = sub.skyLight.get();
					const uint8_t blockFill = uint8_t(sub.blockFill);
					const uint8_t metaFill = sub.metaFill;
					const uint8_t blockLightFill = sub.blockLightFill;
					const uint8_t skyLightFill = sub.skyLightFill;

					for (; y < slabEnd; y++, i++) {
						const int32_t idx = SubChunk::LocalIndex({ x, y, z });
						blockData[i] = blockLayer ? uint8_t(blockLayer->types[size_t(idx)]) : blockFill;
						// The buffer is zero-initialised, so a zero meta fill needs no write
						if (metaLayer)
							packNibble(metaData[i >> 1], metaLayer->Get(idx), i & 1);
						else if (metaFill != 0)
							packNibble(metaData[i >> 1], metaFill, i & 1);
						packNibble(blockLight[i >> 1], blockLightLayer ? blockLightLayer->Get(idx) : blockLightFill, i & 1);
						packNibble(skyLight[i >> 1], skyLightLayer ? skyLightLayer->Get(idx) : skyLightFill, i & 1);
					}
				}
			}
		}

		return Deflate::Compress(Deflate::Format::Zlib, raw, 1);
	}
} // namespace ChunkSerializer