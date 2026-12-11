/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include "logger.h"
#include "logstream.h"
#include <concepts>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

enum TagType : uint8_t {
	TAG_END,
	TAG_BYTE,
	TAG_SHORT,
	TAG_INT,
	TAG_LONG,
	TAG_FLOAT,
	TAG_DOUBLE,
	TAG_BYTEARRAY,
	TAG_STRING,
	TAG_LIST,
	TAG_COMPOUND,
	TAG_INTARRAY
};

// I hate forward declaration :p
struct Tag;

struct TagList {
	TagType type = TAG_END; // element type for TAG_LIST
	std::vector<Tag> entries;
};

typedef std::unordered_map<std::string, Tag> TagCompound;
typedef std::vector<int8_t> TagByteArray;
typedef std::vector<int32_t> TagIntArray;

struct Tag {
	TagType type = TAG_END;
	std::string name;

	// Leaf values
	// do this as a variant, since only a single one of these matters
	std::variant<
		int8_t,
		int16_t,
		int32_t, // Int
		int64_t, // Long
		float, // Float
		double, // Double
		std::string, // String
		TagByteArray, // Byte Array
		TagIntArray, // Int Array
		TagList, // List
		TagCompound // Compound
	> value;

	// Container values
	
	// Constructors
	Tag() {} // Use never, ideally.
	Tag(TagType _type, std::string _name = {}) {
		name = std::move(_name);
		type = _type;
		// Keep the variant in step with the type
		switch (type) {
		case TAG_END:
		case TAG_BYTE: value.emplace<int8_t>(); break;
		case TAG_SHORT: value.emplace<int16_t>(); break;
		case TAG_INT: value.emplace<int32_t>(); break;
		case TAG_LONG: value.emplace<int64_t>(); break;
		case TAG_FLOAT: value.emplace<float>(); break;
		case TAG_DOUBLE: value.emplace<double>(); break;
		case TAG_STRING: value.emplace<std::string>(); break;
		case TAG_BYTEARRAY: value.emplace<TagByteArray>(); break;
		case TAG_INTARRAY: value.emplace<TagIntArray>(); break;
		case TAG_LIST: value.emplace<TagList>(); break;
		case TAG_COMPOUND: value.emplace<TagCompound>(); break;
		}
	}
	// List init
	Tag(TagType _type, TagType _listType, std::string _name = {}) : type(_type), name(std::move(_name)) {
		if (_type != TAG_LIST)
			throw std::invalid_argument("Only TAG_LIST takes an element type");
		value.emplace<TagList>().type = _listType;
	}
	// Regular tag init
	Tag(bool _value, std::string _name = {})
		: type(TAG_BYTE), name(std::move(_name)), value(int8_t(_value)) {}
	Tag(int8_t _value, std::string _name = {})
		: type(TAG_BYTE), name(std::move(_name)), value(_value) {}
	Tag(int16_t _value, std::string _name = {})
		: type(TAG_SHORT), name(std::move(_name)), value(_value) {}
	Tag(int32_t _value, std::string _name = {})
		: type(TAG_INT), name(std::move(_name)), value(_value) {}
	Tag(int64_t _value, std::string _name = {})
		: type(TAG_LONG), name(std::move(_name)), value(_value) {}
	Tag(float _value, std::string _name = {})
		: type(TAG_FLOAT), name(std::move(_name)), value(_value) {}
	Tag(double _value, std::string _name = {})
		: type(TAG_DOUBLE), name(std::move(_name)), value(_value) {}
	Tag(std::string _value, std::string _name = {})
		: type(TAG_STRING), name(std::move(_name)), value(std::move(_value)) {}
	Tag(std::vector<int8_t> _value, std::string _name = {})
		: type(TAG_BYTEARRAY), name(std::move(_name)), value(std::move(_value)) {}
	Tag(std::vector<int32_t> _value, std::string _name = {})
		: type(TAG_INTARRAY), name(std::move(_name)), value(std::move(_value)) {}

	// NBT has no bool, it's a byte. A template so that string literals can't decay into it
	template <std::same_as<bool> T>
	Tag(T _value, std::string _name = {})
		: type(TAG_BYTE), name(std::move(_name)), value(int8_t(_value)) {}
	// Anything else would silently promote to TAG_INT, so make the caller pick a width
	template <typename T>
	    requires((std::is_arithmetic_v<T> && !std::same_as<T, bool>) ||
	             (std::is_enum_v<T> && !std::same_as<T, TagType>))
	Tag(T, std::string = {}) = delete;

	// Typed value setter
	void SetValue(bool _value)  { type = TAG_BYTE; value = int8_t(_value); }
	void SetValue(int8_t _value)  { type = TAG_BYTE; value = _value; }
	void SetValue(int16_t _value) { type = TAG_SHORT; value = _value; }
	void SetValue(int32_t _value) { type = TAG_INT; value = _value; }
	void SetValue(int64_t _value) { type = TAG_LONG; value = _value; }
	void SetValue(float _value)   { type = TAG_FLOAT; value = _value; }
	void SetValue(double _value)  { type = TAG_DOUBLE; value = _value; }
	void SetValue(const std::string& _value) { type = TAG_STRING; value = _value; }

	// Typed getters with default value if a tag isn't found/invalid
	bool GetBool(bool _default = false) const {
		if (type == TAG_END) return _default;
		Expect(TAG_BYTE);
		return (std::get<int8_t>(value) != 0);
	}
	int8_t GetByte(int8_t _default = 0) const {
		if (type == TAG_END) return _default;
		Expect(TAG_BYTE);
		return std::get<int8_t>(value);
	}
	int16_t GetShort(int16_t _default = 0) const {
		if (type == TAG_END) return _default;
		Expect(TAG_SHORT);
		return std::get<int16_t>(value);
	}
	int32_t GetInt(int32_t _default = 0) const {
		if (type == TAG_END) return _default;
		Expect(TAG_INT);
		return std::get<int32_t>(value);
	}
	int64_t GetLong(int64_t _default = 0) const {
		if (type == TAG_END) return _default;
		Expect(TAG_LONG);
		return std::get<int64_t>(value);
	}
	float GetFloat(float _default = 0.0f) const {
		if (type == TAG_END) return _default;
		Expect(TAG_FLOAT);
		return std::get<float>(value);
	}
	double GetDouble(double _default = 0.0) const {
		if (type == TAG_END) return _default;
		Expect(TAG_DOUBLE);
		return std::get<double>(value);
	}
	std::string GetString(std::string _default = {}) const {
		if (type == TAG_END) return _default;
		Expect(TAG_STRING);
		return std::get<std::string>(value);
	}
	// Mutable
	TagByteArray& GetByteArray() {
		Expect(TAG_BYTEARRAY);
		return std::get<TagByteArray>(value);
	}
	TagIntArray& GetIntArray() {
		Expect(TAG_INTARRAY);
		return std::get<TagIntArray>(value);
	}
	TagList& GetList() {
		Expect(TAG_LIST);
		return std::get<TagList>(value);
	}
	TagCompound& GetCompound() {
		Expect(TAG_COMPOUND);
		return std::get<TagCompound>(value);
	}
	// Immutable
	const TagByteArray& GetByteArray() const {
		Expect(TAG_BYTEARRAY);
		return std::get<TagByteArray>(value);
	}
	const TagIntArray& GetIntArray() const {
		Expect(TAG_INTARRAY);
		return std::get<TagIntArray>(value);
	}
	const TagList& GetList() const {
		Expect(TAG_LIST);
		return std::get<TagList>(value);
	}
	const TagCompound& GetCompound() const {
		Expect(TAG_COMPOUND);
		return std::get<TagCompound>(value);
	}

	// Compound lookup helpers
	bool Has(const std::string& _key) const {
		return GetCompound().contains(_key);
	}

	const Tag& Get(const std::string& _key) const {
		static const Tag missing(TAG_END);
		const auto& items = GetCompound();
		auto it = items.find(_key);
		return it == items.end() ? missing : it->second;
	}

	bool Matches(const Tag& _pattern) const {
		if (type != _pattern.type)
			return false;

		switch (type) {
		case TAG_END:
			return true;
		case TAG_BYTE:
			return GetByte() == _pattern.GetByte();
		case TAG_SHORT:
			return GetShort() == _pattern.GetShort();
		case TAG_INT:
			return GetInt() == _pattern.GetInt();
		case TAG_LONG:
			return GetLong() == _pattern.GetLong();
		case TAG_FLOAT:
			return GetFloat() == _pattern.GetFloat();
		case TAG_DOUBLE:
			return GetDouble() == _pattern.GetDouble();
		case TAG_STRING:
			return GetString() == _pattern.GetString();
		case TAG_BYTEARRAY:
			return GetByteArray() == _pattern.GetByteArray();
		case TAG_INTARRAY:
			return GetIntArray() == _pattern.GetIntArray();
		case TAG_COMPOUND: {
			const auto& patternCompound = _pattern.GetCompound();
			const auto& compound = GetCompound();
			for (const auto& [key, pattern] : patternCompound) {
				auto found = compound.find(key);
				if (found == compound.end() || !found->second.Matches(pattern))
					return false;
			}
			return true;
		}
		case TAG_LIST: {
			const auto& patternList = _pattern.GetList().entries;
			const auto& list = GetList().entries;
			if (patternList.empty())
				return list.empty();
			for (const auto& pattern : patternList) {
				bool found = false;

				for (const auto& actual : list) {
					if (actual.Matches(pattern)) {
						found = true;
						break;
					}
				}
				if (!found)
					return false;
			}
			return true;
		}
		}
		return false;
	}

private:
	void Expect(TagType _t) const {
		if (type != _t) {
			Logger::Error << "Unexpected NBT type in getter! '" << int(type) << "'. Expected: '" << int(_t) << "'\n";
			throw std::runtime_error("Unexpected NBT type!");
		}
	}
};