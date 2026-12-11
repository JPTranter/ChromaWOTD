# Claude review - ChromaWOTD

Model: `anthropic/claude-opus-5.5`. Packet: README.md, docs/ARCHITECTURE.md, docs/STATUS.md, the four source files, and status.

# ChromaWOTD code review against the stated requirements

## 1. Requirement violations

**1.1 Wake-storm suppression never suppresses anything**
- **Promise (ARCHITECTURE §1):** "If 5 consecutive ext1 button wakes occur … button wake is suppressed for one sleep interval."
- **Code (`main.cpp`, `armSleepAndSleep`):** when `g_ext1Streak >= kExt1StreakLimit`, the code logs the suppression and then sets `g_ext1Streak = 0`. The arming loop that follows is guarded by `g_ext1Streak < kExt1StreakLimit`, which is now true, so all three pads are armed as usual.
- **Result:** the log says "suppressed" while ext1 is fully armed. The guard has never worked.

**1.2 A pinned "word only" mode and the hold-to-invert gesture do nothing before about 14:00–16:00 local**
- **Promise (ARCHITECTURE overview):** content can be "pinned to one of the two from the setup portal", and a hold "inverts the content mode for that refresh".
- **Code (`syncTask`):** in Word mode the code compares `wd.editionDate` (the US Eastern edition date) with `g_isoDate` (the local date).
  - At the 06:00 and 12:30 slots in Melbourne, US Eastern is still on the previous day.
  - `g_wordStaleEdition` is therefore always true, and the mode is forced back to Verse.
- **Consequences:**
  - A portal word-only user never sees a word at two of the three slots.
  - A morning short-hold "invert to word" silently shows the verse, which looks like the gesture failed.
- The comment ("a forced word mode from the portal … can still catch yesterday's word") treats this as an edge case. It is the normal case for every refresh before the publish instant.
- **Fix direction:** a word-only mode should accept the most recent edition, not "today's local date". At minimum, surface the substitution rather than doing it silently.

**1.3 Short-hold invert is lost after any scheduled wake**
- **Code (`setup`):**
  - A timer wake clears `g_contentInvertValid` but leaves `g_contentInvert` at 1.
  - The next short hold computes `g_contentInvert = g_contentInvert ? 0 : 1`, which gives 0, and sets valid to 1. The result is no inversion.
- **Result:** every second "first hold of the day" is a no-op.
- **Related ambiguity:** a tap after a hold re-applies the inversion (valid is still 1). The docs say the inversion is "for that refresh", so taps should not inherit it.

**1.4 The respelling can be silently dropped**
- **Promise:** "The respelling is never dropped … only truncates visibly as a last resort."
- **Code (`drawLayout`):**
  - The headword is truncated to `headRoom`, which ignores the respelling entirely.
  - `room = kPanelW-6-dateW-8-x` can then be at or below 0.
  - `cc_fitTextF` returns an empty string when `maxW < ellipsisW`, and nothing is drawn.
- **Trigger:** any long headword, or a long citation with an en dash, plus a respelling.
- **Fix:** reserve the minimum respelling width (5pt "(…)" plus the ellipsis) before truncating the headword.

**1.5 Headword and citation truncation is silent**
- **Promise:** "Truncation is never silent."
- **Code (`drawLayout`):** the loop `for (n = strlen(head); … ) head[n-1] = '\0'` cuts without a marker.
- **Additional problem:** it cuts by byte. A BibleGateway reference containing `–` (UTF-8, three bytes) can be split mid-sequence and rendered as `?`.

**1.6 Long single words run past the margin**
- **Promise:** "Verse text can therefore never … run past the panel margin."
- **Code (`drawVerseBlock`):** the first word on a line is drawn whatever its width, because there is no wrap when `curX == startX`.
  - `wordBuf` caps a word at 63 bytes, but `wordPx` is measured on the full word.
  - `cc_pickVerseFont` counts such a word as one line, so it may pick 10pt.
- **Trigger:** a URL or a long hyphenated token in an AWAD usage example draws off-panel.
- **Fix:** break, or ellipsise, any word wider than the line budget.

**1.7 Severe-weather warning is overwritten by a fetch-failure banner**
- **Promise:** red marks "severe weather alerts".
- **Code (`setup`):** when `g_partialReason` is set (for example the verse failed), `w.alert` is replaced with `PARTIAL: …`. A valid thunderstorm forecast then shows no warning.
- **Fix:** give the safety warning precedence, or combine the two messages.

**1.8 Citation colour contradicts the README**
- **README:** the colour table and the struct comment say "Citation rendered in red".
- **`main.cpp` comment:** says "headword as the red right caption".
- **Code (`drawLayout`):** draws `head` in `CC_BLACK`.
- **Action:** either update the documents or the code. The current state is drift.

**1.9 Failures are not retried**
- **Promise (ARCHITECTURE state machine):** `Error/Offline → Sync` on a "Retry timer (exponential backoff)".
- **Code:** a failed fetch sleeps to the next slot. One transient failure at 18:00 leaves "unavailable" on the panel for 12 hours.
- This is not the documented cached-content limitation. It is a separate missing retry.

## 2. Correctness bugs

**2.1 `getLocalTime()` is not proof of an NTP sync**
- **Code (`syncTask`):** `getLocalTime(&tmv, 6000)` returns true as soon as the system time's year is plausible.
- **Why that matters:** the RTC keeps time across deep sleep. After the first successful sync, every later NTP failure (DNS dead, NTP blocked) still reports "time OK" immediately, using the drifted RTC clock.
- **Effects:**
  - `g_haveTime` is effectively always true once the device has synced.
  - The "(device clock not set)" diagnosis will never fire again.
  - Content and slot decisions run on RTC drift, which over 12-hour sleeps on the internal RC can be minutes.
- **Fix:** wait for actual SNTP completion via the SNTP sync-status or callback in the core (verify the exact API in your core version before relying on it), and track "synced this boot" separately from "clock plausible".

**2.2 An early wake causes a double refresh**
- **Code (`armSleepAndSleep` with `cc_secondsUntilNextWake`):**
  - If drift wakes the device at 05:58, the next slot is 06:00.
  - The 60 s floor makes it sleep 60 s and run a second full ~25 s refresh.
- **Fix:** treat a wake within N minutes before a slot as that slot, and schedule the following one.

**2.3 `sampleWakeGesture` can factory-reset on a stuck button**
- **Code:** a pad held low for 10 s (device lying on its button, a bag, a shorted switch) returns `Reset`, and the configuration is erased with no confirmation.
- **Context:** a wake requires a high-to-low edge, which is exactly what leaning on the button produces.
- **Fix:** require the release (a press–hold–release sequence), or add a confirm step such as a second hold.

**2.4 Pronunciation search is unbounded**
- **Code (`cc_parseAwad`):** `strchr(pr, '(')` is not limited to the PRONUNCIATION section.
- **Result:** if the source drops the parentheses, the parser picks the next `(` anywhere on the page (often from MEANING, e.g. "(plural …)") and shows it as the respelling.
- **Fix:** bound the search by the section's `</div>`, as `cc_sectionValue` does.

**2.5 Edition-date parsing is fragile and fails in the risky direction**
- **`?date=` match:** the first `?date=` on the page is taken. Any archive or "yesterday's game" link that appears first produces a false "stale", and the word is never shown.
- **Sidebar fallback:** scans the whole page, so any "Sep 21, 2026" text (for example a past-words list) matches.
- **Single-digit days:** "Sep 5, 2026" is never matched, because `d[1]` is not checked to be a digit and the following `,` check then fails.
  - If the `?date=` links disappear, editionDate becomes null on days 1–9.
  - With a null date, `g_wordStaleEdition` is false, so a stale word is shown as fresh.
- **Fix:** anchor the date search near the `<h3>` or headword, and accept 1- or 2-digit days.

**2.6 HTML entity coverage is incomplete**
- **Code (`cc_htmlDecode`):** hex entities (`&#x2019;`) and accented named entities (`&eacute;`, `&iuml;`, which are common in AWAD etymology and example text) pass through raw. Unlisted decimal entities become `?`.
- **Relation to the fixed bug:** this is the same class as the entity bug already fixed, but in the decoder itself, not in the call sites.
- **Fix:** decode hex entities, and map at least the Latin-1 named range to ASCII base letters.

**2.7 Host verse fetch fails outright on long verses**
- **Code (host `cc_fetchVerse`):** `text` is a `NET_TEXT_MAX` buffer (230 bytes per `main.cpp`'s comment). `parseJsonString` returns nullptr when the input does not fit, so the whole fetch fails rather than truncating.
- **Gap:** STATUS measures 316-char verses, so host previews and live tests disagree with the device on exactly the long-verse case.
- I did not see `net_impl_esp32.cpp` to know whether the device behaves the same way.

**2.8 AWAD page size is unverified on the device**
- **Code (host `cc_fetchWord`):** uses a 16 KB buffer.
- **Unknown:** I did not see whether `cc_fetchJson` or the device fetch truncate or fail on overflow.
- **Risk:** if they truncate, the page's growth past 16 KB silently loses USAGE. That would violate "example kept intact" with no marker.

**2.9 Weather "today" index depends on the coordinates' timezone, not the device's**
- **Code:** `timezone=auto` makes Open-Meteo pick the day boundary from the coordinates.
- **Edge case:** if the coordinates' zone differs from the configured zone, `[0]` and `[1]` may not mean today and tomorrow locally.
- **Fix:** derive the local date and check it against `daily.time[0]`.

## 3. Field and reliability

- **No bound on the awake time.**
  - `xSemaphoreTake(g_syncDone, portMAX_DELAY)` waits forever.
  - `epaper.update()` busy-waits; I see no timeout in the packet.
  - A hung TLS read, or a BUSY line that never releases, keeps the device awake until the battery is flat.
  - Fix: take the semaphore with a deadline (e.g. 90 s), then render whatever exists, or arm the task watchdog and sleep.
- **No reset-loop guard.**
  - The streak guard only counts ext1 wakes.
  - At low battery, a brown-out during the ~25 s sweep reboots as power-on, runs another full refresh, browns out again, and repeats.
  - Fix: check the reset reason and keep a boot counter in `RTC_NOINIT_ATTR` (the pattern already exists in the NVS probe). Read BAT_ADC before `update()` and skip the refresh below a threshold.
- **DNS probe cost and privacy.**
  - The probe adds up to 7 s of radio-on time on every wake when DNS misbehaves.
  - The 1.1.1.1/8.8.8.8 fallback silently bypasses the user's filtering resolver (AdGuard).
  - This should be a conscious, documented decision, ideally logged on the panel or made a config flag.
- **API drift is fragile across the AWAD parser.**
  - `<h3>`, `MEANING:` and `USAGE:` are all first-occurrence `strstr` matches with no sanity checks.
  - A single new `<h3>` above the word would render navigation text as "Word of the Day" with a valid-looking result.
  - Fix: add plausibility checks (word length, a single token, the definition containing `:`) and treat a failure as PARTIAL.
- **NVS wear:** no per-cycle writes. No concern.

## 4. Design and structure

- **Stale header comments in `main.cpp`:** "bundled content", "Weather column … FORECAST". These contradict the current design and will mislead.
- **Stale font-ladder comments in `drawVerseBlock`:** "6 / 5.5 / 5pt".
- **`cc_verseFontSize` returns Pt55 as the "else" case.** Any new rung added to the ladder will be misreported as 5.5pt.
- **Hidden global font state.** `g_bodyFont` is mutated and then restored through ad-hoc save/restore pairs. A single early return will leave the wrong font active. Pass the font explicitly into the measure and draw helpers.
- **The edition-staleness policy lives inline in `syncTask`.** It belongs in pure, unit-tested `content_policy`, which is exactly where items 1.2 and 2.5 would have been caught.
- **`cc_configResolvedTz` has a misleading comment.** It promises legacy POSIX acceptance but just forwards to `cc_tzPosixForIana`. An unknown value silently becomes the Melbourne default.

## 5. Changes in implementation order

| # | Priority | What to change | Where | Invariant it protects |
|---|---|---|---|---|
| 1 | MUST | Bound the sync wait and the panel BUSY wait; on timeout, render what exists and sleep | `setup` (`xSemaphoreTake`), the update path | The device always reaches deep sleep |
| 2 | MUST | Fix the ext1 streak suppression: keep a "suppressed this cycle" flag and reset the streak *after* skipping arming | `armSleepAndSleep` | A misbehaving button cannot drain the battery |
| 3 | MUST | Distinguish "NTP synced this boot" from "RTC plausible" and drive `g_haveTime` from actual sync | `syncTask` | The clock-unset diagnosis and the time policy are truthful |
| 4 | MUST | Add slot tolerance so an early wake counts as that slot | `cc_secondsUntilNextWake` (`sched/wake_schedule`) | One refresh per slot |
| 5 | MUST | Move the stale-edition rule into `content_policy`. Forced or inverted word mode accepts the latest edition; time-based mode keeps the check. Add tests for 06:00 and 12:30 in AEST and AEDT | `content_policy`, `syncTask` | Portal pinning and the gesture do what the docs say |
| 6 | MUST | Clear `g_contentInvert` whenever `g_contentInvertValid` is cleared; decide whether taps inherit the inversion | `setup` | A hold always inverts exactly the intended refresh |
| 7 | MUST | Require press–hold–*release* (or a confirm step) for factory reset | `sampleWakeGesture`, `hold_gesture` | A stuck button cannot erase the configuration |
| 8 | SHOULD | Reserve the minimum respelling width before truncating the headword; truncate the headword with a visible `...`, on UTF-8 boundaries | `drawLayout` | Respelling never dropped; no silent truncation |
| 9 | SHOULD | Break or ellipsise words wider than the line budget, in both the measure and draw loops | `drawVerseBlock`, `cc_wrappedLineCount` | Nothing leaves the block |
| 10 | SHOULD | Give the severe-weather alert precedence over PARTIAL, or combine them | `setup` alert assembly | The safety warning is never hidden |
| 11 | SHOULD | Harden the AWAD parser: section-bound pronunciation, anchored edition date, 1-digit days, plausibility checks | `cc_parseAwad`, `cc_awadEditionDate` | Wrong page structure becomes PARTIAL, not wrong content |
| 12 | SHOULD | Decode hex entities and Latin-1 named entities | `cc_htmlDecode` | No raw entities on the panel |
| 13 | SHOULD | Add a short retry (e.g. 15 min, with backoff, capped at the next slot) after a failed fetch | `armSleepAndSleep` | Matches the documented state machine; limits the blast radius of transient failures |
| 14 | SHOULD | Add a reset-loop counter (`RTC_NOINIT`) and a battery check before `update()` | `setup` | No brown-out reboot loops |
| 15 | NICE | Align host buffer sizes with the device (verse text; confirm `cc_fetchJson` overflow semantics) | host `cc_fetchVerse`, `cc_fetchWord` | Host and device behave the same on long content |
| 16 | NICE | Check Open-Meteo `daily.time[0]` against the local date | weather fetch | Today and tomorrow mean local days |
| 17 | NICE | Make the DNS fallback configurable and log it | `syncTask` | The resolver choice is the user's |
| 18 | NICE | Pass fonts explicitly instead of through `g_bodyFont`; fix the Pt55 default; refresh the stale comments | `verse_display.cpp`, `main.cpp` | Maintainability |

**Unsure:** I did not see `net_impl_esp32.cpp`, `cc_fetchJson`, `hold_gesture.cpp`, `wake_schedule.cpp` or `content_policy.cpp`. Items 2.7, 2.8, 3 (sync timeouts) and 4 assume their behaviour from the call sites and documents only.
