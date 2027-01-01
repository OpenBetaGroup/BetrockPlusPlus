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
	std::string name;

	// Leaf values
	// do this as a variant, since only a single one of these matters
	std::variant<
		std::monostate, // End
		int8_t, // Byte
		int16_t, // Short
		int32_t, // Int
		int64_t, // Long
		float, // Float
		double, // Double
		TagByteArray, // Byte Array
		std::string, // String
		TagList, // List
		TagCompound, // Compound
		TagIntArray // Int Array
	> value;

	// Container values
	
	// Constructors
	Tag(); // Use never, ideally.
	// Defined in nbt_tag.cpp so the variant's copy/move/destroy code is only compiled once
	Tag(const Tag&);
	Tag(Tag&&) noexcept;
	Tag& operator=(const Tag&);
	Tag& operator=(Tag&&) noexcept;
	~Tag();
	Tag(TagType _type, std::string _name = {});
	// List init
	Tag(TagType _type, TagType _listType, std::string _name = {});
	// Regular tag init
	Tag(bool _value, std::string _name = {});
	Tag(int8_t _value, std::string _name = {});
	Tag(int16_t _value, std::string _name = {});
	Tag(int32_t _value, std::string _name = {});
	Tag(int64_t _value, std::string _name = {});
	Tag(float _value, std::string _name = {});
	Tag(double _value, std::string _name = {});
	Tag(std::string _value, std::string _name = {});
	Tag(std::vector<int8_t> _value, std::string _name = {});
	Tag(std::vector<int32_t> _value, std::string _name = {});

	// NBT has no bool, it's a byte. A template so that string literals can't decay into it
	template <std::same_as<bool> T>
	Tag(T _value, std::string _name = {})
		: name(std::move(_name)), value(int8_t(_value)) {}
	// Anything else would silently promote to TAG_INT, so make the caller pick a width
	template <typename T>
	    requires((std::is_arithmetic_v<T> && !std::same_as<T, bool>) ||
	             (std::is_enum_v<T> && !std::same_as<T, TagType>))
	Tag(T, std::string = {}) = delete;

	// Typed value setter
	void SetValue(bool _value);
	void SetValue(int8_t _value);
	void SetValue(int16_t _value);
	void SetValue(int32_t _value);
	void SetValue(int64_t _value);
	void SetValue(float _value);
	void SetValue(double _value);
	void SetValue(std::string _value);

	bool IsMissing() const {
		return std::holds_alternative<std::monostate>(value);
	}

	// Strict, typed getters with default value if a tag isn't found/invalid
	bool GetBool() const { Expect(TAG_BYTE); return std::get<int8_t>(value) != 0; }
	int8_t GetByte() const { Expect(TAG_BYTE); return std::get<int8_t>(value); }
	int16_t GetShort() const { Expect(TAG_SHORT); return std::get<int16_t>(value); }
	int32_t GetInt() const { Expect(TAG_INT); return std::get<int32_t>(value); }
	int64_t GetLong() const { Expect(TAG_LONG); return std::get<int64_t>(value); }
	float GetFloat() const { Expect(TAG_FLOAT); return std::get<float>(value); }
	double GetDouble() const { Expect(TAG_DOUBLE); return std::get<double>(value); }
	const std::string& GetString() const { Expect(TAG_STRING); return std::get<std::string>(value); }

	// Lenient, typed getters with default value if a tag isn't found/invalid
	bool GetBool(bool _default) const { return IsMissing() ? _default : GetBool(); }
	int8_t GetByte(int8_t _default) const { return IsMissing() ? _default : GetByte(); }
	int16_t GetShort(int16_t _default) const { return IsMissing() ? _default : GetShort(); }
	int32_t GetInt(int32_t _default) const { return IsMissing() ? _default : GetInt(); }
	int64_t GetLong(int64_t _default) const { return IsMissing() ? _default : GetLong(); }
	float GetFloat(float _default) const { return IsMissing() ? _default : GetFloat(); }
	double GetDouble(double _default) const { return IsMissing() ? _default : GetDouble(); }
	std::string GetString(std::string _default) const { return IsMissing() ? std::move(_default) : GetString(); }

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

	TagType GetType() const {
		return static_cast<TagType>(value.index());
	}

	// Compound lookup helpers
	bool Has(const std::string& _key) const {
		return GetCompound().contains(_key);
	}

	const Tag& Get(const std::string& _key) const;
	
	Tag& Set(const std::string& _key, Tag _value);

	bool Matches(const Tag& _pattern) const;

private:
	void Expect(TagType _t) const;
};

// Ensures that std::variant and our TagType enum match up
static_assert(std::is_same_v<std::variant_alternative_t<TAG_END, decltype(Tag::value)>, std::monostate>);
static_assert(std::is_same_v<std::variant_alternative_t<TAG_BYTE, decltype(Tag::value)>, int8_t>);
static_assert(std::is_same_v<std::variant_alternative_t<TAG_SHORT, decltype(Tag::value)>, int16_t>);
static_assert(std::is_same_v<std::variant_alternative_t<TAG_INT, decltype(Tag::value)>, int32_t>);
static_assert(std::is_same_v<std::variant_alternative_t<TAG_LONG, decltype(Tag::value)>, int64_t>);
static_assert(std::is_same_v<std::variant_alternative_t<TAG_FLOAT, decltype(Tag::value)>, float>);
static_assert(std::is_same_v<std::variant_alternative_t<TAG_DOUBLE, decltype(Tag::value)>, double>);
static_assert(std::is_same_v<std::variant_alternative_t<TAG_BYTEARRAY, decltype(Tag::value)>, TagByteArray>);
static_assert(std::is_same_v<std::variant_alternative_t<TAG_STRING, decltype(Tag::value)>, std::string>);
static_assert(std::is_same_v<std::variant_alternative_t<TAG_LIST, decltype(Tag::value)>, TagList>);
static_assert(std::is_same_v<std::variant_alternative_t<TAG_COMPOUND, decltype(Tag::value)>, TagCompound>);
static_assert(std::is_same_v<std::variant_alternative_t<TAG_INTARRAY, decltype(Tag::value)>, TagIntArray>);
