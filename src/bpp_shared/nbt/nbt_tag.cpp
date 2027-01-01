/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include "nbt_tag.h"

Tag::Tag() = default;
Tag::Tag(const Tag&) = default;
Tag::Tag(Tag&&) noexcept = default;
Tag& Tag::operator=(const Tag&) = default;
Tag& Tag::operator=(Tag&&) noexcept = default;
Tag::~Tag() = default;

Tag::Tag(TagType _type, std::string _name) {
	name = std::move(_name);
	// Keep the variant in step with the type
	switch (_type) {
	case TAG_END:
		value.emplace<std::monostate>();
		break;
	case TAG_BYTE:
		value.emplace<int8_t>();
		break;
	case TAG_SHORT:
		value.emplace<int16_t>();
		break;
	case TAG_INT:
		value.emplace<int32_t>();
		break;
	case TAG_LONG:
		value.emplace<int64_t>();
		break;
	case TAG_FLOAT:
		value.emplace<float>();
		break;
	case TAG_DOUBLE:
		value.emplace<double>();
		break;
	case TAG_STRING:
		value.emplace<std::string>();
		break;
	case TAG_BYTEARRAY:
		value.emplace<TagByteArray>();
		break;
	case TAG_INTARRAY:
		value.emplace<TagIntArray>();
		break;
	case TAG_LIST:
		value.emplace<TagList>();
		break;
	case TAG_COMPOUND:
		value.emplace<TagCompound>();
		break;
	}
}

Tag::Tag(TagType _type, TagType _listType, std::string _name) : name(std::move(_name)) {
	if (_type != TAG_LIST)
		throw std::invalid_argument("Only TAG_LIST takes an element type");
	value.emplace<TagList>().type = _listType;
}

Tag::Tag(bool _value, std::string _name) : name(std::move(_name)), value(int8_t(_value)) {}

Tag::Tag(int8_t _value, std::string _name) : name(std::move(_name)), value(_value) {}

Tag::Tag(int16_t _value, std::string _name) : name(std::move(_name)), value(_value) {}

Tag::Tag(int32_t _value, std::string _name) : name(std::move(_name)), value(_value) {}

Tag::Tag(int64_t _value, std::string _name) : name(std::move(_name)), value(_value) {}

Tag::Tag(float _value, std::string _name) : name(std::move(_name)), value(_value) {}

Tag::Tag(double _value, std::string _name) : name(std::move(_name)), value(_value) {}

Tag::Tag(std::string _value, std::string _name) : name(std::move(_name)), value(std::move(_value)) {}

Tag::Tag(std::vector<int8_t> _value, std::string _name) : name(std::move(_name)), value(std::move(_value)) {}

Tag::Tag(std::vector<int32_t> _value, std::string _name) : name(std::move(_name)), value(std::move(_value)) {}

void Tag::SetValue(bool _value) {
	value = int8_t(_value);
}

void Tag::SetValue(int8_t _value) {
	value = _value;
}

void Tag::SetValue(int16_t _value) {
	value = _value;
}

void Tag::SetValue(int32_t _value) {
	value = _value;
}

void Tag::SetValue(int64_t _value) {
	value = _value;
}

void Tag::SetValue(float _value) {
	value = _value;
}

void Tag::SetValue(double _value) {
	value = _value;
}

void Tag::SetValue(std::string _value) {
	value = std::move(_value);
}

const Tag& Tag::Get(const std::string& _key) const {
	static const Tag missing(TAG_END);
	const auto& items = GetCompound();
	auto it = items.find(_key);
	return it == items.end() ? missing : it->second;
}

Tag& Tag::Set(const std::string& _key, Tag _value) {
	auto& items = GetCompound();
	_value.name = _key;
	items.insert_or_assign(_key, std::move(_value));
	return items[_key];
}

bool Tag::Matches(const Tag& _pattern) const {
	if (GetType() != _pattern.GetType())
		return false;

	switch (GetType()) {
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

void Tag::Expect(TagType _t) const {
	if (GetType() != _t) {
		Logger::Error << "Unexpected NBT type in getter! '" << int(GetType()) << "'. Expected: '" << int(_t) << "'\n";
		throw std::runtime_error("Unexpected NBT type!");
	}
}
