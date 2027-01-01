// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The rules of docs/architecture/quiet.md, a line or more for each, in the words of replay.h. The
 * oracle listens to each line as well.
 */
#include "replay.h"

#include <stdio.h>

/* A winter's day in London, whose clock then shows UTC */
#define DAY    "at=2026-12-27T"
#define NIGHTS " daily=22:00-7:00 daily=on "

/* The evenings before London's clocks go forward at 1:00 and back at 2:00 */
#define SPRING "at=2026-03-28T"
#define AUTUMN "at=2026-10-24T"

static const struct {
	const char *rule, *story;
} lines[] = {
	/* What there is at first, and the three looks */
	{ "off at first, 22:00 to 7:00 once it is on",
	  DAY "12:00 =off daily=on =later,22:00 wait=599 =later,22:00 wait=1 =on,7:00+1" },
	{ "on needs no period", DAY "14:00 good =on,never restart=20000 =on,never" },

	/* The period holds its beginning and not its end */
	{ "a night over midnight", DAY "21:59" NIGHTS "=later,22:00 wait=1 =on,7:00+1 wait=119 "
				       "=on,7:00+1 wait=1 =on,7:00 wait=419 =on,7:00 wait=1 "
				       "=later,22:00" },
	{ "a night at noon", DAY "11:59 daily=12:00-14:00 daily=on =later,12:00 wait=1 =on,14:00 "
				 "wait=119 =on,14:00 wait=1 =later,12:00+1" },
	{ "a night that ends at midnight", DAY "23:59 daily=22:00-0:00 daily=on =on,0:00+1 wait=1 "
					       "=later,22:00" },
	{ "a night that begins at midnight", DAY "23:59 daily=0:00-6:00 daily=on =later,0:00+1 "
						 "wait=1 =on,6:00" },
	{ "a day but for a minute", DAY "11:59 daily=12:00-11:59 daily=on =later,12:00 wait=1 "
					"=on,11:59+1 wait=720 =on,11:59" },

	/* Off */
	{ "off ends a manual time", DAY "14:00 good off =off hour off =off" },
	{ "off ends an hour, and the night comes as ever",
	  DAY "21:30" NIGHTS "hour wait=15 off =later,22:00 wait=14 =later,22:00 wait=1 "
	      "=on,7:00+1" },
	{ "off skips the night that now is in, and only that",
	  DAY "23:00" NIGHTS "off =later,22:00+1 wait=60 =later,22:00 restart=419 =later,22:00 "
	      "wait=1 =later,22:00 restart=899 =later,22:00 wait=1 =on,7:00+1" },
	{ "off in the first minute of a night", DAY "22:00" NIGHTS "off =later,22:00+1" },
	{ "off in the last minute of a night",
	  DAY "6:59" NIGHTS "=on,7:00 off =later,22:00 wait=1 =later,22:00" },
	{ "off skips the night also if a manual time turned it on", DAY
	  "21:30" NIGHTS "hour wait=40 =on,7:00+1 off =later,22:00+1 restart=110 =later,22:00" },
	{ "off in a manual time within a skipped night leaves the skip",
	  DAY "23:00" NIGHTS "off wait=30 hour wait=15 off =later,22:00+1" },
	{ "off when the manual time goes on past the night",
	  DAY "6:30" NIGHTS "hour =on,7:30 off =later,22:00 wait=30 =later,22:00" },

	{ "off before a night that is skipped already leaves the skip",
	  DAY "23:00" NIGHTS "off set=2026-12-27T21:00 hour off =later,22:00+1" },

	/* For an hour */
	{ "an hour in the afternoon",
	  DAY "14:00" NIGHTS "?hour,15:00 hour =on,15:00 wait=59 =on,15:00 wait=1 =later,22:00 "
	      "restart=420 =on,7:00+1" },
	{ "an hour that a night takes over",
	  DAY "21:30" NIGHTS "?hour,7:00+1 hour =on,7:00+1 wait=30 =on,7:00+1 wait=30 =on,7:00+1" },
	{ "an hour that ends as a night begins",
	  DAY "21:00" NIGHTS "?hour,7:00+1 hour wait=60 =on,7:00+1" },
	{ "an hour that ends a minute before a night",
	  DAY "20:59" NIGHTS "?hour,21:59 hour wait=59 =on,21:59 wait=1 =later,22:00" },
	{ "an hour over a whole short night",
	  DAY "21:30 daily=22:00-22:15 daily=on ?hour,22:30 hour wait=45 =on,22:30 wait=15 "
	      "=later,22:00+1" },
	{ "an hour in a skipped night keeps the skip",
	  DAY "23:00" NIGHTS "off wait=30 ?hour,0:30+1 hour =on,0:30+1 wait=59 =on,0:30 wait=1 "
	      "=later,22:00" },
	{ "an hour that goes on past a skipped night",
	  DAY "23:00" NIGHTS "off restart=450 ?hour,7:30 hour =on,7:30 wait=30 =on,7:30 wait=30 "
	      "=later,22:00" },
	{ "an hour chosen again begins anew", DAY "14:00 hour wait=30 hour =on,15:30" },
	{ "an hour over midnight, with a start in it and the clock set 10 minutes on after that",
	  DAY "23:40 hour =on,0:40+1 restart=30 =on,0:40 set=2026-12-28T00:20 =on,0:50 wait=29 "
	      "=on,0:50 wait=1 =off" },

	/* Until 9:00 */
	{ "until 9:00 before 8:00 is today's",
	  DAY "0:00 ?morning,9:00 wait=479 ?morning,9:00 morning =on,9:00 restart=60 =on,9:00 "
	      "wait=1 =off" },
	{ "until 9:00 from 8:00 on is tomorrow's",
	  DAY "8:00 ?morning,9:00+1 morning =on,9:00+1 restart=60 =on,9:00+1 restart=1439 =on,9:00 "
	      "wait=1 =off" },
	{ "until 9:00 in the evening", DAY "23:59 ?morning,9:00+1 morning wait=1 =on,9:00" },

	/* Until turned off */
	{ "for good", DAY "14:00 ?good,never good =on,never wait=60 =on,never off =off" },

	/* Until the period ends */
	{ "until the period ends, in a skipped night, gives that back",
	  DAY "23:00" NIGHTS "off wait=30 ?period,7:00+1 period =on,7:00+1 restart=449 =on,7:00 "
	      "wait=1 =later,22:00" },
	{ "and with the skip the manual time goes",
	  DAY "6:30" NIGHTS "off hour =on,7:30 period =on,7:00 wait=30 =later,22:00" },
	{ "until the period ends, in no night, is until the end of the next one",
	  DAY "14:00" NIGHTS "?period,7:00+1 period =on,7:00+1 restart=480 =on,7:00+1 restart=539 "
	      "=on,7:00 wait=1 =later,22:00" },
	{ "in the minute a night ends the next one is tomorrow's",
	  DAY "7:00" NIGHTS "?period,7:00+1 daily=12:00-14:00 ?period,14:00 restart=420 "
	      "?period,14:00+1" },
	{ "it does not follow a period that changes later",
	  DAY "14:00" NIGHTS "period daily=22:00-6:00 =on,7:00+1 daily=off =on,7:00+1" },

	/* Which choices there are */
	{ "three without a period",
	  DAY "14:00 ?hour,15:00 ?morning,9:00+1 ?good,never !?period !period" },
	{ "two with one", DAY "14:00" NIGHTS "?hour,15:00 ?period,7:00+1 !?morning !?good !morning "
			      "!good =later,22:00" },
	{ "both also in a night that is skipped, a minute before its end",
	  DAY "6:59" NIGHTS "off ?hour,7:59 ?period,7:00 !?morning !?good" },
	{ "a choice asked before the period was turned on and used after it is refused",
	  DAY "14:00 ?good,never" NIGHTS "!good =later,22:00" },
	{ "a choice asked before a night begins and used in it",
	  DAY "21:59" NIGHTS "?period,7:00+1 wait=1 =on,7:00+1 period =on,7:00+1 daily=off =off" },
	{ "a choice asked in a skipped night and used after it",
	  DAY "6:59" NIGHTS "off ?period,7:00 wait=1 period =on,7:00+1" },
	{ "until 9:00 asked at 7:59 and used at 8:00",
	  DAY "7:59 ?morning,9:00 wait=1 morning =on,9:00+1" },

	/* The period is turned on and off */
	{ "turned on in a night", DAY "23:00 daily=on =on,7:00+1" },
	{ "turned on in the last minute of one, and in the first after it",
	  DAY "6:59 daily=on =on,7:00 daily=off =off wait=1 daily=on =later,22:00" },
	{ "turned on before a night while it is on for good: until the end of the next",
	  DAY "14:00 good daily=on =on,7:00+1 daily=off =on,7:00+1" },
	{ "turned on in a night while it is on for good: until its end",
	  DAY "3:00 good daily=on =on,7:00 off =later,22:00" },
	{ "turned on while it is on for an hour, which stays",
	  DAY "14:00 hour wait=10 daily=on =on,15:00 wait=50 =later,22:00" },
	{ "turned off in a night", DAY "23:00" NIGHTS "daily=off =off" },
	{ "turned off in a night that is skipped: turned on again it is on",
	  DAY "23:00" NIGHTS "off daily=off =off wait=5 daily=on =on,7:00+1" },
	{ "turned off while it is on for an hour, which stays",
	  DAY "23:00" NIGHTS "off hour daily=off =on,0:00+1 wait=60 =off" },

	/* It has other times */
	{ "a skipped night with a later end is skipped until that",
	  DAY "23:00" NIGHTS "off daily=22:00-8:00 =later,22:00+1 restart=539 =later,22:00 wait=1 "
	      "=later,22:00 restart=839 wait=1 =on,8:00+1" },
	{ "a skipped night with an earlier end, and the next one is not skipped",
	  DAY "23:00" NIGHTS "off daily=22:00-6:00 restart=419 =later,22:00 daily=6:30-6:45 "
	      "=later,6:30 restart=31 =on,6:45" },
	{ "a skipped night with another beginning, now still being in it",
	  DAY "23:00" NIGHTS "off daily=22:59-7:00 =later,22:59+1" },
	{ "a skipped night that now is not in any more: the skip goes",
	  DAY "23:00" NIGHTS "off daily=23:01-7:00 =later,23:01 daily=22:00-7:00 =on,7:00+1" },
	{ "the same times again change nothing",
	  DAY "23:00" NIGHTS "off daily=22:00-7:00 daily=on =later,22:00+1" },
	{ "and do not either before the night that is skipped",
	  DAY "23:00" NIGHTS "off set=2026-12-27T21:00 daily=22:00-7:00 =later,22:00+1" },
	{ "other times in another night than the skipped one: the skip goes, that night stays",
	  DAY "23:00" NIGHTS "off set=2026-12-27T6:00 =on,7:00 daily=22:00-6:30 =on,6:30 wait=30 "
	      "=later,22:00" },
	{ "two changes in one minute, from the watch and from the phone",
	  DAY "23:00" NIGHTS "off daily=22:00-6:00 daily=21:00-8:00 =later,21:00+1 daily=off "
	      "daily=on =on,8:00+1" },
	{ "a night that is on takes another end at once",
	  DAY "23:00" NIGHTS "daily=22:00-23:30 =on,23:30 daily=22:00-23:00 =later,22:00+1" },

	/* A clock that was never set */
	{ "no clock: the period does nothing, the manual time works",
	  "unset daily=on =off wait=1320 =off ?hour,23:00 hour =on,23:00 wait=60 =off" },
	{ "no clock: until 9:00 is there and cannot be chosen",
	  "unset ?hour,1:00 ?morning,no ?good,never !?period !morning !period =off" },
	{ "no clock, with a period: the same choices", "unset daily=on ?morning,no ?good,never" },
	{ "the first time that is set leaves an hour what is left of it",
	  "unset daily=on hour wait=20 set=2026-12-27T14:00 =on,14:40 wait=40 =later,22:00" },
	{ "the first time that is set gives for good an end",
	  "unset daily=on good =on,never set=2026-12-27T14:00 =on,7:00+1" },
	{ "and leaves it for good without a period", "unset good set=2026-12-27T14:00 =on,never" },
	{ "the first time that is set is in a night",
	  "unset daily=on set=2026-12-27T6:59 =on,7:00" },

	/* The clock is set */
	{ "an hour is a length when the clock is set back, and forward",
	  DAY "14:00 hour wait=20 set=2026-12-27T9:00 =on,9:40 set=2026-12-28T3:00 =on,3:40 "
	      "wait=39 =on,3:40 wait=1 =off" },
	{ "an hour is a length when the clock is set by seconds",
	  DAY "14:00 hour adjust=25 =on,15:00 wait=59 =on,15:00 wait=1 =off" },
	{ "seconds add up",
	  DAY "14:00 hour adjust=20 adjust=20 =on,15:01 adjust=-20 adjust=-20 =on,15:00" },
	{ "until 9:00 is a time of the clock",
	  DAY "14:00 morning set=2026-12-27T18:00 =on,9:00+1 set=2026-12-28T8:59 =on,9:00 wait=1 "
	      "=off" },
	{ "until 9:00 is over when the clock is set past it",
	  DAY "14:00 morning set=2026-12-28T9:00 =off" },
	{ "the clock is set into a night and out of it",
	  DAY "14:00" NIGHTS "set=2026-12-27T22:00 =on,7:00+1 set=2026-12-28T7:00 =later,22:00" },
	{ "a skipped night stays skipped when the clock is set within it",
	  DAY "23:00" NIGHTS "off set=2026-12-28T6:59 =later,22:00 set=2026-12-27T22:00 "
	      "=later,22:00+1" },
	{ "and when it is set to before it: that night is still the one",
	  DAY "23:00" NIGHTS "off set=2026-12-27T21:00 =later,22:00+1 wait=60 =later,22:00+1" },
	{ "but the night before it is another one",
	  DAY "23:00" NIGHTS "off set=2026-12-27T6:00 =on,7:00 wait=60 =later,22:00+1" },
	{ "a skip is over when the clock is set past the night",
	  DAY "23:00" NIGHTS "off set=2026-12-28T7:00 set=2026-12-27T23:00 =on,7:00+1" },

	/* The zone changes */
	{ "a night goes by the new zone",
	  DAY "14:00" NIGHTS "zone=UTC+08:00 =on,7:00+1 zone=UTC-05:00 =later,22:00" },
	{ "an hour stays an hour in another zone",
	  DAY "14:00 hour zone=UTC+08:00 =on,23:00 wait=60 =off" },
	{ "until 9:00 is 9:00 in the new zone",
	  DAY "14:00 morning zone=UTC+08:00 =on,9:00+1 zone=UTC-05:00 =on,9:00+1" },
	{ "a skipped night ends by the new zone",
	  DAY "23:00" NIGHTS "off zone=UTC-02:00 =later,22:00+1 zone=UTC+07:00 =later,22:00" },

	/* What is stored */
	{ "a restart in a skipped night does not turn it on",
	  DAY "23:00" NIGHTS "off restart=0 =later,22:00+1 restart=479 =later,22:00 restart=1 "
	      "=later,22:00 restart=900 =on,7:00+1" },
	{ "an hour that ended while the watch was off",
	  DAY "14:00 hour restart=59 =on,15:00 restart=1 =off" },
	{ "a skip from days ago", DAY "23:00" NIGHTS "off restart=10080 =on,7:00+1" },
	{ "26 hours ahead a moment stays", DAY "8:00 morning set=2026-12-27T7:00 =on,9:00+1" },
	{ "more than that it goes", DAY "8:00 morning set=2026-12-27T6:59 =off" },
	{ "a skip that is further ahead goes too",
	  DAY "23:00" NIGHTS "off set=2026-12-27T5:00 set=2026-12-27T23:00 =later,22:00+1 "
	      "set=2026-12-27T4:59 set=2026-12-27T23:00 =on,7:00+1" },
	{ "an hour of a clock that was far wrong",
	  "at=2035-01-01T12:00 hour rtc=2026-12-27T14:00 =off" },
	{ "a clock that lost the time: moments go, for good stays",
	  DAY "14:00 morning lost=5 =off at=2026-12-27T14:00 hour lost=0 =off "
	      "at=2026-12-27T14:00 good lost=5 =on,never" },
	{ "and so does a skip", DAY "23:00" NIGHTS "off lost=5 set=2026-12-27T23:10 =on,7:00+1" },

	{ "also one that the clock would take for its own as it begins anew",
	  "at=2000-01-01T23:00" NIGHTS "off lost=1380 set=2000-01-01T23:00 =on,7:00+1" },
	{ "a restart without a clock: nobody knows what is left of an hour",
	  "unset hour restart=5 =off good restart=5 =on,never" },

	/* Summer time begins: after 0:59 comes 2:00 */
	{ "a night an hour shorter",
	  SPRING "22:00" NIGHTS "=on,7:00+1 restart=479 =on,7:00 wait=1 =later,22:00" },
	{ "an hour is an hour", "at=2026-03-29T0:30 ?hour,2:30 hour wait=59 =on,2:30 wait=1 =off" },
	{ "a night that would end in the hour that is not there ends with it",
	  SPRING "23:00 daily=22:00-1:30 daily=on =on,2:00+1 wait=119 =on,2:00 wait=1 "
		 "=later,22:00" },
	{ "and one that is skipped too",
	  SPRING "23:00 daily=22:00-1:30 daily=on off wait=119 =later,22:00 ?period,2:00 wait=1 "
		 "?period,1:30+1" },
	{ "a night that would begin in it begins with it",
	  SPRING "23:00 daily=1:30-6:00 daily=on =later,2:00+1 wait=119 =later,2:00 wait=1 "
		 "=on,6:00" },
	{ "a night that is all in it is not there",
	  SPRING "23:00 daily=1:15-1:45 daily=on =later,1:15+2 wait=60 =later,1:15+1 wait=60 "
		 "=later,1:15+1" },
	{ "until 9:00 in a day of 23 hours",
	  SPRING "8:00 ?morning,9:00+1 morning restart=1439 =on,9:00 wait=1 =off" },

	/* It ends: after 1:59 comes 1:00 */
	{ "a night an hour longer",
	  AUTUMN "22:00" NIGHTS "=on,7:00+1 restart=599 =on,7:00 wait=1 =later,22:00" },
	{ "an hour is an hour then too",
	  "at=2026-10-25T1:30 ?hour,1:30 hour =on,1:30 wait=59 =on,1:30 wait=1 =off" },
	{ "a night that is in the hour that is there twice is on twice",
	  "at=2026-10-25T1:14 daily=1:15-1:45 daily=on =later,1:15 wait=1 =on,1:45 wait=30 "
	  "=later,1:15 wait=29 =later,1:15 wait=1 =on,1:45 wait=30 =later,1:15+1" },
	{ "and if it is skipped it is so twice",
	  "at=2026-10-25T1:15 daily=1:15-1:45 daily=on off =later,1:15+1 wait=60 =later,1:15+1 "
	  "wait=29 =later,1:15+1 wait=1 =later,1:15+1" },
	{ "a night that ends in the hour that is there twice goes on in the second",
	  AUTUMN "23:00 daily=22:00-1:30 daily=on =on,1:30+1 wait=150 =later,1:00 wait=30 "
		 "=on,1:30 wait=30 =later,22:00" },
	{ "until its end, chosen before it, is the second",
	  AUTUMN "21:00 daily=22:00-1:30 daily=on period restart=299 =on,1:30 wait=30 =on,1:30 "
		 "wait=31 =later,22:00" },
	{ "but the first, if its last minute is there once",
	  AUTUMN "14:00 daily=22:00-1:00 daily=on period restart=659 =on,1:00 wait=1 "
		 "=later,22:00" },
	{ "until 9:00 in a day of 25 hours is 26 hours ahead",
	  AUTUMN "8:00 ?morning,9:00+1 morning =on,9:00+1 restart=1559 =on,9:00 wait=1 =off" },
};

void test_table(void)
{
	unsigned int told = 0;

	for (size_t i = 0; i < DC_ARRAY_SIZE(lines); i++)
		told += replay(lines[i].rule, lines[i].story);
	printf("table: %u of %u lines\n", told, (unsigned int)DC_ARRAY_SIZE(lines));
}
