/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#pragma once
#include "nbt/nbt_tag.h"
#include "numeric_structs.h"
#include "tile_entity_base.h"
#include <string>
#include <cstddef>

// Sign
struct TileEntitySign : TileEntity {
	// Vanilla clients disconnect/crash on longer lines (counted in UTF-16 units)
	static constexpr size_t K_MAX_LINE_LENGTH = 15;
	// Returns the line unchanged if valid, otherwise "!?" like the vanilla server
	static std::string SanitizeLine(const std::string& _line);
	std::string text1 = "";
	std::string text2 = "";
	std::string text3 = "";
	std::string text4 = "";
	TileEntitySign(Int3 _pPosition) : TileEntity(TileType::SIGN, _pPosition) {};

	Tag Serialize() override;
	void Deserialize(const Tag& _tag) override;
};
