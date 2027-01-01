/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include "nbt.h"

NBTwriter::NBTwriter(std::vector<uint8_t>& _out, Tag& _root) : pos(0) {
	// root should be a TAG_Compound with whatever name you want (usually "")
	// writeTag handles type byte + name + payload + TAG_END automatically
	_out.resize(WriteTag(_out, _root, _root.name, false, true));
	WriteTag(_out, _root, _root.name, false, false);
}

size_t NBTwriter::WriteTag(std::vector<uint8_t>& _out, const Tag& _tag, const std::string& _name, const bool _payload,
                           const bool _dryRun) {
	size_t size = 0;

	if (!_payload) {
		size += sizeof(uint8_t);
		if (!_dryRun)
			_out[pos++] = (uint8_t(_tag.GetType()));
	}
	if (!_payload && _tag.GetType() != TAG_END)
		size += WriteString(_out, _name, _dryRun);

	switch (_tag.GetType()) {
	case TAG_END:
		break;
	case TAG_BYTE:
		size += WriteI8(_out, _tag.GetByte(), _dryRun);
		break;
	case TAG_SHORT:
		size += WriteI16(_out, _tag.GetShort(), _dryRun);
		break;
	case TAG_INT:
		size += WriteI32(_out, _tag.GetInt(), _dryRun);
		break;
	case TAG_LONG:
		size += WriteI64(_out, _tag.GetLong(), _dryRun);
		break;
	case TAG_FLOAT:
		size += WriteF32(_out, _tag.GetFloat(), _dryRun);
		break;
	case TAG_DOUBLE:
		size += WriteF64(_out, _tag.GetDouble(), _dryRun);
		break;
	case TAG_STRING:
		size += WriteString(_out, std::get<std::string>(_tag.value), _dryRun);
		break;

	case TAG_BYTEARRAY: {
		const auto& byteArray = _tag.GetByteArray();
		size += WriteI32(_out, int32_t(byteArray.size()), _dryRun);
		size += byteArray.size();
		if (_dryRun)
			break;
		// Bytes have no endianness, so a straight copy is correct
		std::copy_n(byteArray.data(), byteArray.size(), _out.data() + pos);
		pos += byteArray.size();
		break;
	}

	case TAG_INTARRAY: {
		const auto& intArray = _tag.GetIntArray();
		size += WriteI32(_out, int32_t(intArray.size()), _dryRun);
		for (const int32_t v : intArray)
			size += WriteI32(_out, v, _dryRun);
		break;
	}

	case TAG_LIST: {
		const auto& listTag = _tag.GetList();
		size += WriteI8(_out, int8_t(listTag.type), _dryRun);
		size += WriteI32(_out, int32_t(listTag.entries.size()), _dryRun);
		for (const Tag& element : listTag.entries) {
			if (element.GetType() != listTag.type)
				throw std::runtime_error("NBT: list element type mismatch");
			size += WriteTag(_out, element, {}, true, _dryRun);
		}
		break;
	}

	case TAG_COMPOUND: {
		const auto& compoundItems = _tag.GetCompound();
		for (const auto& [key, child] : compoundItems)
			size += WriteTag(_out, child, key, false, _dryRun);
		// TAG_END terminates the compound
		size += WriteI8(_out, int8_t(TAG_END), _dryRun);
		break;
	}

	default:
		throw std::runtime_error("NBT: Unknown tag type: " + std::to_string(_tag.GetType()));
	}

	return size;
}

NBTParser::NBTParser(uint8_t* _pdata, size_t _plength) : data(_pdata), length(_plength), pos(0) {
	root = ParseTag();
	if (root.GetType() != TAG_COMPOUND)
		throw std::runtime_error("NBT: Root tag is not a compound!");
}

Tag NBTParser::ParsePayload(TagType _ptype, const std::string& _pname) {
	Tag tag(_ptype, _pname);

	switch (_ptype) {
	case TAG_BYTE:
		tag.SetValue(ReadI8());
		break;
	case TAG_SHORT:
		tag.SetValue(ReadI16());
		break;
	case TAG_INT:
		tag.SetValue(ReadI32());
		break;
	case TAG_LONG:
		tag.SetValue(ReadI64());
		break;
	case TAG_FLOAT:
		tag.SetValue(ReadF32());
		break;
	case TAG_DOUBLE:
		tag.SetValue(ReadF64());
		break;
	case TAG_STRING:
		tag.SetValue(ReadString());
		break;

	case TAG_BYTEARRAY: {
		int32_t count = ReadI32();
		if (count < 0 || pos + size_t(count) > length) [[unlikely]]
			throw std::runtime_error("NBT: byte array out of bounds");
		auto& arr = tag.value.emplace<std::vector<int8_t>>();
		arr.assign(data + pos, data + pos + count);
		pos += count;
		break;
	}

	case TAG_INTARRAY: {
		int32_t count = ReadI32();
		if (count < 0 || pos + size_t(count) * sizeof(int32_t) > length) [[unlikely]]
			throw std::runtime_error("NBT: int array out of bounds");
		auto& arr = tag.value.emplace<std::vector<int32_t>>();
		arr.resize(count);
		// TODO: Big-endian machines could probably use memcpy for this too!
		for (auto& v : arr)
			v = ReadI32();

		break;
	}

	case TAG_LIST: {
		int8_t innerType = ReadI8();
		int32_t count = ReadI32();

		if (count < 0 || size_t(count) > length - pos || (innerType == TAG_END && count > 0))
			throw std::runtime_error("Invalid TAG_List");

		auto& listTag = tag.GetList();
		listTag.type = TagType(innerType);
		listTag.entries.reserve(size_t(count));
		for (int i = 0; i < count; i++)
			listTag.entries.emplace_back(ParsePayload(TagType(listTag.type)));
		break;
	}

	case TAG_COMPOUND: {
		while (true) {
			Tag child = ParseTag();
			if (child.GetType() == TAG_END)
				break;
			tag.GetCompound().try_emplace(child.name, std::move(child));
		}
		break;
	}

	default:
		throw std::runtime_error("NBT: Unsupported payload type in list");
	}

	return tag;
}

Tag NBTParser::ParseTag() {
	if (pos >= length)
		throw std::runtime_error("NBT: Unexpected end of NBT data");

	TagType type = TagType(data[pos++]);
	if (type == TAG_END)
		return Tag(TAG_END); // no name for TAG_End

	std::string name = ReadString();
	return ParsePayload(type, name);
}
