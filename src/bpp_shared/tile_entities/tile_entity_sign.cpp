/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#include "tile_entity_sign.h"
#include "ucs2.h"
#include "tile_entity_base.h"
#include <unordered_map>

std::string TileEntitySign::SanitizeLine(const std::string& _line) {
	return ToUCS2(_line).size() > K_MAX_LINE_LENGTH ? "!?" : _line;
}

void TileEntitySign::Deserialize(const Tag& _tag) {
	if (_tag.Has("Text1"))
		this->text1 = SanitizeLine(_tag.Get("Text1").GetString());
	if (_tag.Has("Text2"))
		this->text2 = SanitizeLine(_tag.Get("Text2").GetString());
	if (_tag.Has("Text3"))
		this->text3 = SanitizeLine(_tag.Get("Text3").GetString());
	if (_tag.Has("Text4"))
		this->text4 = SanitizeLine(_tag.Get("Text4").GetString());
}

Tag TileEntitySign::Serialize() {
	auto root = TileEntity::Serialize();

	root.Set("Text1", Tag(text1));
	root.Set("Text2", Tag(text2));
	root.Set("Text3", Tag(text3));
	root.Set("Text4", Tag(text4));

	return root;
}
