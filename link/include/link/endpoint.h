/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief A place on the link where a companion on a phone speaks one protocol, in whole packets
 * (docs/architecture/companion.md). On Bluetooth it is a GATT service of its own; the tests have
 * one in memory. What is in a packet is the protocol's business.
 *
 * A peer is one connection for as long as it listens, by a number that is never used again. The
 * transport keeps the order of packets and loses none that it has taken.
 *
 * Whether a phone is known at all, connected or not, is the link's knowledge as well: link_known(),
 * and link_endpoint_ops::known once the link has it and when it changes.
 */
#ifndef LINK_ENDPOINT_H
#define LINK_ENDPOINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief Why the link is about to end a connection by itself. */
enum link_leaving {
	/** The watch's user forgets every phone. The bond is gone when the connection is. */
	LINK_FORGOTTEN,
	/** The link stops, as before a restart. */
	LINK_STOPPING,
};

/**
 * @brief What the owner of an endpoint is told, on the transport's threads: copy and return. One
 * call at a time.
 */
struct link_endpoint_ops {
	/**
	 * A peer listens, on a link as safe as the endpoint asks for, and may be sent to.
	 *
	 * @param peer The connection.
	 * @param packet The longest packet, either way.
	 * @param user As given to link_endpoint_start().
	 */
	void (*opened)(uint32_t peer, uint16_t packet, void *user);
	/** The longest packet has changed, for those sent from now on. */
	void (*resized)(uint32_t peer, uint16_t packet, void *user);
	/**
	 * One packet, which is only there during the call.
	 *
	 * @return false if there is no room for it: the endpoint then ends the connection.
	 */
	bool (*input)(uint32_t peer, const void *packet, size_t len, void *user);
	/** It is gone, or listens no more, for whatever reason. Nothing follows for this peer. */
	void (*closed)(uint32_t peer, void *user);
	/**
	 * The link is about to end this peer's connection: send the last words, then call
	 * link_endpoint_close(). The connection ends once they are out, or after 1 s. closed()
	 * follows in either case. NULL if there is nothing to say: the connection then ends at
	 * once.
	 */
	void (*leaving)(uint32_t peer, enum link_leaving why, void *user);
	/**
	 * What link_known() gives from now on: once with either answer when the bonds are loaded,
	 * so that an owner can tell a watch without a phone from one that is still starting, and
	 * then whenever the first phone is paired with or the last one is forgotten. With or
	 * without a peer. If the bonds were there before the owner, link_endpoint_start() calls it.
	 * NULL if it does not matter.
	 */
	void (*known)(bool known, void *user);
};

/** Bytes of a key, link_endpoint::key */
#define LINK_KEY 32
/** Bytes of a Bluetooth address, link_endpoint::key */
#define LINK_ADDRESS 6

/** @brief An endpoint. Its implementation owns it, for good. */
struct link_endpoint {
	/** For the log. */
	const char *name;
	/**
	 * Tell ops of peers from now on. ops stay for good. 0 or a negative errno. Best before the
	 * link is up: a phone that comes earlier is not let in, and a phone that knows the watch is
	 * there at once after a restart.
	 */
	int (*start)(const struct link_endpoint *e, const struct link_endpoint_ops *ops,
		     void *user);
	/**
	 * Send one packet. May wait for a free buffer, so never on the transport's threads.
	 *
	 * @return 0; -ENOTCONN if the peer is gone or is being closed; -EMSGSIZE; another negative
	 *         errno.
	 */
	int (*send)(const struct link_endpoint *e, uint32_t peer, const void *packet, size_t len);
	/**
	 * End the connection once what was sent is out. closed() follows, unless it is over
	 * already.
	 */
	void (*close)(const struct link_endpoint *e, uint32_t peer);
	/**
	 * Forget the phone of this peer, and end its connection, if it is still there, once what
	 * was sent is out. closed() follows, unless it is over already. leaving() is not called. Of
	 * peers that are gone only the last one can still be forgotten.
	 */
	void (*forget)(const struct link_endpoint *e, uint32_t peer);
	/**
	 * Let this peer's phone use the link's serial service without a question to the watch's
	 * user (docs/architecture/link-session.md, "An app of a paired phone"): a new key, in
	 * place of the one there was. May wait for what the link is at, so never on the transport's
	 * threads.
	 *
	 * @param key  Set to the key, LINK_KEY bytes.
	 * @param boot Set to JBM's address while a phone is paired, LINK_ADDRESS bytes in the order
	 *             it is written in; all 0 if there is no telling.
	 * @return For how many seconds the key is good while no connection uses it; -ENOTCONN if
	 *         the peer is gone or is being closed; another negative errno.
	 */
	int (*key)(const struct link_endpoint *e, uint32_t peer, uint8_t key[LINK_KEY],
		   uint8_t boot[LINK_ADDRESS]);
};

/**
 * @brief link_endpoint::start, spelled as a call.
 * @param e The endpoint.
 * @param ops What to call; kept.
 * @param user For ops.
 * @return 0; -EALREADY if it has an owner; another negative errno.
 */
static inline int link_endpoint_start(const struct link_endpoint *e,
				      const struct link_endpoint_ops *ops, void *user)
{
	return e->start(e, ops, user);
}

/**
 * @brief link_endpoint::send, spelled as a call.
 * @param e The endpoint.
 * @param peer To whom.
 * @param packet The packet, only needed during the call.
 * @param len Its length, up to what opened() or resized() said last.
 * @return 0; -ENOTCONN; -EMSGSIZE; another negative errno.
 */
static inline int link_endpoint_send(const struct link_endpoint *e, uint32_t peer,
				     const void *packet, size_t len)
{
	return e->send(e, peer, packet, len);
}

/**
 * @brief link_endpoint::close, spelled as a call.
 * @param e The endpoint.
 * @param peer Whose connection.
 */
static inline void link_endpoint_close(const struct link_endpoint *e, uint32_t peer)
{
	e->close(e, peer);
}

/**
 * @brief link_endpoint::forget, spelled as a call.
 * @param e The endpoint.
 * @param peer Whose phone.
 */
static inline void link_endpoint_forget(const struct link_endpoint *e, uint32_t peer)
{
	e->forget(e, peer);
}

/**
 * @brief link_endpoint::key, spelled as a call.
 * @param e The endpoint.
 * @param peer Whose phone.
 * @param key LINK_KEY bytes.
 * @param boot LINK_ADDRESS bytes.
 * @return Seconds; -ENOTCONN; another negative errno.
 */
static inline int link_endpoint_key(const struct link_endpoint *e, uint32_t peer,
				    uint8_t key[LINK_KEY], uint8_t boot[LINK_ADDRESS])
{
	return e->key(e, peer, key, boot);
}

/**
 * @brief Whether the watch has a bond with a phone, connected or not. From any thread. The link has
 * it with CONFIG_JANUS_COMPANION; a test without the link has its own.
 * @return true if it has one. false until the bonds are loaded, before anybody can connect.
 */
bool link_known(void);

#ifdef CONFIG_JANUS_COMPANION
/** @brief The Janus Companion Protocol's Bluetooth service: encrypted, confirmed peers only. */
extern const struct link_endpoint link_companion;
#endif

#endif /* LINK_ENDPOINT_H */
