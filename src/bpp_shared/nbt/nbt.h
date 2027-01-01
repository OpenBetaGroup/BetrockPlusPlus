/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

#pragma once
#include "helpers/endian_convert.h"
#include "nbt_tag.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct NBTwriter {
	size_t pos;
	NBTwriter() = default;
	NBTwriter(std::vector<uint8_t>& _out, Tag& _root);

	size_t WriteTag(std::vector<uint8_t>& _out, const Tag& _tag, const std::string& _name, const bool _payload,
	                const bool _dryRun = false);

	// Write helpers
	// Writes any trivially copyable value in big endian and advances pos.
	template <typename T>
	inline size_t WriteBE(std::vector<uint8_t>& _out, const T _v, const bool _dryRun = false) {
		if (!_dryRun) {
			const T be = ToBigEndian(_v);
			memcpy(_out.data() + pos, &be, sizeof(T));
			pos += sizeof(T);
		}
		return sizeof(T);
	}

	inline size_t WriteI8(std::vector<uint8_t>& _out, const int8_t _v, const bool _dryRun = false) {
		return WriteBE<int8_t>(_out, _v, _dryRun);
	}

	inline size_t WriteI16(std::vector<uint8_t>& _out, const int16_t _v, const bool _dryRun = false) {
		return WriteBE<int16_t>(_out, _v, _dryRun);
	}

	inline size_t WriteI32(std::vector<uint8_t>& _out, const int32_t _v, const bool _dryRun = false) {
		return WriteBE<int32_t>(_out, _v, _dryRun);
	}

	inline size_t WriteI64(std::vector<uint8_t>& _out, const int64_t _v, const bool _dryRun = false) {
		return WriteBE<int64_t>(_out, _v, _dryRun);
	}

	inline size_t WriteF32(std::vector<uint8_t>& _out, const float _v, const bool _dryRun = false) {
		return WriteBE<float>(_out, _v, _dryRun);
	}

	inline size_t WriteF64(std::vector<uint8_t>& _out, const double _v, const bool _dryRun = false) {
		return WriteBE<double>(_out, _v, _dryRun);
	}

	inline size_t WriteString(std::vector<uint8_t>& _out, const std::string& _s, const bool _dryRun = false) {
		if (_s.size() > UINT16_MAX)
			throw std::runtime_error("NBT: string too long");
		if (!_dryRun) {
			WriteI16(_out, int16_t(_s.size()));
			memcpy(_out.data() + pos, _s.data(), _s.size());
			pos += _s.size();
		}
		return sizeof(int16_t) + _s.size();
	}
};

struct NBTParser {
	uint8_t* data;
	size_t length;
	size_t pos;
	Tag root;

	NBTParser() = default;
	NBTParser(uint8_t* _pdata, size_t _plength);

	// Parse a tag, either with type and name bytes (parseTag) or just a payload (parsePayload)
	Tag ParsePayload(TagType _ptype, const std::string& _pname = "");

	// Parse a tag including its type byte and name
	Tag ParseTag();

	// Read helpers
	// Reads any trivially copyable value stored in big endian and advances pos.
	template <typename T>
	inline T ReadBE() {
		if (pos + sizeof(T) > length)
			throw std::runtime_error("NBT: unexpected end");
		T v;
		std::memcpy(&v, data + pos, sizeof(T));
		pos += sizeof(T);
		return FromBigEndian(v);
	}

	inline int8_t ReadI8() {
		return ReadBE<int8_t>();
	}
	inline int16_t ReadI16() {
		return ReadBE<int16_t>();
	}
	inline int32_t ReadI32() {
		return ReadBE<int32_t>();
	}
	inline int64_t ReadI64() {
		return ReadBE<int64_t>();
	}
	inline float ReadF32() {
		return ReadBE<float>();
	}
	inline double ReadF64() {
		return ReadBE<double>();
	}

	inline std::string ReadString() {
		uint16_t len = uint16_t(ReadI16());
		if (pos + len > length)
			throw std::runtime_error(std::format("NBT: string out of bounds ({}+{}/{})", pos, len, length));
		std::string s(reinterpret_cast<const char*>(data) + pos, len);
		pos += len;
		return s;
	}
};