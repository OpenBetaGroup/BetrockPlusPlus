/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 * Copyright (c) 2026, Tad Walter <spacethaddeus@gmail.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

// WorldManager: reading and writing blocks, bulk fills, neighbour updates and held ("bleed") writes.

#include "world.h"
#include "blocks/block_behaviors.h"
#include "managers/redstone_manager.h"
#include <algorithm>
#include <initializer_list>

BlockType WorldManager::GetBlockId(Int3 _wpos) {
	if (!InBounds(_wpos.y))
		return BlockType::BLOCK_AIR;
	auto* chunk = GetChunkRaw({ _wpos.x >> 4, _wpos.z >> 4 });
	if (!IsChunkValid(chunk))
		return BlockType::BLOCK_AIR;
	return chunk->GetBlock({ uint8_t(_wpos.x & 15), uint8_t(_wpos.y), uint8_t(_wpos.z & 15) });
}

uint8_t WorldManager::GetMetadata(Int3 _wpos) {
	if (!InBounds(_wpos.y))
		return 0;
	auto* chunk = GetChunkRaw({ _wpos.x >> 4, _wpos.z >> 4 });
	if (!IsChunkValid(chunk))
		return 0;
	return chunk->GetMeta({ uint8_t(_wpos.x & 15), uint8_t(_wpos.y), uint8_t(_wpos.z & 15) });
}

bool WorldManager::IsBlockNormalCube(Int3 _wpos) {
	BlockType block = GetBlockId(_wpos);
	if (block == BlockType::BLOCK_AIR)
		return false;

	const auto& props = Blocks::blockProperties[block];
	return props.material.isSolid && props.material.isOpaque && props.isNormalCube;
}

uint8_t WorldManager::GetHeightValue(const Int2 _wpos) {
	auto* chunk = GetChunkRaw({ _wpos.x >> 4, _wpos.z >> 4 });
	if (!IsChunkValid(chunk))
		return 0;
	return chunk->GetHeightValue({ uint8_t(_wpos.x & 15), uint8_t(_wpos.z & 15) });
}

// TODO: Couldn't this use "GetHeightValue"/the heightmap?
// TODO: Make this subchunk aware to skip through there faster!
int WorldManager::FindTopSolidBlock(const Int2 _wpos) {
	auto* chunk = GetChunkRaw({ _wpos.x >> 4, _wpos.z >> 4 });
	if (!IsChunkValid(chunk))
		return -1;
	uint8_t lx = _wpos.x & 15;
	uint8_t lz = _wpos.z & 15;
	for (int y = CHUNK_HEIGHT - 1; y > 0; --y) {
		const BlockType block = chunk->GetBlock({ lx, uint8_t(y), lz });
		if (block == BlockType::BLOCK_AIR)
			continue;
		const Material& mat = Blocks::blockProperties[block].material;
		if (mat.isSolid || mat.isLiquid)
			return y + 1;
	}
	return -1;
}

BlockType WorldManager::GetFirstUncoveredBlock(int _wx, int _wz) {
	auto* chunk = GetChunkRaw({ _wx >> 4, _wz >> 4 });
	if (!IsChunkValid(chunk))
		return BlockType(-1);
	uint8_t lx = uint8_t(_wx & 15), lz = uint8_t(_wz & 15);
	uint8_t y = 63;
	while (y < 127 && chunk->GetBlock({ lx, uint8_t(y + 1), lz }) != BlockType::BLOCK_AIR)
		++y;
	return chunk->GetBlock({ lx, y, lz });
}

void WorldManager::SetMeta(const Int3 _wpos, const uint8_t _metadata, const bool _updateNeighbors) {
	if (!InBounds(_wpos.y))
		return;
	auto* chunk = GetChunkRaw({ _wpos.x >> 4, _wpos.z >> 4 });
	if (!IsChunkValid(chunk))
		return;
	UInt8_3 local{ uint8_t(_wpos.x & 15), uint8_t(_wpos.y), uint8_t(_wpos.z & 15) };
	auto oldMeta = chunk->GetMeta(local);
	auto blockId = chunk->GetBlock(local);
	chunk->SetMeta(local, _metadata);

	// Update our neighbors
	if (_updateNeighbors)
		NotifyNeighborsOfUpdate(_wpos, blockId);

	// Callback for the client and server to know about this block update
	if (onBlockUpdate && (oldMeta != _metadata && Blocks::blockProperties[blockId].notifySelfOnMetaChange))
		onBlockUpdate(PendingBlock{ .block{ chunk->GetBlock(local), _metadata },
		                            .blockPos{ _wpos.x, _wpos.y, _wpos.z },
		                            .light{ chunk->GetBlockLight(local), chunk->GetSkyLight(local) } },
		              chunk->cpos);
}

void WorldManager::SetBlockRaw(const Int3 _wpos, const BlockType _blockType, const uint8_t _metadata) {
	// Don't trigger any of the fancy stuff normal set block does, just replace this blocks id in the chunk array
	if (!InBounds(_wpos.y))
		return;
	auto* chunk = GetChunkRaw({ _wpos.x >> 4, _wpos.z >> 4 });
	if (!IsChunkValid(chunk))
		return;
	UInt8_3 local{ uint8_t(_wpos.x & 15), uint8_t(_wpos.y), uint8_t(_wpos.z & 15) };

	chunk->SetBlockRaw(local, _blockType);
	chunk->SetMetaRaw(local, _metadata);
	chunk->isModified = true;
}

void WorldManager::SetBlock(const Int3 _wpos, const BlockType _blockType, const uint8_t _metadata,
                            const bool _keepTileEntity, const bool _updateNeighbors) {
	if (!InBounds(_wpos.y))
		return;
	Int32_2 cp{ _wpos.x >> 4, _wpos.z >> 4 };
	auto* chunk = GetChunkRaw(cp);
	if (!IsChunkValid(chunk)) {
		// Target chunk isn't ready; hold the write and replay it once the chunk arrives.
		pendingBleedWrites[cp].push_back({ _wpos, Block{ _blockType, _metadata } });
		return;
	}

	// Get the local coordinates of this block within the chunk, and check what block we're replacing
	const UInt8_2 localXz{ uint8_t(_wpos.x & 15), uint8_t(_wpos.z & 15) };
	const UInt8_3 local{ localXz.x, uint8_t(_wpos.y), localXz.z };
	const auto oldBlock = chunk->GetBlock(local);
	const auto oldMeta = chunk->GetMeta(local);

	// If nothing changed dont do any updates
	if (oldBlock == _blockType && oldMeta == _metadata)
		return;

	// Making the assumption here that certain metadatas of
	// blocks don't have differing light properties
	const bool changesLighting =
	    (Blocks::blockProperties[_blockType].lightOpacity != Blocks::blockProperties[oldBlock].lightOpacity) ||
	    (Blocks::blockProperties[_blockType].lightEmission != Blocks::blockProperties[oldBlock].lightEmission);

	// Unlight before changing the block
	if (changesLighting) {
		lightManager->ScheduleUnlightUpdate({ _wpos.x, _wpos.y, _wpos.z }, LightType::Block, chunk->GetBlockLight(local));
		lightManager->ScheduleUnlightUpdate({ _wpos.x, _wpos.y, _wpos.z }, LightType::Sky, chunk->GetSkyLight(local));
	}

	// Then finally set the new block
	chunk->SetBlockRaw(local, _blockType);

	if (oldBlock != BLOCK_AIR && !_keepTileEntity) {
		if (auto function = Blocks::blockBehaviors[oldBlock].onBlockRemoval)
			function(*this, _wpos);
	}

	chunk->SetMetaRaw(local, _metadata);
	chunk->isModified = true;

	const Int3 pos = _wpos;
	const int oldHeight = chunk->GetHeightValue(localXz);

	// Placing opaque block; heightmap may rise
	if (changesLighting) {
		// Skip skylight if we have no sky
		int newHeight = 0;
		if (dimension->hasSky) {
			chunk->RelightColumn(localXz);
			newHeight = chunk->GetHeightValue(localXz);
			if (newHeight > oldHeight) {
				// Notify the BFS that all blocks from y down to oldHeight need updating
				for (int sy = oldHeight; sy <= newHeight; ++sy) {
					lightManager->ScheduleUnlightUpdate({ pos.x, sy, pos.z }, LightType::Sky, chunk->GetSkyLight({localXz.x, uint8_t(sy), localXz.z}));
				}
			} else if (newHeight < oldHeight) {
				// Height fell
				for (int sy = newHeight; sy < oldHeight; ++sy)
					lightManager->ScheduleLightUpdate({ pos.x, sy, pos.z }, LightType::Sky);
			}
		} else {
			chunk->GenerateHeightMapColumn(localXz, dimension->hasSky);
		}

		// Always re-evaluate the edited block and its 4 horizontal neighbours
		lightManager->ScheduleLightUpdate(pos, LightType::Block);

		if (dimension->hasSky) {
			lightManager->ScheduleLightUpdate(pos, LightType::Sky);
			int extendedBottom = std::min<int>(newHeight, oldHeight);
			while (extendedBottom > 0 &&
			       Blocks::blockProperties[chunk->GetBlock({ localXz.x, uint8_t(extendedBottom - 1), localXz.z })].lightOpacity ==
			           0)
				--extendedBottom;

			if (newHeight != oldHeight) {
				lightManager->ScheduleLightRegion({ pos.x - 1, extendedBottom, pos.z - 1 },
				                                  { pos.x + 1, std::max<int>(newHeight, oldHeight), pos.z + 1 },
				                                  LightType::Sky);
			}
		}
	} else {
		// So our heightmap doesn't go out of sync
		chunk->GenerateHeightMapColumn(localXz, dimension->hasSky);
	}

	// Remove any tile entities that exist at this spot
	if (!_keepTileEntity) {
		auto& tes = chunk->tileEntities;
		tes.erase(std::remove_if(tes.begin(), tes.end(),
		                         [&](const std::shared_ptr<TileEntity>& _te) { return _te && _te->position == _wpos; }),
		          tes.end());
	}

	// Call our on placed function
	if (_blockType != BLOCK_AIR) {
		// Java has this functionality in the chunk setters themselves, but
		// in my opinion that is stupid
		if (auto function = Blocks::blockBehaviors[_blockType].onBlockAdded)
			function(*this, _wpos);
	}

	// Update our neighbors
	if (_updateNeighbors)
		NotifyNeighborsOfUpdate(_wpos, _blockType);

	// Trigger redstone updates
	if ((RedstoneManager::CanTriggerRedstoneUpdate(_blockType) || RedstoneManager::CanTriggerRedstoneUpdate(oldBlock)) &&
	    _updateNeighbors) {
		if (frozen && !replayingDeferred)
			deferredUpdates.push_back({ DeferredUpdateType::Redstone, _wpos, _blockType, oldBlock });
		else
			RedstoneManager::TriggerRedstoneUpdate(*this, _wpos, _blockType, oldBlock);
	}

	// Callback for the client and server to know about this block update
	const auto newBlock = chunk->GetBlock(local);
	const auto newMeta = chunk->GetMeta(local);
	if (onBlockUpdate &&
	    (oldBlock != newBlock || (oldMeta != newMeta && Blocks::blockProperties[newBlock].notifySelfOnMetaChange)))
		onBlockUpdate(PendingBlock{ .block{ newBlock, newMeta },
		                            .blockPos{ _wpos.x, _wpos.y, _wpos.z },
		                            .light{ chunk->GetBlockLight(local), chunk->GetSkyLight(local) } },
		              chunk->cpos);
}

void WorldManager::NotifyNeighborsOfUpdate(Int3 _globalPos, BlockType _blockId) {
	if (frozen && !replayingDeferred) {
		deferredUpdates.push_back({ DeferredUpdateType::Neighbors, _globalPos, _blockId, BLOCK_AIR });
		return;
	}
	// Update our six neighbors.
	const Cardinal::Value dirs[6] = { Cardinal::Value::West, Cardinal::Value::East,  Cardinal::Value::Down,
		                              Cardinal::Value::Up,   Cardinal::Value::North, Cardinal::Value::South };

	for (auto dir : dirs) {
		Int3 newPos = _globalPos.WithOffset(dir);
		auto block = GetBlockId(newPos);
		if (auto updateFunction = Blocks::blockBehaviors[block].onNeighborBlockChange)
			updateFunction(*this, newPos, _blockId);
	}
}

void WorldManager::NotifyRegionChanged(Chunk& _chunk, Int3 _localMin, Int3 _localMax) {
	if (!onBlockUpdate)
		return;

	std::vector<Int3> picked;
	auto add = [&](int _x, int _y, int _z) {
		for (const auto& p : picked)
			if (p.x == _x && p.y == _y && p.z == _z)
				return;
		picked.push_back({ _x, _y, _z });
	};
	for (int y : { _localMin.y, _localMax.y })
		for (int z : { _localMin.z, _localMax.z })
			for (int x : { _localMin.x, _localMax.x })
				add(x, y, z);
	for (int y = _localMin.y; y <= _localMax.y && picked.size() < 10; y++)
		for (int z = _localMin.z; z <= _localMax.z && picked.size() < 10; z++)
			for (int x = _localMin.x; x <= _localMax.x && picked.size() < 10; x++)
				add(x, y, z);

	for (const auto& p : picked) {
		const UInt8_3 local{ uint8_t(p.x), uint8_t(p.y), uint8_t(p.z) };
		onBlockUpdate(PendingBlock{ .block{ _chunk.GetBlock(local), _chunk.GetMeta(local) },
		                            .blockPos{ _chunk.cpos.x * CHUNK_WIDTH + p.x, p.y,
		                                       _chunk.cpos.z * CHUNK_WIDTH + p.z },
		                            .light{ _chunk.GetBlockLight(local), _chunk.GetSkyLight(local) } },
		              _chunk.cpos);
	}
}

void WorldManager::FillVolume(Int3 _posA, Int3 _posB, BlockType _type, uint8_t _meta) {
	const Int3 mn{ std::min<int>(_posA.x, _posB.x), std::max<int>(std::min<int>(_posA.y, _posB.y), 0),
		           std::min<int>(_posA.z, _posB.z) };
	const Int3 mx{ std::max<int>(_posA.x, _posB.x), std::min<int>(std::max<int>(_posA.y, _posB.y), CHUNK_HEIGHT - 1),
		           std::max<int>(_posA.z, _posB.z) };
	if (mn.y > mx.y)
		return;

	// Not worth the bulk path, and this keeps neighbor updates, block callbacks and lighting exact
	constexpr int64_t SMALL_FILL_VOLUME = 64;
	const int64_t volume = int64_t(mx.x - mn.x + 1) * (mx.y - mn.y + 1) * (mx.z - mn.z + 1);
	if (volume <= SMALL_FILL_VOLUME) {
		for (int y = mn.y; y <= mx.y; y++)
			for (int z = mn.z; z <= mx.z; z++)
				for (int x = mn.x; x <= mx.x; x++)
					SetBlock({ x, y, z }, _type, _meta);
		return;
	}

	const uint8_t emission = uint8_t(Blocks::blockProperties[_type].lightEmission);

	for (int cx = mn.x >> 4; cx <= (mx.x >> 4); cx++) {
		for (int cz = mn.z >> 4; cz <= (mx.z >> 4); cz++) {
			Chunk* chunk = GetChunkRaw({ cx, cz });
			if (!IsChunkValid(chunk))
				continue;

			// This chunk's share of the box, chunk-local and inclusive
			const int baseX = cx * CHUNK_WIDTH, baseZ = cz * CHUNK_WIDTH;
			const int x0 = std::max<int>(mn.x, baseX) - baseX;
			const int x1 = std::min<int>(mx.x, baseX + CHUNK_WIDTH - 1) - baseX;
			const int z0 = std::max<int>(mn.z, baseZ) - baseZ;
			const int z1 = std::min<int>(mx.z, baseZ + CHUNK_WIDTH - 1) - baseZ;

			// Blocks
			if (x0 == 0 && x1 == CHUNK_WIDTH - 1 && z0 == 0 && z1 == CHUNK_WIDTH - 1)
				chunk->FillSlices(mn.y, mx.y, _type, _meta);
			else if (x0 == x1 && z0 == z1)
				chunk->FillColumn(uint8_t(mn.y), uint8_t(mx.y), { uint8_t(x0), uint8_t(z0) }, _type, _meta);
			else
				chunk->FillRegion({ uint8_t(x0), uint8_t(mn.y), uint8_t(z0) }, { uint8_t(x1), uint8_t(mx.y), uint8_t(z1) }, _type, _meta);

			// Tile entities in the box no longer have a block, same as SetBlock without _keepTileEntity
			auto& tes = chunk->tileEntities;
			tes.erase(std::remove_if(tes.begin(), tes.end(),
			                         [&](const std::shared_ptr<TileEntity>& _te) {
				                         return _te && _te->position.x >= mn.x && _te->position.x <= mx.x &&
				                                _te->position.y >= mn.y && _te->position.y <= mx.y &&
				                                _te->position.z >= mn.z && _te->position.z <= mx.z &&
				                                (_te->position.x >> 4) == cx && (_te->position.z >> 4) == cz;
			                         }),
			          tes.end());

			// Light. Whatever was in the box before is meaningless now, so set what the new block implies
			chunk->FillBlockLightRegion({ x0, mn.y, z0 }, { x1, mx.y, z1 }, emission);
			for (int x = x0; x <= x1; x++)
				for (int z = z0; z <= z1; z++)
					chunk->RecalculateSkyLightColumn({ uint8_t(x), uint8_t(z) });
			chunk->Compact();
			chunk->isModified = true;

			// Let the light engine fix up whatever borders the fill. Faces between two chunks that are both
			// part of the fill are skipped, those are filled anyway.
			auto scheduleBoth = [&](Int3 _a, Int3 _b) {
				lightManager->ScheduleLightRegion(_a, _b, LightType::Sky);
				lightManager->ScheduleLightRegion(_a, _b, LightType::Block);
			};
			const int wx0 = baseX + x0, wx1 = baseX + x1, wz0 = baseZ + z0, wz1 = baseZ + z1;
			if (wx0 == mn.x)
				scheduleBoth({ wx0 - 1, mn.y, wz0 }, { wx0 - 1, mx.y, wz1 });
			if (wx1 == mx.x)
				scheduleBoth({ wx1 + 1, mn.y, wz0 }, { wx1 + 1, mx.y, wz1 });
			if (wz0 == mn.z)
				scheduleBoth({ wx0, mn.y, wz0 - 1 }, { wx1, mx.y, wz0 - 1 });
			if (wz1 == mx.z)
				scheduleBoth({ wx0, mn.y, wz1 + 1 }, { wx1, mx.y, wz1 + 1 });
			if (mx.y + 1 < CHUNK_HEIGHT)
				scheduleBoth({ wx0, mx.y + 1, wz0 }, { wx1, mx.y + 1, wz1 });
			if (mn.y > 0)
				scheduleBoth({ wx0, mn.y - 1, wz0 }, { wx1, mn.y - 1, wz1 });

			// Sky light can change anywhere in the column, so resend the full height
			NotifyRegionChanged(*chunk, { x0, 0, z0 }, { x1, CHUNK_HEIGHT - 1, z1 });
		}
	}
}

bool WorldManager::RewriteChunk(Int32_2 _cpos, const std::function<Block(UInt8_3, Block)>& _rewrite) {
	Chunk* chunk = GetChunkRaw(_cpos);
	if (!IsChunkValid(chunk) || (chunkPipeline && chunkPipeline->IsBusy(_cpos)))
		return false;

	std::erase_if(chunk->tileEntities, [&](const std::shared_ptr<TileEntity>& _te) {
		if (!_te || !InBounds(_te->position.y))
			return false;
		const UInt8_3 local{ uint8_t(_te->position.x & 15), uint8_t(_te->position.y), uint8_t(_te->position.z & 15) };
		const Block oldBlock{ chunk->GetBlock(local), chunk->GetMeta(local) };
		return _rewrite(local, oldBlock).type != oldBlock.type;
	});

	const int baseX = _cpos.x * CHUNK_WIDTH, baseZ = _cpos.z * CHUNK_WIDTH;
	for (int y = 0; y < CHUNK_HEIGHT; y++) {
		for (int z = 0; z < CHUNK_WIDTH; z++) {
			for (int x = 0; x < CHUNK_WIDTH; x++) {
				const UInt8_3 local{ uint8_t(x), uint8_t(y), uint8_t(z) };
				const Block oldBlock{ chunk->GetBlock(local), chunk->GetMeta(local) };
				const Block newBlock = _rewrite(local, oldBlock);

				const auto& oldProps = Blocks::blockProperties[oldBlock.type];
				const auto& newProps = Blocks::blockProperties[newBlock.type];
				if (oldProps.lightOpacity != newProps.lightOpacity || oldProps.lightEmission != newProps.lightEmission) {
					const Int3 wpos{ baseX + x, y, baseZ + z };
					lightManager->ScheduleUnlightUpdate(wpos, LightType::Block, chunk->GetBlockLight(local));
					lightManager->ScheduleUnlightUpdate(wpos, LightType::Sky, chunk->GetSkyLight(local));
				}

				chunk->SetBlockRaw(local, newBlock.type);
				chunk->SetMetaRaw(local, newBlock.data);
			}
		}
	}
	chunk->GenerateHeightMap(dimension->hasSky);
	chunk->Compact();
	chunk->isModified = true;

	for (int y = 0; y < CHUNK_HEIGHT; y += SUB_CHUNK_SIZE) {
		const Int3 lightMin{ baseX - 1, y, baseZ - 1 };
		const Int3 lightMax{ baseX + CHUNK_WIDTH, y + SUB_CHUNK_SIZE - 1, baseZ + CHUNK_WIDTH };
		lightManager->ScheduleLightRegion(lightMin, lightMax, LightType::Sky);
		lightManager->ScheduleLightRegion(lightMin, lightMax, LightType::Block);
	}

	NotifyRegionChanged(*chunk, { 0, 0, 0 }, { CHUNK_WIDTH - 1, CHUNK_HEIGHT - 1, CHUNK_WIDTH - 1 });
	return true;
}

void WorldManager::ReplayBleedWrites(Int32_2 _cpos) {
	auto it = pendingBleedWrites.find(_cpos);
	if (it == pendingBleedWrites.end())
		return;
	// Take the list out first: SetBlock may add new held writes (for other chunks) while we replay
	auto writes = std::move(it->second);
	pendingBleedWrites.erase(it);
	for (auto& [wpos, block] : writes)
		SetBlock(wpos, block.type, block.data);
}

void WorldManager::FlushBleedWrites() {
	// Collect first: replaying calls SetBlock, which can insert into the map and invalidate iterators
	std::vector<Int32_2> ready;
	for (const auto& [cpos, writes] : pendingBleedWrites) {
		auto* target = GetChunkRaw(cpos);
		if (IsChunkValid(target) && !target->inUse.load())
			ready.push_back(cpos);
	}
	for (const auto& cpos : ready)
		ReplayBleedWrites(cpos);
}
