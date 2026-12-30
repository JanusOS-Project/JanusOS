// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The packets, packet.h: beside tools/companion/jcp.py, which does the same for the tests.
 */
#include "janus/packet.h"

#include <string.h>

/* The first byte: the kind in bits 7 to 6, the channel in bits 3 to 0 */
#define KIND(control) ((control) >> 6)
#define DATA	      0
#define CREDIT	      1
#define CLOSE	      2
#define START	      0x20
#define END	      0x10
#define CHANNEL	      0x0f

/* Control and sequence number, and at a START the message's length */
#define HEAD   2
#define LENGTH 4

void jcp_packets_init(struct jcp_packets *p, uint8_t *rx0, uint8_t *rx1)
{
	memset(p, 0, sizeof(*p));
	p->rx_window = JCP_FIRST_WINDOW;
	p->rx_max = JCP_FIRST_MESSAGE;
	p->rx[0].data = rx0;
	p->rx[1].data = rx1;
	p->tx_window = JCP_FIRST_WINDOW;
}

static enum jcp_got error(struct jcp_in *in, enum jcp_reason reason)
{
	in->reason = reason;
	return JCP_GOT_ERROR;
}

static uint32_t length_at(const uint8_t *at)
{
	return at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

static enum jcp_got receive_data(struct jcp_packets *p, uint8_t control, uint8_t sequence,
				 const uint8_t *data, size_t len, struct jcp_in *in)
{
	unsigned int channel = control & CHANNEL;

	if (channel >= JCP_CHANNELS)
		return error(in, JCP_PROTOCOL);
	if (sequence != p->rx_next)
		return error(in, JCP_SEQUENCE);
	p->rx_next++;
	p->rx_uncredited++;
	if (control & START) {
		if (p->rx[channel].partial || len < LENGTH)
			return error(in, JCP_PROTOCOL);
		p->rx[channel].length = length_at(data);
		if (p->rx[channel].length > p->rx_max)
			return error(in, JCP_TOO_LONG);
		p->rx[channel].got = 0;
		p->rx[channel].partial = true;
		data += LENGTH;
		len -= LENGTH;
	} else if (!p->rx[channel].partial || len == 0) {
		return error(in, JCP_PROTOCOL);
	}
	if (len > p->rx[channel].length - p->rx[channel].got)
		return error(in, JCP_PROTOCOL);
	memcpy(p->rx[channel].data + p->rx[channel].got, data, len);
	p->rx[channel].got += len;
	if (!(control & END))
		return JCP_GOT_PART;
	if (p->rx[channel].got != p->rx[channel].length)
		return error(in, JCP_PROTOCOL);
	p->rx[channel].partial = false;
	in->channel = channel;
	in->data = p->rx[channel].data;
	in->len = p->rx[channel].length;
	return JCP_GOT_MESSAGE;
}

static enum jcp_got receive_credit(struct jcp_packets *p, uint8_t sequence, uint8_t window,
				   struct jcp_in *in)
{
	/* How many were sent after the one it names, which are still on their way */
	uint8_t left = (uint8_t)(p->tx_next - 1 - sequence);

	if (window == 0 || window > JCP_WINDOW_MAX)
		return error(in, JCP_PROTOCOL);
	if (left > p->tx_flying)
		return error(in, JCP_SEQUENCE);
	p->tx_flying = left;
	p->tx_window = window;
	return JCP_GOT_CREDIT;
}

enum jcp_got jcp_receive(struct jcp_packets *p, const uint8_t *packet, size_t len,
			 struct jcp_in *in)
{
	uint8_t control;

	if (len < HEAD)
		return error(in, JCP_PROTOCOL);
	control = packet[0];
	if (KIND(control) == DATA)
		return receive_data(p, control, packet[1], packet + HEAD, len - HEAD, in);
	/* What follows the byte that they have now is a later version's */
	if (len < JCP_CONTROL_PACKET || (control & (START | END | CHANNEL)))
		return error(in, JCP_PROTOCOL);
	if (KIND(control) == CREDIT)
		return receive_credit(p, packet[1], packet[2], in);
	if (KIND(control) != CLOSE)
		return error(in, JCP_PROTOCOL);
	in->reason = packet[2] <= JCP_OVERLOAD ? (enum jcp_reason)packet[2] : JCP_DONE;
	return JCP_GOT_CLOSE;
}

size_t jcp_credit(struct jcp_packets *p, uint8_t out[JCP_CONTROL_PACKET])
{
	if (p->rx_uncredited < (p->rx_window + 1) / 2)
		return 0;
	p->rx_uncredited = 0;
	out[0] = CREDIT << 6;
	out[1] = (uint8_t)(p->rx_next - 1);
	out[2] = p->rx_window;
	return JCP_CONTROL_PACKET;
}

size_t jcp_close(uint8_t out[JCP_CONTROL_PACKET], enum jcp_reason reason)
{
	out[0] = CLOSE << 6;
	out[1] = 0;
	out[2] = (uint8_t)reason;
	return JCP_CONTROL_PACKET;
}

bool jcp_is_free(const struct jcp_packets *p, unsigned int channel)
{
	return p->tx[channel].data == NULL;
}

void jcp_send(struct jcp_packets *p, unsigned int channel, const uint8_t *data, size_t len)
{
	p->tx[channel].data = data;
	p->tx[channel].length = (uint32_t)len;
	p->tx[channel].sent = 0;
	p->tx[channel].started = false;
}

size_t jcp_next(struct jcp_packets *p, uint8_t *out, size_t size, int *done)
{
	unsigned int channel = 0;
	uint32_t length, left;
	size_t used = HEAD;

	*done = -1;
	while (channel < JCP_CHANNELS && jcp_is_free(p, channel))
		channel++;
	if (channel == JCP_CHANNELS || p->tx_flying >= p->tx_window || size < JCP_PACKET_MIN)
		return 0;
	length = p->tx[channel].length;
	out[0] = (uint8_t)(DATA << 6 | channel);
	out[1] = p->tx_next++;
	p->tx_flying++;
	if (!p->tx[channel].started) {
		p->tx[channel].started = true;
		out[0] |= START;
		for (int i = 0; i < LENGTH; i++)
			out[used++] = (uint8_t)(length >> 8 * i);
	}
	left = length - p->tx[channel].sent;
	if (left > size - used)
		left = (uint32_t)(size - used);
	memcpy(out + used, p->tx[channel].data + p->tx[channel].sent, left);
	p->tx[channel].sent += left;
	if (p->tx[channel].sent == length) {
		out[0] |= END;
		p->tx[channel].data = NULL;
		*done = (int)channel;
	}
	return used + left;
}
