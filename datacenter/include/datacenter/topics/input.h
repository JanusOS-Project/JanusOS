/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Input topics: the physical keys, after the system service has handled them.
 */
#ifndef DATACENTER_TOPICS_INPUT_H
#define DATACENTER_TOPICS_INPUT_H

#include "datacenter/datacenter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Physical keys. */
enum dc_key {
	DC_KEY_CROWN, /**< The crown. */
	DC_KEY_SIDE, /**< The side button. */
};

/** What happened to a key. */
enum dc_key_action {
	DC_KEY_CLICK, /**< Pressed and released once. */
	DC_KEY_DOUBLE, /**< Clicked twice in a row. */
	DC_KEY_LONG, /**< Held down. */
};

/** A key event. */
struct dc_input_key {
	/** An enum dc_key. */
	uint8_t key;
	/** An enum dc_key_action. */
	uint8_t action;
};

/** Event "input/key": keys the system service did not consume, for the UI. */
extern const struct dc_topic dc_input_key;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_INPUT_H */
