/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 * 
*/

#pragma once
#include "../base_types.h"
#include "../enums/blocks.h"
#include "../enums/network/packet_data.h"
#include "direction.h"
#include <cstdint>

/**
 * @brief Turn a block meta value into an appropriate direction for the block
 * 
 * @param _type Block type
 * @param _meta Block meta value
 * @return Cardinal::Value 
 */
Cardinal::Value GetDirectionFromMeta(const BlockType _type, const uint8_t _meta);
BlockMeta GetMetaFromDirection(const BlockType _type, const Cardinal::Value _dir);
Cardinal::Value FaceDirectionToDirection(const PacketData::FaceDirection _face);
PacketData::FaceDirection DirectionToFaceDirection(const Cardinal::Value _dir);
Cardinal::Value FromPaintingDirectionToDirection(const PacketData::PaintingDirection _value);
PacketData::PaintingDirection FromDirectionToPaintingDirection(const Cardinal::Value _dir);