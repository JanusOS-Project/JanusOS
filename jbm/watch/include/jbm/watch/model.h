/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Which watch JBM runs on, by the watch's own name of the model (vendor.h's
 * device_name): read from the watch's own firmware in its code slots until the watch is taken
 * over, from the device info block the takeover wrote after (devinfo.h). The name is the phone
 * app's and the server's; a number goes with it (device_type_id), but it changes between versions
 * of one watch's firmware (a Pro Max+ 2.06 says 6540, 3.02 6529), so it is only logged and
 * recorded, never compared. A watch whose name is not one JBM knows, whose firmware has no
 * device info, or whose table at 0x0 is not one ftab_main_known() has, is backed up and
 * restored, but nothing is installed on it. The same goes for a watch known by its name whose
 * screen this build of JBM cannot drive: the watches it serves are in jbm/Kconfig.watches.
 */
#ifndef JBM_MODEL_H
#define JBM_MODEL_H

#include <stdbool.h>
#include <stdint.h>

struct dfu_device_info;
struct vendor_info;

/** The models JBM knows. */
enum model {
	/* Not one JBM knows, or one this build does not serve: backed up, but nothing installed */
	MODEL_UNKNOWN,
	/* HK10 Pro Max, "HK10 PRO MAX" */
	MODEL_PROMAX,
	/* HK10 Pro Max+, "HK10 PRO MAX+" */
	MODEL_PROMAX_PLUS,
	/* HK10 ULTRA3, "HK10 ULTRA3" */
	MODEL_ULTRA3,
	/*
	 * A simulator's flash with no table at all, with CONFIG_JANUS_BOOT_BLANK_IS_DEV
	 * only: installed onto as a known model
	 */
	MODEL_DEV,
};

/**
 * @brief The model of the watch's own name of it, MODEL_UNKNOWN for one JBM does not know.
 *
 * The name is compared as the watch's own firmware has it, less the spaces it pads it with;
 * the number that goes with it is not looked at.
 *
 * @param name The watch's own name of its model.
 *
 * @return The model, one this build does not serve (model_installable()) too.
 */
enum model model_of_name(const char *name);

/**
 * @brief Read what the watch is, and print it: "model NAME: ..." with the watch's own name, number
 * and version, or "model unknown: WHY". From the device info block if it holds a record; else, on a
 * watch not taken over, from the watch's own firmware in the slot the tables do not run first, as
 * an update of the watch's own firmware leaves it beside JBM, then in the one they run. A watch
 * whose table at 0x0 is not as ftab_main_known() has it, or whose NAND the raw NAND only reads
 * (nand_info's read_only), is not known, whatever it is, and neither is one this build does not
 * serve, whose why names it. why, if not NULL, is set to why the model is not known, NULL if it is.
 *
 * @param why Set to why the model is not known, or NULL; may be NULL.
 *
 * @return The model, MODEL_UNKNOWN for one JBM does not know or this build does not serve.
 */
enum model model_detect(const char **why);

/**
 * @brief Whether the watch model_detect() last found is one JBM knows by its name, but of those
 * this build does not serve (model_installable()): a JBM of another build is the one for it.
 *
 * @return true for such a watch, false for any other, one JBM does not know too.
 */
bool model_unserved(void);

/**
 * @brief What model_detect() last read of the watch's own firmware, or of the device info block,
 * the partition table only from the firmware; NULL if nothing.
 *
 * @return What it read, or NULL.
 */
const struct vendor_info *model_vendor(void);

/**
 * What the watch's own firmware said of the watch, and its NAND's ID, into *d, for the device
 * info block the takeover writes (d->jbm left as it is): 0, or -ENOENT if it said nothing.
 */
struct devinfo;
/**
 * @brief Fill in the device info block's record (devinfo.h) from what model_detect() read of the
 *        watch's own firmware: its name, number and version, and the NAND's ID.
 *
 * @param d The record.
 *
 * @return 0, or -ENOENT if nothing was read.
 */
int model_devinfo(struct devinfo *d);

/**
 * @brief What the web page is told of the watch (dfu's DEVICE_INFO): the model's key, the NAND's ID
 * and geometry, the table in effect as model_detect() read it (ftab_read_effective()), and what it
 * read of the watch's own firmware; the version is left empty.
 *
 * @param m    The model.
 * @param info What the web page is told.
 */
void model_device_info(enum model m, struct dfu_device_info *info);

/**
 * @brief Whether JanusOS may be installed on the model.
 *
 * @param m The model.
 *
 * @return true for every model this build of JBM serves.
 */
bool model_installable(enum model m);

/**
 * @brief Its name, as printed and as the screen shows it.
 *
 * @param m The model.
 *
 * @return The name, "unknown" for MODEL_UNKNOWN.
 */
const char *model_name(enum model m);

/**
 * @brief Its key for the web page (tools/webota/src/watches.js): "hk10promax" and so on.
 *
 * @param m The model.
 *
 * @return The key.
 */
const char *model_key(enum model m);

#endif /* JBM_MODEL_H */
