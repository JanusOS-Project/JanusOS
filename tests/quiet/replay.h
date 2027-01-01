/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A story of Do Not Disturb as a line of words, told to the rules and to the oracle at once. After
 * each word the two have to agree about everything that is published. The table is made of such
 * lines, and a random story that fails is printed as one, to be put into the table as it is.
 *
 *   zone=NAME          the watch is in that zone from now on. Europe/London at first
 *   at=TIME            a watch without anything stored, and the clock set to TIME. The beginning
 *   unset              the same with a clock that nobody ever set
 *   wait=N             N minutes go by, and the service looks at each
 *   restart=N          the watch is off for N minutes and starts again
 *   lost=N             the same, and the clock has lost the time meanwhile
 *   rtc=TIME           the watch starts again and its clock shows TIME, whyever
 *   set=TIME           somebody sets the clock to TIME
 *   adjust=S           somebody sets it S seconds ahead, or back
 *   daily=on, off      the period is turned on or off
 *   daily=H:MM-H:MM    it has other times
 *   off hour morning good period
 *                      the user chooses that; with a ! in front it has to be refused
 *   =on,WHEN  =later,WHEN  =off
 *                      what quiet/now has to say
 *   ?CHOICE,WHEN       what quiet/choices has to say of a choice; ?CHOICE,no if it cannot be chosen
 *                      and !?CHOICE if it is not there
 *
 * TIME is YYYY-MM-DDTHH:MM, with or without :SS, by the clock on the wall. WHEN is H:MM today,
 * H:MM+1 tomorrow, H:MM+2 later, or never.
 */
#ifndef TESTS_QUIET_REPLAY_H
#define TESTS_QUIET_REPLAY_H

#include "oracle.h"
#include "quiet/rules.h"

#define WORD_MAX  48
#define STORY_MAX 1024

struct watch {
	struct quiet_state state;
	struct dc_settings_quiet period;
	/* One of a few that stay where they are, so that the oracle can tell two by the address */
	const char *zone;
	int64_t clock_s;
	bool set;
	struct oracle oracle;
	/* Why it failed */
	char why[160];
};

extern int test_failures;

/* One word. false if the rules, the oracle or the expectation disagree: `why` says how */
bool replay_word(struct watch *w, const char *word);
/* A whole line from the beginning. Prints and counts the first failure; false then */
bool replay(const char *name, const char *story);

/* A local time of the watch as in a story, to a buffer of WORD_MAX with what goes before it */
void replay_time(const struct watch *w, const char *before, int64_t clock_s, char *word);
/* What the rules say now */
void replay_now(const struct watch *w, struct dc_quiet_now *now);

/* Checks of the table and of random stories */
void test_table(void);
void test_random(void);

#endif /* TESTS_QUIET_REPLAY_H */
