/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include "network_stream.h"
#include "vector"
#include <mutex>

// Local networking for the integrated server
struct Pipe {
	std::mutex m;
	std::vector<uint8_t> buf;
	bool closed = true;
};

struct LocalNetworkStream : public NetworkStream {
	LocalNetworkStream(int _socket) : NetworkStream(_socket) {};

	bool FlushWriteBuffer();
	void FlushWriteBufferBlocking();
	void DrainToBuffer();
	
	void SetConnected(bool _val) {
		{
			if (out) {
				std::lock_guard lock(out->m);
				out->closed = _val;
			}
		}
		{
			if (in) {
				std::lock_guard lock(in->m);
				in->closed = _val;
			}
		}
	}
	bool IsConnected() const {
		bool p1c = false;
		bool p2c = false;
		{
			if (out) {
				std::lock_guard lock(out->m);
				p1c = out->closed;
			}
		}
		{
			if (in) {
				std::lock_guard lock(in->m);
				p2c = in->closed;
			}
		}
		return p1c && p2c;
	}
	std::shared_ptr<Pipe> out;
	std::shared_ptr<Pipe> in;
};

namespace LocalNetwork {
	inline void BindLocalStreams(LocalNetworkStream& _s, LocalNetworkStream& _s2) {
		// Setup our pipes
	    auto pipe1 = std::make_shared<Pipe>();
	    auto pipe2 = std::make_shared<Pipe>();
	    pipe1->closed = false;
	    pipe2->closed = false;

		// Bind
	    _s.out = pipe2;
	    _s.in = pipe1;
	    _s2.out = pipe1;
	    _s2.in = pipe2;
	}
}