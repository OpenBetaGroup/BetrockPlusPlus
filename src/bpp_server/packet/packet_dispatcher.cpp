/*
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include "packet_dispatcher.h"

#include "../server.h"
#include "handle_packet.h"
#include "logger/logger.h"
#include "logstream.h"
#include "networking/network_stream.h"
#include "networking/packets.h"
#include "player/player_session.h"
#include "player_conn/player_session_mp.h"
#include "player_conn/server_pconnstate_manager.h"
#include "trackers/entity_tracker.h"
#include "world.h"
#include <iomanip>
#include <memory>
#include <packet_ids.h>

namespace {
template <typename Pkt, typename Fn>
void Handle(PlayerSessionMP& _session, Fn&& _fn) {
	Pkt pkt;
	pkt.Deserialize(*_session.stream);
	if (!_session.stream->IsShortRead())
		_fn(pkt);
}
} // namespace

bool PacketDispatcher::Dispatch(PacketId _packetId, PlayerSessionMP& _session, WorldManager& _sessionWorld,
                                Server& _server) {
	if (_session.connState != ConnectionState::Playing || !_session.stream->IsConnected())
		return true;

	auto& tracker = *_session.entityTracker;

	switch (_packetId) {
	case PacketId::KeepAlive:
		Handle<Packet::KeepAlive>(_session, [&](auto& _pkt) { HandlePacket::KeepAlive(_pkt, _session); });
		break;
	case PacketId::ChatMessage:
		Handle<Packet::ChatMessage>(_session, [&](auto& _pkt) {
			HandlePacket::ChatMessage(
			    _pkt, _session, _server.players, _sessionWorld, _server.commandManager, [](PlayerSessionMP&) {},
			    _server);
		});
		break;
	case PacketId::SetTime: {
		Packet::SetTime pkt;
		pkt.Deserialize(*_session.stream);
		break;
	}
	case PacketId::InteractWithEntity:
		Handle<Packet::InteractWithEntity>(_session, [&](auto& _pkt) {
			HandlePacket::InteractWithEntity(_pkt, _session, _sessionWorld);
		});
		break;
	case PacketId::Respawn:
		Handle<Packet::Respawn>(_session, [&](auto& _pkt) { HandlePacket::Respawn(_pkt, _session, _server); });
		break;
	case PacketId::PlayerMovement:
		Handle<Packet::PlayerMovement>(_session, [&](auto& _pkt) { HandlePacket::PlayerMovement(_pkt, _session); });
		break;
	case PacketId::PlayerPosition:
		Handle<Packet::PlayerPosition>(_session,
		                               [&](auto& _pkt) { HandlePacket::PlayerPosition(_pkt, _session, _server); });
		break;
	case PacketId::PlayerRotation:
		Handle<Packet::PlayerRotation>(_session, [&](auto& _pkt) { HandlePacket::PlayerRotation(_pkt, _session); });
		break;
	case PacketId::PlayerPositionAndRotation:
		Handle<Packet::PlayerPositionAndRotation>(_session, [&](auto& _pkt) {
			HandlePacket::PlayerPositionAndRotation(_pkt, _session, _server);
		});
		break;
	case PacketId::MineBlock:
		Handle<Packet::MineBlock>(_session,
		                          [&](auto& _pkt) { HandlePacket::MineBlock(_pkt, _session, _sessionWorld, _server); });
		break;
	case PacketId::PlaceBlock:
		Handle<Packet::PlaceBlock>(_session, [&](auto& _pkt) {
			HandlePacket::PlaceBlock(_pkt, _session, _sessionWorld, _server.gameRuntime, _server);
		});
		break;
	case PacketId::SetHotbarSlot:
		Handle<Packet::SetHotbarSlot>(_session, [&](auto& _pkt) { HandlePacket::SetHotbarSlot(_pkt, _session); });
		break;
	case PacketId::InteractWithBlock:
		Handle<Packet::InteractWithBlock>(_session, [&](auto& _pkt) {
			HandlePacket::InteractWithBlock(_pkt, _session, _sessionWorld);
		});
		break;
	case PacketId::Animation:
		Handle<Packet::Animation>(_session, [&](auto& _pkt) { HandlePacket::Animation(_pkt, _session, tracker); });
		break;
	case PacketId::PlayerAction:
		Handle<Packet::PlayerAction>(_session, [&](auto& _pkt) { HandlePacket::PlayerAction(_pkt, _session, tracker); });
		break;
	case PacketId::PlayerInput: { // Consumed but unused
		Packet::PlayerInput pkt;
		pkt.Deserialize(*_session.stream);
		break;
	}
	case PacketId::CloseContainer:
		Handle<Packet::CloseContainer>(_session, [&](auto& _pkt) { HandlePacket::CloseContainer(_pkt, _session); });
		break;
	case PacketId::ClickSlot:
		Handle<Packet::ClickSlot>(_session, [&](auto& _pkt) { HandlePacket::ClickSlot(_pkt, _session); });
		break;
	case PacketId::ContainerTransaction:
		Handle<Packet::ContainerTransaction>(_session,
		                                     [&](auto& _pkt) { HandlePacket::ContainerTransaction(_pkt, _session); });
		break;
	case PacketId::UpdateSign:
		Handle<Packet::UpdateSign>(_session, [&](auto& _pkt) {
			HandlePacket::UpdateSign(_pkt, _session, _sessionWorld, _server.players);
		});
		break;
	case PacketId::Disconnect: {
		Packet::Disconnect pkt;
		pkt.Deserialize(*_session.stream);
		if (_session.stream->IsShortRead())
			return true;
		HandlePacket::Disconnect(pkt, _session, _server);
		return false; // session is dead; stop processing
	}
	default:
		Logger::Warning << "UNHANDLED packet 0x" << std::hex << static_cast<int>(_packetId) << std::dec << "\n";
		_server.connStateManager.DisconnectPlayer(_session, "Unknown packet", _server);
		return false;
	}
	return true;
}
