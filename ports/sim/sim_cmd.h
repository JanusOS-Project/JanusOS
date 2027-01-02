/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Debug commands QEMU accepts, from a script or from the web page. Run them in the gui
 * thread: some of them look at LVGL.
 */
#ifndef PORTS_SIM_SIM_CMD_H
#define PORTS_SIM_SIM_CMD_H

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <zephyr/kernel.h>

/*
 * Run cmd with the rest of its line in args, if it is one of these:
 *   tree      every visible object on the screen: class, place and size, a label's text
 *   targets   every target that shows (gui/target.h): "target: NAME [X,Y WxH] gets WxH", how
 *             large it is and on how much a finger gets it, "cut off" if part of it does not show,
 *             "N points lost" if something on it takes the finger away, "bad" for that and for one
 *             a finger gets on less than 72 px either way; then "targets: N, M bad"
 *   threads   the kernel's threads, * for the one running, "(unnamed)" for one without a name
 *   mem       "mem: ..." lines: the heap, the kernel's heap, each thread's stack, LVGL's pool
 *   wm        the window management: the layers, bottom first; the root's strip, apps and
 *             system pages by name, the one in the middle in brackets; the foreground app, or
 *             none; the places whose pages the root has built; each app's state; and how many
 *             pages are open over the app in the middle
 *   echo ...  print the rest of the line
 *   uptime    "uptime: N ms", the board's time since it started, by its own clock
 *   pixel X Y "pixel X Y: RRGGBB", the colour drawn at (X, Y) on the screen, as the display's
 *             buffer, which holds the whole screen on QEMU, has it
 *   sysfile PATH
 *             "sysfile: PATH, N bytes, crc XXXXXXXX", the file read whole through LVGL's
 *             drive S: (gui/zephyr/sysfs.c), its CRC-32; or "sysfile: PATH cannot be read"
 *   sysdir [DIR]
 *             "sysdir: DIR: NAME ...", the directory listed through drive S:, a directory's
 *             name with a '/' in front, in the order given; or "sysdir: DIR cannot be listed"
 *   battery PCT [charging|full|keep]
 *             the fake battery: its charge, and whether it is charging, full, or (neither)
 *             off the charger; "keep" leaves the charger as it is, but for one that was full
 *             and has less now, which charges. JanusOS reads both at once
 *             (services_read_battery()), and JBM within 2 s
 *   charger   "charger: plugged in|unplugged, N mA", the fast charge current last set
 *   charger regs
 *             "charger: regs XX ... XX, N writes", the charger's registers R00 to R0B in hex, and
 *             how many register writes it was sent since the board started
 *   charger off|charging|full
 *             the fake charger alone, the charge as it is, but 100 with "full"
 *   health STEPS
 *             the fake step sensor: the steps counted since it started; the health service sees
 *             them at its next reading
 *   heart [rate N] [strength N] [breathing N] [movement N] [noise N] [skin 0|1] [error N]
 *             what the fake sensor of the skin's light sees from the next second on (struct
 *             sim_pulse, janus/drivers/sim_pulse.h), error N being -N; then "heart: on|off rate N
 *             ...", whether its light is on and all of that
 *   steps N   the day's steps, 0 to 99999, more or fewer than were counted
 *             (services_set_steps())
 *   phone none|away|old|ok
 *             the fake phone, not in a build that has the link to a real one: none is paired;
 *             one is, but not near; its app is too old to ring, or it is as it should be
 *   phone ask | unask
 *             a phone asks to be paired, with a number to compare, if none is; and gives it up.
 *             The answer is given on the watch
 *   phone locate on|off
 *             the phone, if connected, looks for the watch, for a minute at most
 *   idle on|off
 *             whether the screen goes dark after CONFIG_JANUS_SCREEN_IDLE_MS without a touch or
 *             a key, as on a watch: off for a script, on once a web page is served
 *   light     light a dark screen, as what comes from outside does; a lit one stays as it is
 *   erase_user
 *             erase what the services keep on /user, the settings among them, as on a new
 *             watch, and drop what waits to be written; the services keep the values they have
 *             until the firmware starts over, and keep on /user what changes from now on
 *   flush_user
 *             write into /user now what the services saved and storage has not written yet,
 *             without its delay; "flush_user: written" once it is there
 *   post_full on|off
 *             storage turns down every value posted under a key not posted already, as when
 *             its posted table is full, or stops: what the watch face engine does with a value
 *             turned down, and once there is room again
 *   nand      the fake NAND, the simulator's flash: how it stands
 *   nand bad BLOCK [factory]
 *             the block wears out, its erases and writes failing from now on; "factory" also
 *             marks it bad, as one bad from the factory
 *   nand flip BLOCK PAGE BITS [STEP]
 *             the page reads with BITS bits wrong in ECC step STEP (0 to 3, 512 bytes each, 0
 *             by default) until its block is erased: up to 8 the ECC corrects them, more it
 *             cannot; 0 makes the step read right again
 *   nand cut N|off [write|erase] [at OFF LEN] [stop]
 *             the power goes in the middle of the Nth write or erase from now, the page or
 *             block left half done, and the board starts over; "write" or "erase" counts only
 *             those, "at OFF LEN" only those of the chip's bytes from OFF (an erase if its
 *             block has one); with "stop" the simulator stops instead, for a script whose next
 *             run goes on; "off" takes it back. "nand: power cut writing block B page P" or
 *             "nand: power cut erasing block B" says it went
 *   nand count [write|erase] [at OFF LEN]
 *             count from now the writes or erases "cut" would; "nand" says how many so far
 *   nand page BLOCK PAGE
 *             whether the page holds data, and how it reads through the ECC
 *   crash     a fatal error in the kernel, as a bug in JanusOS: the board stops there
 *   hang      keep the GUI thread and the CPU busy until the watchdog resets the board
 *   stall [work]
 *             the gui thread, or with "work" the fake services' work queue, blocks for good
 *             and checks in no more: the watchdog's supervisor names it, and the board resets
 *             (osal/wdog.h)
 *   usage [names | hours N | apps N | threads N | events N]
 *             the power diary, as the link reads it (docs/architecture/power-usage.md), or
 *             "usage: error N"; in a build with CONFIG_JANUS_USAGE
 *   replay ...
 *             recorded movement in place of the accelerometer's, with the commands and answers of
 *             the link (docs/architecture/motion-recording.md), or "replay: error N"; in a build
 *             with CONFIG_JANUS_MOTION_REPLAY
 *   record ...
 *             the recorder of movement and touches, the same way; in a build with
 *             CONFIG_JANUS_RECORD
 *   pulse ...
 *             the recorder of the skin's light and the movement, the same way; in a build with
 *             CONFIG_JANUS_PULSE_RECORD (docs/architecture/heart-rate.md)
 *   dc ...    the data center, see sim_cmd.c
 *   log MODULE LEVEL
 *             the level the module logs at from now on, 0 (nothing) to 4 (debug), no higher
 *             than it was built with (its JANUS_*_LOG_LEVEL): "log: MODULE at LEVEL"
 *   logram    every line the log RAM's ring holds, each after "ram| ", then "logram: session
 *             N, N bytes logged" (logram/logram.h)
 *   logram crash
 *             the record in the crash slot: "logram: crash of session N, PROGRAM, kind K,
 *             thread T, reason R, said or not said", or "logram: no crash"
 *   logram fill LINES
 *             LINES lines logged at once, to fill the ring: "logram: N lines logged"
 * Returns false if cmd is none of them; otherwise *rc gets 0, or -1 for an error.
 */
bool sim_cmd(const char *cmd, const char *args, int *rc);

/*
 * A web page is served, not a script run: from now on tell it the program's values
 * (screen_value()), with "program name=NAME version=VERSION" once it is up. epoch is the host's
 * time, UTC seconds. Once, in the gui thread; each program has its own (main/sim/page.c,
 * jbm/sim/page.c).
 */
void sim_page_start(uint32_t epoch);

/*
 * The upper edge of the sheet that is on its way over the screen, in px from the screen's, or -1
 * without one. In the gui thread. Each program has its own, as JBM has no sheets
 */
int32_t sim_sheet_top(void);

/* "battery ..." and "charger ...", JBM's as well: 0, or -1 for an error (sim_battery.c) */
int sim_cmd_battery(const char *args);
int sim_cmd_charger(const char *args);

/* "log MODULE LEVEL", JBM's as well: 0, or -1 for an error (sim_log.c) */
int sim_cmd_log(const char *args);

/* "logram [crash | fill LINES]", JBM's as well: 0, or -1 for an error (sim_log.c) */
int sim_cmd_logram(const char *args);

/*
 * A command's own answer, for the script or the web page that sent it: printed as it is, with
 * no time, level or module, and not into the log. With the error's, an answer that the command
 * was not right, on the standard error. The only prints of the firmware's that are not log lines
 * (tools/check_prints.py). For threads only: what one call prints comes in one piece, with no
 * other thread's in it. A line may take more than one call in the gui thread; what another
 * thread says, below it, is one.
 */
static inline __attribute__((format(printf, 1, 2))) void sim_echo(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	k_sched_lock();
	vprintf(fmt, ap);
	k_sched_unlock();
	va_end(ap);
}

static inline __attribute__((format(printf, 1, 2))) void sim_echo_error(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	k_sched_lock();
	vfprintf(stderr, fmt, ap);
	k_sched_unlock();
	va_end(ap);
}

#endif /* PORTS_SIM_SIM_CMD_H */
