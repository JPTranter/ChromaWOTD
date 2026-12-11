// test_sched.cpp — wake-schedule arithmetic (pure, always run).
//
// Locks the boundary behaviour of the 06:00 / 12:30 / 18:00 refresh slots: the
// next-slot computation must be strictly forward, roll over midnight, and never
// return 0 (which would spin the device in a wake loop).
#include "sched/wake_schedule.h"
#include "sched/content_policy.h"
#include "sched/hold_gesture.h"
#include "sched/wake_guard.h"
#include <gtest/gtest.h>

static struct tm at(int h, int m, int s = 0) {
    struct tm t{};
    t.tm_hour = h;
    t.tm_min  = m;
    t.tm_sec  = s;
    return t;
}

TEST(WakeSchedule, SlotsAreThreeAscending) {
    ASSERT_EQ(kCcWakeSlotCount, 3);
    EXPECT_EQ(kCcWakeSlots[0].hour, 6);  EXPECT_EQ(kCcWakeSlots[0].minute, 0);
    EXPECT_EQ(kCcWakeSlots[1].hour, 12); EXPECT_EQ(kCcWakeSlots[1].minute, 30);
    EXPECT_EQ(kCcWakeSlots[2].hour, 18); EXPECT_EQ(kCcWakeSlots[2].minute, 0);
}

TEST(WakeSchedule, Midnight_ToMorning) {
    EXPECT_EQ(cc_secondsUntilNextWake(at(0, 0)), 6 * 3600);   // -> 06:00
}

TEST(WakeSchedule, JustBeforeMorningSlot) {
    EXPECT_EQ(cc_secondsUntilNextWake(at(5, 59)), 60);   // 05:59 -> 06:00
}

TEST(WakeSchedule, ExactlyOnMorningSlot_GoesToMidday) {
    EXPECT_EQ(cc_secondsUntilNextWake(at(6, 0)), 6 * 3600 + 30 * 60);   // 06:00 -> 12:30
}

TEST(WakeSchedule, Midday_To_Evening) {
    EXPECT_EQ(cc_secondsUntilNextWake(at(12, 30)), 5 * 3600 + 30 * 60);
}

TEST(WakeSchedule, ExactlyOnEveningSlot_RollsToTomorrowMorning) {
    // 18:00 -> 24:00 (6 h) + 06:00 (6 h) = 12 h
    EXPECT_EQ(cc_secondsUntilNextWake(at(18, 0)), 12 * 3600);
}

TEST(WakeSchedule, Night_RollsOver) {
    EXPECT_EQ(cc_secondsUntilNextWake(at(23, 0)), 7 * 3600);   // -> 06:00
}

TEST(WakeSchedule, AlwaysPositive_EvenAtLastSecondOfDay) {
    EXPECT_GT(cc_secondsUntilNextWake(at(23, 59, 59)), 0);
}

// ---------------------------------------------------------------------------
// Content policy (time-of-day presentation) ---------------------------------
// ---------------------------------------------------------------------------
namespace {
// Local time as minutes-of-day, the unit the content policy now works in (a 16:30 boundary
// cannot be expressed in hours).
int mins(int h, int m) { return h * 60 + m; }
} // namespace

TEST(ContentPolicy, VerseBeforeTheWordWindowOpens) {
    for (int t = mins(0, 0); t < kCcWordOfDayStartMinutes; t++)
        EXPECT_EQ(cc_contentModeForMinutes(t), ContentMode::Verse) << "minute-of-day " << t;
}

TEST(ContentPolicy, WordFromTheWindowStartToMidnight) {
    for (int t = kCcWordOfDayStartMinutes; t < 24 * 60; t++)
        EXPECT_EQ(cc_contentModeForMinutes(t), ContentMode::Word) << "minute-of-day " << t;
}

TEST(ContentPolicy, ModeFlipsExactlyAtTheWordWindowStart) {
    // 16:30, not noon and not 15:00. A.Word.A.Day publishes at 00:01 US Eastern, which is
    // 14:01 AEST / 15:01 AEDT / 16:01 AEDT-with-US-standard-time — so 15:00 was up to an hour
    // too early in the AEDT months, and the boundary has to be a half-hour to clear the worst
    // case with margin (LESSONS §67, §70). The page's own edition date remains the backstop.
    EXPECT_EQ(kCcWordOfDayStartMinutes, mins(16, 30));
    EXPECT_EQ(cc_contentModeForMinutes(mins(16, 29)), ContentMode::Verse);
    EXPECT_EQ(cc_contentModeForMinutes(mins(16, 30)), ContentMode::Word);
    // The scheduled slots: 06:00 and 12:30 are verse refreshes, 18:00 is the word.
    EXPECT_EQ(cc_contentModeForMinutes(mins(6, 0)), ContentMode::Verse);
    EXPECT_EQ(cc_contentModeForMinutes(mins(12, 30)), ContentMode::Verse);
    EXPECT_EQ(cc_contentModeForMinutes(mins(18, 0)), ContentMode::Word);
}

TEST(ContentPolicy, TodayForecastBefore18) {
    for (int h = 0; h < 18; h++)
        EXPECT_FALSE(cc_useTomorrowForecast(h)) << "hour " << h;
}

TEST(ContentPolicy, TomorrowForecastFrom18) {
    for (int h = 18; h < 24; h++)
        EXPECT_TRUE(cc_useTomorrowForecast(h)) << "hour " << h;
}

// --- Forced mode from the setup portal (contentMode) ------------------------
// The portal offers "time-based / verse only / word only". These lock the
// resolution rule so the stored setting cannot silently be ignored again (it was:
// main.cpp read only the clock and never looked at cfg.contentMode).
TEST(ContentPolicy, ForcedVerseOverridesTheClock) {
    for (int t = 0; t < 24 * 60; t += 30)
        EXPECT_EQ(cc_resolveContentMode(1, true, t), ContentMode::Verse) << "minute-of-day " << t;
    EXPECT_EQ(cc_resolveContentMode(1, false, 0), ContentMode::Verse); // holds with no clock
}

TEST(ContentPolicy, ForcedWordOverridesTheClock) {
    for (int t = 0; t < 24 * 60; t += 30)
        EXPECT_EQ(cc_resolveContentMode(2, true, t), ContentMode::Word) << "minute-of-day " << t;
    EXPECT_EQ(cc_resolveContentMode(2, false, 0), ContentMode::Word);
}

TEST(ContentPolicy, TimeBasedModeFollowsTheClock) {
    for (int t = 0; t < 24 * 60; t += 30)
        EXPECT_EQ(cc_resolveContentMode(0, true, t), cc_contentModeForMinutes(t))
            << "minute-of-day " << t;
    // Any out-of-range value is treated as time-based (validation allows 0..2, but
    // NVS is not trusted to hold only what validation accepted).
    EXPECT_EQ(cc_resolveContentMode(7, true, mins(9, 0)), ContentMode::Verse);
    EXPECT_EQ(cc_resolveContentMode(255, true, mins(20, 0)), ContentMode::Word);
}

TEST(ContentPolicy, WithoutAClockTimeBasedModeFallsBackToVerse) {
    for (int t = 0; t < 24 * 60; t += 30)
        EXPECT_EQ(cc_resolveContentMode(0, false, t), ContentMode::Verse) << "minute-of-day " << t;
}

TEST(ContentPolicy, TheGestureOverrideInvertsTheDecision) {
    // A short-hold gesture shows the OTHER content without changing any setting.
    EXPECT_EQ(cc_invertContentMode(ContentMode::Verse), ContentMode::Word);
    EXPECT_EQ(cc_invertContentMode(ContentMode::Word), ContentMode::Verse);
}

// ------------------------------------------------------------ hold gestures ------
// Tap vs hold is decided by DURATION, because tap and double-click turned out to be
// indistinguishable at this boot latency (LESSONS §58: every button wake shows the pad still
// low at the first sample). These pin the boundaries of that decision.

namespace {
// Feed `n` samples at the standard cadence; return the FIRST gesture reported.
HoldGesture feed(HoldState& st, bool pressed, int n) {
    HoldGesture got = HoldGesture::None;
    for (int i = 0; i < n; i++) {
        const HoldGesture g = cc_holdFeed(&st, pressed, CC_HOLD_SAMPLE_MS);
        if (g != HoldGesture::None && got == HoldGesture::None)
            got = g;
    }
    return got;
}
} // namespace

TEST(HoldGesture, AQuickReleaseIsATap) {
    HoldState st;
    cc_holdBegin(&st);
    EXPECT_EQ(feed(st, true, 2), HoldGesture::None) << "100 ms held is under the threshold";
    EXPECT_EQ(feed(st, false, 1), HoldGesture::Tap);
    EXPECT_TRUE(st.decided);
}

TEST(HoldGesture, HoldingToTheThresholdFiresWhileStillHeld) {
    HoldState st;
    cc_holdBegin(&st);
    EXPECT_EQ(feed(st, true, 10), HoldGesture::ShortHold) << "500 ms held";
    EXPECT_FALSE(st.decided) << "keep watching: the hold may still escalate to a Reset";
}

TEST(HoldGesture, TheReleaseAfterAShortHoldDoesNotAlsoReportATap) {
    HoldState st;
    cc_holdBegin(&st);
    EXPECT_EQ(feed(st, true, 10), HoldGesture::ShortHold);
    EXPECT_EQ(feed(st, false, 1), HoldGesture::None) << "releasing must not re-fire as a Tap";
    EXPECT_TRUE(st.decided);
}

TEST(HoldGesture, AHoldThatKeepsGoingEscalatesToReset) {
    // The wipe commits on RELEASE: a pad that is merely being leaned on (or shorted) must not
    // erase the configuration while it is still down. 200 samples = 10 s.
    HoldState st;
    cc_holdBegin(&st);
    EXPECT_EQ(feed(st, true, 10), HoldGesture::ShortHold);
    EXPECT_EQ(feed(st, true, 190), HoldGesture::None) << "10 s held: armed, not fired";
    EXPECT_EQ(feed(st, false, 1), HoldGesture::Reset) << "the release is what commits the wipe";
    EXPECT_TRUE(st.decided);
}

TEST(HoldGesture, NeverReportsASecondGesture) {
    HoldState st;
    cc_holdBegin(&st);
    feed(st, true, 2);
    EXPECT_EQ(feed(st, false, 1), HoldGesture::Tap);
    EXPECT_EQ(feed(st, true, 100), HoldGesture::None) << "a decided gesture must not fire again";
}

TEST(HoldGesture, ASingleContactSampleIsStillATap) {
    HoldState st;
    cc_holdBegin(&st);
    EXPECT_EQ(feed(st, true, 1), HoldGesture::None) << "50 ms: bounce, not a deliberate hold";
    EXPECT_EQ(feed(st, false, 20), HoldGesture::Tap);
}

// ------------------------------------------------------------ hold sessions ------
// The SESSION driver is what main.cpp ticks. The first version of that loop lived in
// main.cpp, was never unit-tested, and silently discarded the ShortHold — so a 1 s hold did
// nothing on hardware while the classifier's own 7 tests stayed green. These cover the
// consumer, not just the classifier (LESSONS §59).

TEST(HoldSession, AShortHoldIsReportedWhenThePadIsReleased) {
    HoldSession s;
    cc_holdSessionBegin(&s);
    // 600 ms held: the classifier reports ShortHold internally, but the session is not final
    // yet (a continuing hold may still escalate to a Reset).
    for (int i = 0; i < 12; i++)
        EXPECT_EQ(cc_holdSessionFeed(&s, true, CC_HOLD_SAMPLE_MS), HoldGesture::None);
    // The release is when the user has finished, and the gesture must survive to it.
    EXPECT_EQ(cc_holdSessionFeed(&s, false, CC_HOLD_SAMPLE_MS), HoldGesture::ShortHold)
        << "discarding the ShortHold here is exactly the bug that made a 1 s hold do nothing";
}

TEST(HoldSession, ATapIsReportedOnRelease) {
    HoldSession s;
    cc_holdSessionBegin(&s);
    EXPECT_EQ(cc_holdSessionFeed(&s, true, CC_HOLD_SAMPLE_MS), HoldGesture::None);
    EXPECT_EQ(cc_holdSessionFeed(&s, false, CC_HOLD_SAMPLE_MS), HoldGesture::Tap);
}

TEST(HoldSession, AContinuingHoldEscalatesToResetRatherThanAShortHold) {
    HoldSession s;
    cc_holdSessionBegin(&s);
    HoldGesture got = HoldGesture::None;
    for (int i = 0; i < 220 && got == HoldGesture::None; i++)
        got = cc_holdSessionFeed(&s, true, CC_HOLD_SAMPLE_MS);
    EXPECT_EQ(got, HoldGesture::None) << "held past 10 s: armed, still nothing fired";
    EXPECT_EQ(cc_holdSessionFeed(&s, false, CC_HOLD_SAMPLE_MS), HoldGesture::Reset)
        << "a 10 s hold wipes the config on release; it is not a toggle";
}

TEST(HoldSession, PadAlreadyLowAtTheFirstSampleIsStillJustATap) {
    // The documented normal case: the press that WOKE the device is still held when sampling
    // begins, and releases ~120 ms later (LESSONS §58).
    HoldSession s;
    cc_holdSessionBegin(&s);
    EXPECT_EQ(cc_holdSessionFeed(&s, true, 50), HoldGesture::None);
    EXPECT_EQ(cc_holdSessionFeed(&s, true, 50), HoldGesture::None);
    EXPECT_EQ(cc_holdSessionFeed(&s, false, 50), HoldGesture::Tap);
}

TEST(HoldGesture, ProgressTracksTheResetThreshold) {
    HoldState st;
    cc_holdBegin(&st);
    feed(st, true, 10); // 500 ms of the 10 s reset hold
    EXPECT_GE(cc_holdProgress(st), 4);
    EXPECT_LE(cc_holdProgress(st), 6);
}

// ------------------------------------------------- tolerant slot, word policy, wake guard ------
// Added with Claude's 2026-12-10 review: an early wake double-refreshed, a forced word mode
// silently degraded to the verse before the US publish instant, and the ext1 streak guard
// logged a suppression while arming anyway.

TEST(WakeSchedule, EarlyWakeWithinToleranceCountsAsThatSlot) {
    // 05:58:30 is 90 s before the 06:00 slot: this wake IS that slot, so the next one is 12:30.
    EXPECT_EQ(cc_secondsUntilNextWakeTolerant(at(5, 58, 30), CC_WAKE_SLOT_TOLERANCE_SEC),
              6 * 3600 + 31 * 60 + 30);
}

TEST(WakeSchedule, WakeOutsideToleranceTargetsTheComingSlot) {
    // 05:57:00 is 180 s early - outside the window - so 06:00 is still ahead.
    EXPECT_EQ(cc_secondsUntilNextWakeTolerant(at(5, 57, 0), 120), 3 * 60);
}

TEST(WakeSchedule, ToleranceChangesNothingAwayFromTheSlots) {
    EXPECT_EQ(cc_secondsUntilNextWakeTolerant(at(9, 0), CC_WAKE_SLOT_TOLERANCE_SEC),
              cc_secondsUntilNextWake(at(9, 0)));
    EXPECT_EQ(cc_secondsUntilNextWakeTolerant(at(23, 59, 59), CC_WAKE_SLOT_TOLERANCE_SEC),
              cc_secondsUntilNextWake(at(23, 59, 59)));
}

TEST(ContentPolicy, TimeBasedModeAcceptsTodaysEdition) {
    EXPECT_TRUE(cc_acceptWordEdition(false, "2026-12-11", "2026-12-11"));
}

TEST(ContentPolicy, TimeBasedModeRejectsAnOlderEdition) {
    EXPECT_FALSE(cc_acceptWordEdition(false, "2026-12-10", "2026-12-11"));
}

TEST(ContentPolicy, ForcedOrInvertedWordModeAcceptsTheLatestEdition) {
    // 06:00 and 12:30 AEST are still the previous day in US Eastern, so the page carries
    // yesterday's edition. A pinned or gesture-inverted word mode must still show a word.
    EXPECT_TRUE(cc_acceptWordEdition(true, "2026-12-10", "2026-12-11"));
}

TEST(ContentPolicy, AnUnknownEditionIsNeverShownAsTodaysWord) {
    // Changed 2026-12-11 (Gemini review): an override used to accept a null edition, which meant a
    // broken parser or a cached page could be presented as today's word indefinitely. An unknown
    // edition is not evidence - the safe answer is the verse.
    EXPECT_FALSE(cc_acceptWordEdition(false, nullptr, "2026-12-11"));
    EXPECT_FALSE(cc_acceptWordEdition(true, nullptr, "2026-12-11"));
    EXPECT_FALSE(cc_acceptWordEdition(true, "not-a-date", "2026-12-11"));
}

TEST(WakeGuard, BelowTheLimitArmsAndCounts) {
    const WakeArmDecision d = cc_wakeArmDecision(0, true, 5);
    EXPECT_FALSE(d.suppressed);
    EXPECT_TRUE(d.armButtons);
    EXPECT_EQ(d.nextStreak, 1u);
}

TEST(WakeGuard, TheLimitSuppressesOneCycleAndClears) {
    // The bug this locks: the old code logged "suppressed", set the streak to 0, and then
    // armed the pads anyway because the arming guard re-read the cleared counter.
    const WakeArmDecision d = cc_wakeArmDecision(CC_EXT1_STREAK_LIMIT - 1, true, 5);
    EXPECT_TRUE(d.suppressed);
    EXPECT_FALSE(d.armButtons) << "a suppressed cycle must not arm ext1";
    EXPECT_EQ(d.nextStreak, 0u) << "cleared, so the next button wake is normal again";
}

TEST(WakeGuard, ATimerWakeResetsTheStreak) {
    const WakeArmDecision d = cc_wakeArmDecision(3, false, 5);
    EXPECT_FALSE(d.suppressed);
    EXPECT_TRUE(d.armButtons);
    EXPECT_EQ(d.nextStreak, 0u);
}

// --------------------------------------------- Gemini review 2026-12-11, round 2 ------
// Four BLOCKERs and three SHOULDs. Tests first, again: the stuck-hold bound, the edition window,
// the express-slot helper and the streak window all fail to compile until the code catches up.

TEST(WakeSchedule, ServingAnUpcomingSlotIsExplicit) {
    // The caller must be able to ask "am I serving the next slot?" so policy can be evaluated at the
    // SLOT time, not at the wake time (an 17:58:30 wake serves 18:00 and must use the evening rules).
    WakeSlot out{};
    EXPECT_TRUE(cc_servesNextSlot(at(5, 58, 30), CC_WAKE_SLOT_TOLERANCE_SEC, &out));
    EXPECT_EQ(out.hour, 6);
    EXPECT_EQ(out.minute, 0);

    EXPECT_FALSE(cc_servesNextSlot(at(5, 57, 0), CC_WAKE_SLOT_TOLERANCE_SEC, &out)) << "180 s early";
    EXPECT_FALSE(cc_servesNextSlot(at(9, 0, 0), CC_WAKE_SLOT_TOLERANCE_SEC, &out));

    EXPECT_TRUE(cc_servesNextSlot(at(17, 58, 30), CC_WAKE_SLOT_TOLERANCE_SEC, &out));
    EXPECT_EQ(out.hour, 18) << "the evening slot drives the tomorrow-forecast flip";
}

TEST(WakeSchedule, ToleranceBoundaryIsInclusive) {
    WakeSlot out{};
    EXPECT_TRUE(cc_servesNextSlot(at(5, 58, 0), 120, &out)) << "exactly 120 s early is inside";
    EXPECT_FALSE(cc_servesNextSlot(at(5, 57, 59), 120, &out)) << "121 s is outside";
}

TEST(WakeSchedule, ToleratedLastSlotRollsToTomorrowMorning) {
    // 17:58:30 serves 18:00, so the next wake is tomorrow's 06:00.
    EXPECT_EQ(cc_secondsUntilNextWakeTolerant(at(17, 58, 30), CC_WAKE_SLOT_TOLERANCE_SEC),
              12 * 3600 + 1 * 60 + 30);
}

TEST(ContentPolicy, AnInvertedWordModeAcceptsYesterdayButNotAFortnightAgo) {
    // The override exists so the user gets a word before the US publish instant (00:01 ET). One day
    // back is that case; ten days back is a broken parser or a cached page, and must not be shown as
    // today's word under today's date.
    EXPECT_TRUE(cc_acceptWordEdition(true, "2026-12-10", "2026-12-11"));
    EXPECT_FALSE(cc_acceptWordEdition(true, "2026-12-01", "2026-12-11"));
    EXPECT_FALSE(cc_acceptWordEdition(true, nullptr, "2026-12-11"));
}

TEST(ContentPolicy, UnknownLocalDateAcceptsNothing) {
    EXPECT_FALSE(cc_acceptWordEdition(false, "2026-12-11", ""));
    EXPECT_FALSE(cc_acceptWordEdition(false, "2026-12-11", nullptr));
    EXPECT_FALSE(cc_acceptWordEdition(true, "2026-12-11", ""));
}

TEST(WakeGuard, AStreakOutsideTheWindowIsNotAStorm) {
    // Five taps spread over an afternoon are not a stuck button. The streak only counts wakes inside
    // CC_EXT1_STREAK_WINDOW_SEC of the previous button wake.
    const WakeArmDecision d = cc_wakeArmDecision(4, true, CC_EXT1_STREAK_WINDOW_SEC + 60);
    EXPECT_FALSE(d.suppressed);
    EXPECT_TRUE(d.armButtons);
    EXPECT_EQ(d.nextStreak, 1u) << "the streak restarts after a quiet gap";

    const WakeArmDecision busy = cc_wakeArmDecision(4, true, 5);
    EXPECT_TRUE(busy.suppressed) << "five wakes 5 s apart are a storm";
}

TEST(WakeGuard, AnOverLimitStreakStillSuppresses) {
    // A corrupt or stale counter must not wrap into "below the limit".
    const WakeArmDecision d = cc_wakeArmDecision(9, true, 1);
    EXPECT_TRUE(d.suppressed);
    EXPECT_FALSE(d.armButtons);
    EXPECT_EQ(d.nextStreak, 0u);
}

TEST(HoldSession, AStuckPadAbandonsTheGestureInsteadOfHoldingTheCPU) {
    // The bag scenario: the pad never releases. The session must terminate so setup() can sleep, and
    // the later release must NOT commit a wipe.
    HoldSession s;
    cc_holdSessionBegin(&s);
    HoldGesture got = HoldGesture::None;
    for (int i = 0; i < 600 && got == HoldGesture::None; i++)
        got = cc_holdSessionFeed(&s, true, CC_HOLD_SAMPLE_MS);
    EXPECT_EQ(got, HoldGesture::None) << "600 samples = 30 s held: nothing fired";
    EXPECT_EQ(cc_holdSessionFeed(&s, false, CC_HOLD_SAMPLE_MS), HoldGesture::None)
        << "a release after the window must not wipe the configuration";
}

TEST(HoldGesture, ResetOnlyCommitsInsideTheReleaseWindow) {
    HoldState st;
    cc_holdBegin(&st);
    feed(st, true, 10);                       // ShortHold at 0.5 s
    feed(st, true, 190);                      // 10 s: armed
    EXPECT_EQ(feed(st, false, 1), HoldGesture::Reset) << "released at ~10 s: commits";
}
