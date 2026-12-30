/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The packets of the Janus Companion Protocol: messages in fragments, sequence numbers and credit,
 * both ways (docs/architecture/companion-protocol.md, "Packets"). Nothing here knows what a message
 * says, who carries the packets, or what time it is.
 */
#ifndef COMPANION_JANUS_PACKET_H
#define COMPANION_JANUS_PACKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define JCP_CHANNELS 2
/* What holds until Hello is answered */
#define JCP_FIRST_WINDOW  4
#define JCP_FIRST_MESSAGE 1024
#define JCP_WINDOW_MAX	  127
/* The shortest packets the specification allows, and those of CREDIT and CLOSE */
#define JCP_PACKET_MIN	   20
#define JCP_CONTROL_PACKET 3

/* Why a session ends, the byte in CLOSE */
enum jcp_reason {
	JCP_DONE = 0,
	JCP_PROTOCOL = 1,
	JCP_SEQUENCE = 2,
	JCP_TOO_LONG = 3,
	JCP_VERSION = 4,
	JCP_NO_HELLO = 5,
	JCP_SECURITY = 6,
	JCP_FORGOTTEN = 7,
	JCP_RESTART = 8,
	JCP_OVERLOAD = 9,
};

/* A session's packets */
struct jcp_packets {
	/* In: the number expected, those not credited yet, and the limits announced */
	uint8_t rx_next, rx_uncredited, rx_window;
	uint32_t rx_max;
	struct {
		/* Of the longest rx_max there will be */
		uint8_t *data;
		uint32_t length, got;
		/* Its START was there, its END was not */
		bool partial;
	} rx[JCP_CHANNELS];

	/* Out: the number of the next, those on their way, and the other side's window */
	uint8_t tx_next, tx_flying, tx_window;
	struct {
		/* The sender's, until all of it is sent. NULL if the channel has nothing to send */
		const uint8_t *data;
		uint32_t length, sent;
		bool started;
	} tx[JCP_CHANNELS];
};

/* What a packet was */
enum jcp_got {
	JCP_GOT_PART, /* Part of a message */
	JCP_GOT_MESSAGE, /* The last part: the message is complete */
	JCP_GOT_CREDIT, /* More may be sent */
	JCP_GOT_CLOSE, /* The other side has ended the session */
	JCP_GOT_ERROR, /* This side has to end it */
};

struct jcp_in {
	/* With JCP_GOT_MESSAGE: valid until the next packet is received */
	unsigned int channel;
	const uint8_t *data;
	size_t len;
	/* With JCP_GOT_CLOSE and JCP_GOT_ERROR. One that is not known is JCP_DONE */
	enum jcp_reason reason;
};

/* A session that nothing has gone through, with a buffer for the messages of each channel */
void jcp_packets_init(struct jcp_packets *p, uint8_t *rx0, uint8_t *rx1);

/* Take a packet. in is set as far as the result says */
enum jcp_got jcp_receive(struct jcp_packets *p, const uint8_t *packet, size_t len,
			 struct jcp_in *in);

/*
 * The CREDIT that is due for what was received, all of which is finished with by now: its length,
 * or 0 if none is due
 */
size_t jcp_credit(struct jcp_packets *p, uint8_t out[JCP_CONTROL_PACKET]);

size_t jcp_close(uint8_t out[JCP_CONTROL_PACKET], enum jcp_reason reason);

/*
 * Whether the channel can take a message to send, jcp_send(). data stays until jcp_next() is done
 */
bool jcp_is_free(const struct jcp_packets *p, unsigned int channel);
void jcp_send(struct jcp_packets *p, unsigned int channel, const uint8_t *data, size_t len);

/*
 * The next packet to send, of at most size bytes, JCP_PACKET_MIN at least: its length, or 0 if
 * there is nothing to send or no credit for it. done is the channel whose message ends with it, or
 * -1
 */
size_t jcp_next(struct jcp_packets *p, uint8_t *out, size_t size, int *done);

#endif /* COMPANION_JANUS_PACKET_H */
