/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/
#include "local_stream.h"

bool LocalNetworkStream::FlushWriteBuffer() {
	if (!out)
		return false;

	{
		std::lock_guard lock(out->m);
		if (!writeBuffer.empty()) {
			out->buf.insert(out->buf.end(), writeBuffer.begin(), writeBuffer.end());
			writeBuffer.clear(); // everything was accepted
		}
	}
	// Checked after the lock is released: IsConnected() takes the same mutex
	return IsConnected();
}

void LocalNetworkStream::DrainToBuffer() {
	if (!in)
		return;

	if (readPos > 0) {
		readBuffer.erase(readBuffer.begin(),
		                 readBuffer.begin() + static_cast<std::vector<unsigned char>::difference_type>(readPos));
		readPos = 0;
	}

	std::lock_guard lock(in->m);
	if (!in->buf.empty()) {
		readBuffer.insert(readBuffer.end(), in->buf.begin(), in->buf.end());
		in->buf.clear();
	}
}

// For compat
void LocalNetworkStream::FlushWriteBufferBlocking() {
	FlushWriteBuffer();
}