/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#pragma once
#include "network_stream.h"
#include "vector"
#include <memory>
#include <mutex>

// Local networking for the integrated server
struct Pipe {
	std::mutex m;
	std::vector<uint8_t> buf;
	bool closed = true;
};

struct LocalNetworkStream : public NetworkStream {
	LocalNetworkStream() : NetworkStream(BPP_INVALID_SOCKET) {}

	bool FlushWriteBuffer() override;
	void FlushWriteBufferBlocking() override;
	void DrainToBuffer() override;

	// Closing either end closes both pipes, so the other side sees the disconnect too
	void SetConnected(bool _val) override {
		if (out) {
			std::lock_guard lock(out->m);
			out->closed = !_val;
		}
		if (in) {
			std::lock_guard lock(in->m);
			in->closed = !_val;
		}
	}
	// Connected while bound and neither pipe has been closed
	bool IsConnected() const override {
		if (!out || !in)
			return false;
		{
			std::lock_guard lock(out->m);
			if (out->closed)
				return false;
		}
		std::lock_guard lock(in->m);
		return !in->closed;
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