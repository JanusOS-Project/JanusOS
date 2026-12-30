/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Optional, single-core power measurements. All timestamps are uptime.
 */
#ifndef JANUS_TRACE_POWER_H
#define JANUS_TRACE_POWER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Physical display wake sources. */
enum pmon_key {
	PMON_CROWN = 1,
	PMON_LOWER,
	PMON_TOUCH,
	PMON_WRIST,
	PMON_SOURCES,
};

/** Reason a requested transition could not complete. */
enum pmon_block {
	PMON_BLANK_FAILED,
	PMON_REVEAL_FAILED,
	PMON_BUSY,
	PMON_PENDING,
	PMON_DEADLINE,
	PMON_BLOCKS
};

/** A measurement interval. Active time is elapsed time less these intervals. */
enum pmon_mode {
	PMON_IDLE,
	PMON_DEEP,
	PMON_MODES
};

/** Independent validity of voltage, charge status and charger input. */
enum pmon_quality {
	PMON_VOLTAGE = 1,
	PMON_CHARGE = 2,
	PMON_ONLINE = 4,
	PMON_PLUGGED = 8,
};

/** One power service reading, before and after percentage smoothing. */
struct pmon_reading {
	uint16_t mv;
	uint8_t raw_pct, pct, charge, quality;
};

#ifdef CONFIG_JANUS_POWER_MONITOR
/**
 * @brief Start recording after log initialization, before starting services.
 * @param session Retained log session identifier or zero if unavailable.
 * @param reset Reset flags as reported before the crash handler clears them.
 * @param valid Whether the reset flags could be read.
 */
void pmon_begin(uint32_t session, uint32_t reset, bool valid);

#ifdef CONFIG_JANUS_POWER_STATS
/**
 * @brief Track the live GATT peer independently of its sleep policy.
 * @param connected A peer holds a connection.
 * @param permitted The link permits retained idle.
 */
void pmon_link(bool connected, bool permitted);

/**
 * @brief Record reported connection parameters.
 * @param us Connection interval in microseconds.
 * @param latency Peripheral event latency.
 * @param timeout Supervision timeout in units of 10 ms.
 */
void pmon_interval(uint32_t us, uint16_t latency, uint16_t timeout);

/**
 * @brief Account for a GATT submission or incoming write.
 * @param tx True for a notification.
 * @param accepted The local stack or queue accepted the data.
 */
void pmon_packet(bool tx, bool accepted);

/**
 * @brief Count a parameter request independently of the peer response.
 * @param slow True when requesting longer intervals.
 * @param failed Local submission failed.
 */
void pmon_request(bool slow, bool failed);

/** @brief Count a peer rejection without submitting another request. */
void pmon_rejected(void);

/**
 * @brief Account for a completed motion FIFO read, including failed reads.
 * @param count Frames obtained, or a negative error code.
 * @param timeout True when the interrupt wait expired.
 * @param batch_ms Target time between watermarks.
 */
void pmon_motion_batch(int count, bool timeout, unsigned batch_ms);

/**
 * @brief Record an autonomous motion wait boundary.
 * @param armed True on successful entry, false on IRQ delivery.
 */
void pmon_motion_armed(bool armed);

/**
 * @brief Record the daily count from the step detector without emitting a log.
 * @param steps Confirmed daily steps.
 */
void pmon_steps(uint32_t steps);

/** Work already requested by a service, including coalesced requests. */
enum pmon_task {
	PMON_RTC,
	PMON_RTC_EARLY,
	PMON_RTC_ERROR,
	PMON_POLL,
	PMON_ALIGNED,
	PMON_CHARGER,
	PMON_TASKS,
};

/**
 * @brief Count an existing work request without waking the recorder.
 * @param source Service work that was scheduled or delivered.
 */
void pmon_task(enum pmon_task source);

/**
 * @brief Record initial system frequency and D1 qualification.
 * @param hz Cycles per second at the first display handoff.
 * @param trims Packed factory sleep and run codes, zero when unavailable.
 * @param step Eligible alternate code, zero if disqualified.
 * @param enabled The build requests the alternate supply on eligible waits.
 */
void pmon_clock_begin(uint32_t hz, uint16_t trims, uint8_t step, bool enabled);

/**
 * @brief Record a request accepted by the system latency aggregator.
 * @param us Strictest deadline in microseconds or a negative unconstrained value.
 */
void pmon_latency(int32_t us);

/**
 * @brief Record one completed CPU idle interval from the architecture hook.
 * @param mode Idle or deep sleep.
 * @param us Elapsed microseconds.
 * @param vector Pending exception number, zero if unknown.
 */
void pmon_residency(enum pmon_mode mode, uint64_t us, uint32_t vector);

/**
 * @brief Account one completed system timer handoff without emitting events.
 * @param rate_mhz Measured frequency in millihertz.
 * @param crystal External crystal selected by the hardware.
 * @param expired The one-shot reached its deadline.
 * @param keys Bit zero for crown and bit one for the lower key.
 * @param us Measured wait in microseconds.
 */
void pmon_timer(uint32_t rate_mhz, bool crystal, bool expired, uint8_t keys, uint32_t us);

/**
 * @brief Count a rejected handoff after the policy granted retention.
 * @param reason Board-specific nonzero handoff reason, indexed from one.
 */
void pmon_declined(unsigned reason);

/** Supply qualification reported by the platform for one retained wait. */
enum pmon_supply {
	PMON_SUPPLY_OTHER,
	PMON_SUPPLY_D1,
	PMON_SUPPLY_D0
};

/**
 * @brief Account a requested retained interval.
 * @param deep True after a measured suspend-to-idle wait.
 * @param valid Result of reading back the external memory test pattern.
 * @param supply Verified supply state, or other if unqualified.
 */
void pmon_retention(bool deep, bool valid, enum pmon_supply supply);

/**
 * @brief Record the RAM table readback while the controller is held.
 * @param revision Observed chip revision.
 * @param crystal External low frequency clock selected.
 * @param valid The layout and all record lengths were validated.
 * @param applied The requested profile read back successfully.
 * @param advance Wake advance in microseconds or -1 if absent.
 * @param extended Extended sleep flag or -1 if absent.
 */
void pmon_controller(unsigned revision, bool crystal, bool valid, bool applied, int advance,
		     int extended);

/**
 * @brief Sample LCPU status at an existing wake.
 * @param active LCPU active indication.
 * @param to_radio Outstanding request to the radio.
 * @param to_host Outstanding request to the host.
 * @param radio_wake Latched wake request from the radio.
 */
void pmon_radio(bool active, bool to_radio, bool to_host, bool radio_wake);

/**
 * @brief Record an HCPU clock change.
 * @param hz Rate reported by the clock provider in hertz.
 * @param ok Whether the provider and system timer agree on the requested rate.
 */
void pmon_rate(uint32_t hz, bool ok);

/**
 * @brief Record an existing interactive load sample without scheduling work.
 * @param load CPU load in per mille or a negative error.
 * @param boosted Whether an interactive request is still active.
 */
void pmon_load(int load, bool boosted);

/**
 * @brief Account for the time outside a deep wait.
 * @param us Combined entry and recovery time in microseconds.
 * @param average_us Smoothed transition cost in microseconds.
 */
void pmon_transition(uint32_t us, uint32_t average_us);
#endif

/**
 * @brief Record one failed transition without changing policy.
 * @param reason Reason for remaining in the current state.
 */
void pmon_blocked(enum pmon_block reason);

/** @brief Start a dark interval once blanking has succeeded. */
void pmon_dark(void);

#ifdef CONFIG_JANUS_POWER_TRACE
/**
 * @brief Timestamp a GPIO callback or an autonomous motion notification.
 * @param source Crown or lower button for a GPIO edge, wrist for motion.
 * Recording a trigger never accepts or generates a display wake.
 */
void pmon_trigger(enum pmon_key source);

/**
 * @brief Timestamp a debounced button delivery independently of wake acceptance.
 * @param source Crown or lower button.
 * @param pressed True for press and false for release.
 */
void pmon_button(enum pmon_key source, bool pressed);
#endif

#if defined(CONFIG_JANUS_POWER_TRACE) || defined(CONFIG_JANUS_USAGE)
/** Motion service decisions, independent of whether the GUI acts on them. */
enum pmon_gesture {
	PMON_RAISED,
	PMON_LOWERED,
	PMON_CANCELLED,
};

/**
 * @brief Timestamp a gesture offered to the data center.
 * @param gesture Type of decision.
 * @param sample_ms Estimated uptime of the decisive sample, or that of
 * the original decision when cancelling it. Wraps at 32 bits.
 */
void pmon_gesture(enum pmon_gesture gesture, uint32_t sample_ms);
#endif

/**
 * @brief Record the first wake request while the display is dark.
 * @param key Accepted display wake source.
 */
void pmon_press(enum pmon_key key);

/** @brief End the dark interval when the first full frame has been revealed. */
void pmon_visible(void);

/**
 * @brief Record an existing gauge read on the power service queue.
 * History spacing never suppresses the live value or read counters.
 * @param reading Borrowed reading or NULL for a failed measurement.
 */
void pmon_sample(const struct pmon_reading *reading);

/**
 * @brief Format a read-only diagnostic request from thread context.
 * @param line NUL-terminated command.
 * @param out Output buffer.
 * @param size Output capacity including the terminator.
 * @return Bytes excluding the terminator, or a negative error.
 */
int pmon_report(const char *line, char *out, size_t size);
#endif
#endif
