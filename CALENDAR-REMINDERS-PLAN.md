# Calendar reminders: dismiss and snooze

Calendar reminders (VALARM) as the user sees them: shown once, dismissed
for good, snoozed, and consistent with other clients that share the same
CalDAV calendars (Thunderbird, Apple Calendar).

Started 2026-12-04, after a reminder of a CalDAV event came back at every
start of Mulberry.

## 1. How reminders work today (found 2026-12-04)

- `calstore::CCalendarNotifier` (`Sources_Common/Calendar_Store/Notifications`)
  keeps every VALARM of the loaded calendars; the periodic check polls it, and
  a due reminder of type DISPLAY is shown as a note alert ("Calendar Alarm:"
  with the description and the summary of the event).
- **Shown reminders were never remembered across restarts.** When a reminder
  is shown, `CICalendarVAlarm::AlarmTriggered` marks it completed with
  Mulberry's private properties `X-MULBERRY-ALARM-STATUS` and
  `X-MULBERRY-LAST-TRIGGER`, but only in memory: the event is not marked
  changed, so nothing is saved, neither to the server nor to the local cache.
  At the next start the event is read again, the reminder is pending again,
  and it is shown again as long as its trigger is less than 24 hours old
  (`InitNextTrigger` treats an older trigger as done).
- **Workaround before task R1:** in the event editor, the reminder's Status
  popup set to Completed or Cancelled, then saved (written as
  `X-MULBERRY-ALARM-STATUS`; for a recurring event this stops the reminder of
  every occurrence).
- **Bug, not fixed yet (task R4):** for a repeating reminder (REPEAT),
  `AlarmTriggered` writes the *next* trigger into `X-MULBERRY-LAST-TRIGGER`,
  not the one just shown.
- **Limitation, not fixed yet (task R5):** a relative trigger is computed
  from the start (or end) of the master event only (`GetFirstTrigger`), so
  the reminder of a recurring event fires for its first occurrence only.

## 2. Standards and other clients

- **RFC 9074** (VALARM extensions):
  - `ACKNOWLEDGED`: a UTC date-time on the VALARM, when the user last
    acknowledged (dismissed) it; a trigger at or before it counts as done.
    Apple Calendar uses it.
  - Snoozing: a new VALARM with an absolute `TRIGGER` and
    `RELATED-TO;RELTYPE=SNOOZE:<UID of the original alarm>` (VALARM `UID`,
    also added by RFC 9074); the original alarm gets `ACKNOWLEDGED`. When the
    snooze alarm is dismissed, it is removed.
- **Thunderbird** (Lightning), on the event (VEVENT/VTODO), not on the alarm:
  - `X-MOZ-LASTACK`: UTC date-time of the last acknowledgement; every alarm
    of the component with a trigger at or before it counts as acknowledged;
  - `X-MOZ-SNOOZE-TIME`: UTC date-time at which the snoozed reminder fires
    again; for an occurrence of a recurring event, one property per
    occurrence, `X-MOZ-SNOOZE-TIME-<occurrence>` (the exact form of the
    suffix to be checked in Thunderbird's source before task R3).

## 3. Tasks

| # | Task | Check | Size |
|---|---|---|---|
| R1 | **Dismiss** (done 2026-12-04): the reminder alert has two buttons. **OK** (Return, Escape) works as before. **Dismiss** sets RFC 9074 `ACKNOWLEDGED` (now, UTC) on the alarm and saves its event through `CICalendar::ChangedComponent` (for a CalDAV calendar: sent to the server; the event's `SEQUENCE` is not changed, it is not a change of the event itself). On loading, a trigger at or before `ACKNOWLEDGED` counts as done (`CICalendarVAlarm::InitNextTrigger`), also when another client set it. The save also carries Mulberry's `X-MULBERRY-ALARM-STATUS` and `X-MULBERRY-LAST-TRIGGER` set when the reminder was shown | **live:** a CalDAV event with a reminder a few minutes ahead: shown, Dismiss; restart Mulberry: not shown again; the event on the server has `ACKNOWLEDGED` in its VALARM; with OK instead of Dismiss, shown again after a restart (as before) | S |
| R2 | **Thunderbird's `X-MOZ-LASTACK`:** read it (a trigger at or before it counts as done, as with `ACKNOWLEDGED`); write it on the event as well when the user dismisses a reminder, so that Thunderbird does not show it again either | **live:** dismissed in Thunderbird, not shown in Mulberry; dismissed in Mulberry, not shown in Thunderbird | S |
| R3 | **Snooze**, both ways at once: the reminder window offers Dismiss and **Snooze for…** (5, 10, 15, 30 minutes, 1 hour, 1 day, as Thunderbird does); a snooze writes the RFC 9074 snooze alarm (with `UID` on the original alarm when it has none) and `ACKNOWLEDGED` on the original, and Thunderbird's `X-MOZ-SNOOZE-TIME` (or `X-MOZ-SNOOZE-TIME-<occurrence>`) on the event; both forms are read, from Mulberry or from other clients; dismissing a snoozed reminder removes the snooze alarm and the `X-MOZ-SNOOZE-TIME` property. Needs a reminder window of its own instead of the note alert (several reminders at once, as a list, like Thunderbird's) | **live:** snooze 5 minutes: shown again after 5 minutes, also after a restart in between; snoozed in Thunderbird, shown in Mulberry at the snooze time, and the reverse; the event read back from the server has both forms | M |
| R4 | **`X-MULBERRY-LAST-TRIGGER` bug** (section 1): record the trigger just shown | a repeating reminder (REPEAT 2, DURATION 5 minutes): each repetition shown once | S |
| R5 | **Reminders of recurring events:** a relative trigger computed for each occurrence (the next one due), and `ACKNOWLEDGED`/`X-MOZ-LASTACK` covering the occurrences up to it, not the whole series | a daily event with a reminder: shown every day, dismissed each day | M |
| R6 | **Servers:** check that the properties survive a round trip on the servers used (Google's CalDAV with stage 5 of OAUTH2-PLAN.md, Fastmail/Cyrus, Radicale or Baïkal) | `ACKNOWLEDGED`, `X-MOZ-LASTACK`, the snooze alarm and `X-MOZ-SNOOZE-TIME` read back unchanged | S |
