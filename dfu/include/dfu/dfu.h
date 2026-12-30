/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The receiving end of SiFli's DFU protocol, as the stock Wearfit Pro app and webota
 * send it, and a backup of the whole NAND sent the other way.
 *
 * What arrives is a package, made by tools/webota/mkpkg.mjs or SiFli's own tools: a control
 * packet, encrypted with SiFli's sifli02 root key and signed with its RSA key, which lists the
 * images, and the images in packets of 2048 bytes, each with its SHA-256. Each image is written
 * as it comes, through the sink the caller gives, then read back whole and checked against the
 * signature in the control packet. Nothing is kept across a disconnect: the sender starts over.
 *
 * Only a client that the watch's user has allowed is listened to, over an encrypted session
 * (dfu/session.h).
 *
 * The sender's side is a GATT characteristic on BLE; here it is a link, which sends what this
 * end answers, and dfu_rx_input(), which takes one write from the sender. On the simulator a
 * recording of what webota sends stands in for the radio, see dfu_replay().
 *
 * Nothing here takes a lock or blocks: every call, and every callback, is on one thread, the
 * one that calls dfu_rx_input().
 */
#ifndef DFU_DFU_H
#define DFU_DFU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @name Result codes the sender is told, SiFli's own */
/** @{ */
#define DFU_ERR_NONE		  0 /**< Taken, or done. */
#define DFU_ERR_GENERAL		  1 /**< Failed, for none of the other reasons. */
#define DFU_ERR_PARAMETER_INVALID 2 /**< A message or a value in it this end does not take. */
#define DFU_ERR_SPACE_NOT_ENOUGH  3 /**< SiFli's: no room for the image. */
#define DFU_ERR_NOT_READY	  4 /**< Not now: ask again later. */
#define DFU_ERR_HW_VERSION	  5 /**< The package is not for this watch. */
#define DFU_ERR_FW_INVALID	  8 /**< An image does not match its signature. */
#define DFU_ERR_CONTROL_INVALID	  9 /**< The control packet does not open or check out. */
#define DFU_ERR_USER_REJECT	  11 /**< Turned down, or stopped, on the watch. */
#define DFU_ERR_UNEXPECT_STATE	  12 /**< Not a message for what this end is doing now. */
#define DFU_ERR_UPDATING	  14 /**< SiFli's "updating": a file the sender is to skip. */
#define DFU_ERR_MISS_PACKET	  15 /**< Packets lost, asked for again too often. */
#define DFU_ERR_FLASH		  16 /**< Writing the image, or reading it back, failed. */
/** @} */

/** @name Result codes of ours, past SiFli's: a client's trust (dfu/session.h) */
/** @{ */
#define DFU_ERR_NOT_TRUSTED 0x80 /**< The watch's user has not allowed this client. */
#define DFU_ERR_NOBODY	    0x81 /**< Nobody answered the question on the watch. */
/** @} */

/** @name Image ids, SiFli's for a NAND part (OTA_56X_NAND) */
/** @{ */
/** The main program: Janus, or JBM itself on the watch's own firmware */
#define DFU_IMG_HCPU 0
/** A file system image: Janus's /sys */
#define DFU_IMG_RES 3
/** Ours, in SiFli's range: JBM's own program, for JBM to update itself */
#define DFU_IMG_JBM 9
/** Ours: a program to load into RAM and start there, for development (jbm/jobs/ram.h) */
#define DFU_IMG_RAM 10
/**
 * Ours, past SiFli's range: Janus's /sys, only its pages that are not all 0xff
 * (jbm/jobs/install/sparse.h). A JBM from before it refuses the package, SiFli's ids going up
 * to 10, as it opens the control packet, before anything is written.
 */
#define DFU_IMG_SYS_SPARSE 11
/** @} */

/** Data bytes a packet carries, the last one of an image fewer */
#define DFU_PACKET_DATA 2048
/** Images a package may list */
#define DFU_MAX_IMAGES 4

/** An image a package carries. */
struct dfu_image {
	/** DFU_IMG_HCPU, DFU_IMG_RES or another of SiFli's ids, or one of ours */
	uint8_t id;
	/** Bytes of the image itself */
	uint32_t size;
};

/** Where this end's answers go: the characteristic the sender listens on. */
struct dfu_link {
	/**
	 * Send one notification of len bytes, at most @ref mtu; 0, or <0 if it could not be sent,
	 * which ends the transfer as a disconnect does.
	 */
	int (*send)(const void *buf, size_t len, void *user);
	/** The most bytes a notification carries: the ATT MTU less 3, 20 to 512 */
	uint16_t mtu;
	/**
	 * The other end is a program on this same computer, as a recording that is played: it is
	 * trusted and nothing is encrypted. Never for a link that somebody else can reach.
	 */
	bool local;
	void *user;
};

/**
 * What the images are written to, the caller's: it decides where each image goes and keeps
 * whatever must not be written from being written.
 */
struct dfu_sink {
	/**
	 * The images of a package, from its control packet once it checks out, before anything
	 * is erased: 0 to take the package, or a DFU_ERR_* code to refuse it with, which the
	 * sender is told: DFU_ERR_HW_VERSION for a watch the package is not for, as one of a
	 * model other than dfu_peer_model() or one not known.
	 */
	int (*prepare)(const struct dfu_image *imgs, size_t n, void *user);
	/**
	 * An image is about to come: make room for size bytes of it. 0, or <0: -EINTR stops the
	 * transfer, as write()'s does.
	 */
	int (*begin)(uint8_t img_id, uint32_t size, void *user);
	/**
	 * Bytes of the image from off: off grows by DFU_PACKET_DATA a call, from 0, and each byte
	 * is written once. 0, or <0: -EINTR stops the transfer at a safe point, as cancelled on
	 * the watch, the sender told DFU_ERR_USER_REJECT.
	 */
	int (*write)(uint8_t img_id, uint32_t off, const void *buf, size_t len, void *user);
	/** Read back what was written, to check the whole image. 0, or <0. */
	int (*read)(uint8_t img_id, uint32_t off, void *buf, size_t len, void *user);
	/** Bytes written so far of all the package's images; may be NULL. */
	void (*progress)(uint32_t done, uint32_t total, void *user);
	/**
	 * The transfer of a package prepare() took is over, once:
	 * 0 every image written, read back and matching its signature;
	 * -ECONNRESET the sender went away; -ECANCELED it gave up, or dfu_rx_stop();
	 * -EPROTO it sent what makes no sense; -EIO begin(), write() or read() failed;
	 * -EBADMSG an image read back does not match its signature; -EINTR begin() or write()
	 * stopped it.
	 * After anything but 0, what was written is not to be trusted.
	 */
	void (*end)(int status, void *user);
	void *user;
};

/**
 * @brief Start answering a sender.
 *
 * @param link  Where the answers go; kept until dfu_rx_stop().
 * @param sink  Where the images go; kept until dfu_rx_stop().
 *
 * @retval 0       Started.
 * @retval -EINVAL A callback is missing or the link's mtu is out of range.
 * @retval -EBUSY  Started already.
 */
int dfu_rx_start(const struct dfu_link *link, const struct dfu_sink *sink);

/** @brief Stop answering; a transfer under way ends with -ECANCELED. */
void dfu_rx_stop(void);

/**
 * @brief One write of the sender's to the characteristic.
 *
 * Answers go out through the link before this returns, and the sink's callbacks are called
 * from here.
 *
 * @param buf The bytes written.
 * @param len How many.
 */
void dfu_rx_input(const void *buf, size_t len);

/** @brief The sender has gone: a transfer under way ends with -ECONNRESET. */
void dfu_rx_disconnected(void);

/**
 * @brief Check for periodic work under the same lock as dfu_rx_input().
 * @return True while a connected peer needs log or view updates.
 */
bool dfu_rx_poll_needed(void);

/**
 * @brief Check link activity under the same lock as dfu_rx_input().
 * @return True for a live view, transfer or incomplete message.
 */
bool dfu_rx_busy(void);

/**
 * The NAND, for a backup of it as it is: every page of every block with its spare bytes, read past
 * the bad block layer, bad blocks too.
 */
struct dfu_backup {
	/** Data bytes of a page, up to 4096 */
	uint32_t page_size;
	/** Spare bytes of a page, up to 256 */
	uint32_t spare_size;
	uint32_t pages_per_block;
	uint32_t blocks;
	/** The chip's ID bytes, as it answers the READ ID command */
	uint8_t nand_id[8];
	uint8_t nand_id_len;
	/**
	 * A page's data and spare bytes, as nand_read() of janus/drivers/nand.h: >= 0 bits the ECC
	 * corrected, -EBADMSG more than it corrects (the bytes are sent all the same, marked),
	 * another <0 the page could not be read
	 */
	int (*read_page)(uint32_t block, uint32_t page, void *data, void *spare, void *user);
	/** 1 if the block is marked bad, 0 if not, <0 if that cannot be read */
	int (*is_bad)(uint32_t block, void *user);
	/**
	 * Pages sent so far of those the receiver reads, as BACKUP_INFO tells them, else of
	 * pages_per_block * blocks; may be NULL
	 */
	void (*progress)(uint32_t done, uint32_t total, void *user);
	/**
	 * The receiver says the backup is over: 0 it has the whole of it; else why not,
	 * -ECANCELED it was stopped, -EBADMSG a page did not come whole, -EIO this end could not
	 * read, -ENOSPC the receiver could not keep it, -EXDEV it was another chip's
	 */
	void (*end)(int status, void *user);
	void *user;
};

/**
 * @brief Let the receiver read the NAND: a backup was agreed to on the watch.
 *
 * Until this or dfu_backup_decline() is called, the receiver is told to wait.
 *
 * @param b  The NAND; kept until dfu_backup_decline() or the backup ends.
 *
 * @retval 0       Offered.
 * @retval -EINVAL The page or the spare bytes are too big, or a callback is missing.
 */
int dfu_backup_offer(const struct dfu_backup *b);

/** @brief A backup was turned down on the watch, or it is over: the receiver is told so. */
void dfu_backup_decline(void);

/** Bytes of the ftab in effect a device info carries: its magic and 16 partitions */
#define DFU_INFO_FTAB 260

/** Bytes of a model name, with the NUL */
#define DFU_INFO_NAME 24
/** Bytes of a version, with the NUL, before version 6 of the device info */
#define DFU_INFO_VERSION 32
/** Bytes of the whole version, from version 6 (the first DFU_INFO_VERSION - 1 before) */
#define DFU_INFO_VERSION_FULL 48

/** Bytes of the name the watch's own firmware gives the watch, from version 6, with the NUL */
#define DFU_INFO_VENDOR_NAME 32
/** Bytes of the version of the watch's own firmware, from version 6, with the NUL */
#define DFU_INFO_VENDOR_VERSION 16
/** Bytes of a partition's name in its partition table, from version 6, with the NUL */
#define DFU_INFO_PART_NAME 24
/** The original partitions a device info carries */
#define DFU_INFO_PARTS 16

/** @name The program on the watch that answers */
/** @{ */
#define DFU_INFO_JBM   0 /**< JBM. */
#define DFU_INFO_JANUS 1 /**< JanusOS. */
/** @} */

/** @name What the program takes, struct dfu_device_info's flags */
/** @{ */
/** The program takes a program to load into RAM (DFU_IMG_RAM) */
#define DFU_INFO_RAM_LOAD 0x01
/**
 * The program takes requests for the user's resource files, struct dfu_control's resource; only a
 * JanusOS built for development does
 */
#define DFU_INFO_RESOURCES 0x02
/**
 * The program takes only a client that its user has allowed (dfu/session.h). Set by the receiver
 * itself, as the next one is.
 */
#define DFU_INFO_SESSION 0x04
/** The watch's other program is at another Bluetooth address, dfu_session_ops's moves */
#define DFU_INFO_MOVES 0x08
/** @} */

/** What the receiver tells of the watch when asked, before any backup or package. */
struct dfu_device_info {
	/**
	 * The model the program takes the watch for, as tools/webota/src/watches.js names them:
	 * "hk10promax", "dev" or "unknown"
	 */
	char model[DFU_INFO_NAME];
	/** The program's version, any text */
	char version[DFU_INFO_VERSION_FULL];
	/** The chip's ID bytes, as dfu_backup has them; none from JanusOS */
	uint8_t nand_id[8];
	uint8_t nand_id_len;
	/** DFU_INFO_JBM or DFU_INFO_JANUS */
	uint8_t program;
	/**
	 * The first bytes of the ftab in effect, the backup at the NAND's 0x20000 where that reads,
	 * else the one at 0x0; 0 if neither could be read
	 */
	uint8_t ftab[DFU_INFO_FTAB];
	uint16_t ftab_len;
	/**
	 * The chip's geometry as its driver reads it, as dfu_backup has it; all 0 where the
	 * program does not read the chip (JanusOS, or a JBM without its NAND device)
	 */
	uint32_t page_size;
	uint32_t spare_size;
	uint32_t pages_per_block;
	uint32_t blocks;
	/** DFU_INFO_RAM_LOAD and so on, what the program takes */
	uint8_t flags;
	/**
	 * What the watch's own firmware says of the watch, as JBM read it: its name, its
	 * number of the model and its version; "" and 0 if nothing was read
	 */
	char vendor_name[DFU_INFO_VENDOR_NAME];
	uint32_t vendor_type_id;
	char vendor_version[DFU_INFO_VENDOR_VERSION];
	/** Its partitions of the NAND, as its partition table has them: offset and size in bytes */
	uint8_t parts;
	struct {
		char name[DFU_INFO_PART_NAME];
		uint32_t base;
		uint32_t size;
	} part[DFU_INFO_PARTS];
	/**
	 * The version of the JBM beside the JanusOS that answers, the version alone ("0.0.2"); ""
	 * where it is not known, or not yet, and from JBM, whose own is in version
	 */
	char boot_manager[DFU_INFO_VERSION_FULL];
};

/**
 * @brief Say what the receiver tells of the watch when the sender asks (DEVICE_INFO).
 *
 * Until it is called the sender is told to wait. Call it while the receiver is stopped, on the
 * link's thread, or, to put another one in the place of the one told so far, on any thread: an
 * answer that is being made then is all of the one before, which has to stay as it was.
 *
 * @param info  The watch; kept until the next call. NULL to tell nothing again.
 *
 * @retval 0       Kept.
 * @retval -EINVAL A name or a version has no NUL, an ID or the ftab is too long, or the
 *                 program is none of DFU_INFO_*.
 */
int dfu_set_device_info(const struct dfu_device_info *info);

/**
 * @brief The model the sender said it was sending for, when it last asked (DEVICE_INFO).
 *
 * @return The name, "" if it has not said since dfu_rx_start(): a sender that does not ask,
 *         as the phone app, or one of an older page.
 */
const char *dfu_peer_model(void);

/** Bytes of a view's why, with the NUL */
#define DFU_VIEW_WHY 64

/** @name A view's flags */
/** @{ */
#define DFU_VIEW_CHARGING    0x01 /**< On the charger. */
#define DFU_VIEW_CAN_BOOT    0x02 /**< On the menu: JanusOS can be started. */
#define DFU_VIEW_CAN_INSTALL 0x04 /**< On the menu: JanusOS can be installed, the watch known. */
#define DFU_VIEW_INSTALLED   0x08 /**< On the menu: JanusOS is installed. */
/**
 * The flash is only read: the menu has the backup, the restore of the watch's own firmware, the
 * restart and powering off only. An older JBM refuses the restore there
 */
#define DFU_VIEW_BACKUP_ONLY 0x10
/** Nor can it be backed up or given back: the menu has the restart and powering off only */
#define DFU_VIEW_NO_BACKUP 0x20
/** The watch is taken over, the watch's own firmware gone: the menu has no restore of it */
#define DFU_VIEW_TAKEN_OVER 0x40
/** Waiting for the page to start reading, before the first progress report */
#define DFU_VIEW_BACKUP_WAIT 0x80
/** @} */

/** What JBM's screen shows, as the web page is sent it (VIEW). */
struct dfu_view {
	/** Changes each time anything below does */
	uint32_t seq;
	/** The screen, as JBM numbers them */
	uint8_t screen;
	/** The battery's charge in percent, 0xff if not known */
	uint8_t battery;
	/** DFU_VIEW_* */
	uint8_t flags;
	/** Of the step under way, 0 to 100 */
	uint8_t percent;
	/**
	 * Of the step under way, counted: the blocks erased, done of total, while it erases; on the
	 * menu, 0 of 1 while the JanusOS installed is read back, DFU_VIEW_CAN_BOOT not known yet
	 */
	uint16_t done;
	uint16_t total;
	/** What went wrong, on the screens that say; NUL-terminated */
	char why[DFU_VIEW_WHY];
};

/** JBM, as the web page sees and answers it, JBM's. */
struct dfu_remote {
	/** The view as it is now */
	void (*view)(struct dfu_view *v, void *user);
	/**
	 * The page's answer, and the screen it was given on, as JBM numbers them:
	 * DFU_ERR_NONE taken, or the DFU_ERR_* the page is told, DFU_ERR_PARAMETER_INVALID for
	 * one it does not have, DFU_ERR_UNEXPECT_STATE for a screen not shown now
	 */
	int (*answer)(uint8_t answer, uint8_t screen, void *user);
	void *user;
};

/**
 * @brief Let the web page see JBM's screen and answer it (VIEW_GET, ANSWER).
 *
 * Until it is called the page is told to wait. Call it while the receiver is stopped, or on
 * the link's thread; the callbacks are called on the link's thread.
 *
 * @param r  JBM; kept until the next call. NULL to stop again.
 */
void dfu_remote_set(const struct dfu_remote *r);

/**
 * @brief Send the page the view again if it has changed since it was last sent.
 *
 * Only once the page has asked for it on this link. Call it on the link's thread, as often as
 * the page is to keep up: every 100 ms or so.
 */
void dfu_remote_poll(void);

/** @name Where the program restarts into (REBOOT) */
/** @{ */
/** The program again: JanusOS, or JBM */
#define DFU_REBOOT_AGAIN 0
/** JBM, its menu open */
#define DFU_REBOOT_JBM 1
/** @} */

/** The program on the watch, as the web page tells it what to do. */
struct dfu_control {
	/** Optional development file operation. Returns bytes written or negative errno. */
	int (*resource)(const uint8_t *req, size_t len, uint8_t *out, size_t cap);
	/**
	 * Restart into DFU_REBOOT_*, once the answer is out, so not at once: DFU_ERR_NONE taken,
	 * or the DFU_ERR_* the page is told
	 */
	int (*reboot)(uint8_t into, void *user);
	void *user;
};

/**
 * @brief Let the web page restart the program (REBOOT).
 *
 * Until it is called the page is told to wait: so is it, for good, by a program that never
 * calls it, as JBM, whose own screen restarts it. Call it while the receiver is stopped, or on the
 * link's thread; the callback is called on the link's thread.
 *
 * @param c  The program; kept until the next call. NULL to stop again.
 */
void dfu_control_set(const struct dfu_control *c);

/** LOG_SUBSCRIBE's from for what is logged from now on only */
#define DFU_LOG_NEW UINT64_MAX
/** Bytes of a crash record, as dfu_log's crash() lays it out, at most */
#define DFU_LOG_CRASH_MAX 4096

/**
 * The program's log, as the web page subscribes to it, and its last crash (LOG_SUBSCRIBE,
 * CRASH_GET): a ring of bytes, numbered from the first ever logged, of which the newest are
 * held.
 */
struct dfu_log {
	/**
	 * Up to len bytes of the log from seq on, into buf: how many. *from is set to the number
	 * of the first, which is past seq if those before it are no longer held.
	 */
	size_t (*read)(uint64_t seq, void *buf, size_t len, uint64_t *from, void *user);
	/** The number the next byte logged gets; *session is set to the program's session */
	uint64_t (*end)(uint32_t *session, void *user);
	/** The crash record, laid out for the page, into buf: its bytes, 0 if there is none */
	size_t (*crash)(void *buf, size_t size, void *user);
	void *user;
};

/**
 * @brief Let the web page read the log and the crash record.
 *
 * Until it is called the page is told to wait. Call it while the receiver is stopped, or on
 * the link's thread; the callbacks are called on the link's thread.
 *
 * @param l  The log; kept until the next call. NULL to stop again.
 */
void dfu_log_set(const struct dfu_log *l);

/**
 * @brief Send the page what has been logged since it was last sent, if it has subscribed.
 *
 * Call it on the link's thread, as often as the page is to keep up: every 100 ms or so.
 *
 * @return The LOG_DATA messages sent; a poll sends a few at most.
 */
int dfu_log_poll(void);

/** Bytes of a command line the web page sends, at most */
#define DFU_SHELL_LINE 255
/** Bytes of a command's output it is sent back, at most */
#define DFU_SHELL_OUTPUT 2048

/** A command line on the watch, a development build's (SHELL_RUN). */
struct dfu_shell {
	/**
	 * Run line, NUL-terminated, and put what it printed in out, up to size bytes: *len is set
	 * to how many, *cut if there was more. The command's own return.
	 */
	int (*run)(const char *line, char *out, size_t size, size_t *len, bool *cut, void *user);
	void *user;
};

/**
 * @brief Let the web page run commands.
 *
 * Until it is called the page is told there is no shell. Call it while the receiver is
 * stopped, or on the link's thread; the callback is called on the link's thread.
 *
 * @param sh  The shell; kept until the next call. NULL to stop again.
 */
void dfu_shell_set(const struct dfu_shell *sh);

/**
 * @brief Play a recording of a sender to the receiver, and check its answers.
 *
 * A recording, as tools/webota/record.mjs makes them: the bytes "JDFR", a version byte (1), a
 * spare byte, the link's mtu (2 bytes), then records, each a type byte, a spare byte, a 2-byte
 * length and that many bytes; all numbers little-endian. Types:
 * 1 a write of the sender's, fed to dfu_rx_input(), and dfu_log_poll() called till it sends
 *   nothing;
 * 2 an answer expected next: its message id (2 bytes), how many bytes its result code has
 *   (1 byte: 0 not checked, 1 or 2), a spare byte, the code (2 bytes);
 * 3 an answer expected next, the whole message as it must be;
 * 4 the sender goes away, as dfu_rx_disconnected().
 * Answers are compared as whole messages, put together from the notifications they took.
 *
 * Starts the receiver with its own link and the given sink, and stops it again.
 *
 * @param rec   The recording.
 * @param len   Its bytes.
 * @param sink  Where the images go.
 * @param why   Where to say what went wrong, may be NULL.
 * @param size  Bytes at why.
 *
 * @retval 0       Every answer as the recording has it, and no other.
 * @retval -EINVAL Not a recording, or one cut short.
 * @retval -EBUSY  The receiver is started already.
 * @retval -EPROTO An answer is not the one recorded, or missing, or one too many.
 */
int dfu_replay(const uint8_t *rec, size_t len, const struct dfu_sink *sink, char *why, size_t size);

/**
 * @brief Play a recording as dfu_replay() does, the receiver left running at its end.
 *
 * As a sender gone quiet leaves it, the link up: what came in is not ended. The next replay,
 * or dfu_rx_stop(), stops it.
 *
 * @param rec  The recording.
 * @param len  Its bytes.
 * @param sink Where the images go.
 * @param why  Where to say what went wrong, may be NULL.
 * @param size Bytes at why.
 *
 * @return As dfu_replay().
 */
int dfu_replay_held(const uint8_t *rec, size_t len, const struct dfu_sink *sink, char *why,
		    size_t size);

/**
 * @brief Give a recording's bytes, for dfu_replay_read().
 *
 * @param off  Where they are in the recording.
 * @param buf  Where they go.
 * @param len  How many.
 * @param user The caller's.
 *
 * @return 0, or anything else if they do not read, which ends the replay.
 */
typedef int (*dfu_replay_read_fn)(size_t off, void *buf, size_t len, void *user);

/**
 * @brief Play a recording as dfu_replay() does, read a record at a time as it is played.
 *
 * For one larger than the RAM: a package as it is given out, its /sys in it.
 *
 * @param read Gives its bytes.
 * @param user For read.
 * @param len  The recording's bytes.
 * @param sink Where the images go.
 * @param why  Where to say what went wrong, may be NULL.
 * @param size Bytes at why.
 *
 * @return As dfu_replay(), and -EIO if its first bytes do not read, -EINVAL if later ones do not.
 */
int dfu_replay_read(dfu_replay_read_fn read, void *user, size_t len, const struct dfu_sink *sink,
		    char *why, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* DFU_DFU_H */
