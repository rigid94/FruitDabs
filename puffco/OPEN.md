# Open points: what was decided, and what only the hardware can tell

## A. To try on a console with a real Peak Pro

1. **Does the device send an Exchange MTU Request of its own?** If it does, and ours to it gets lost, it
   hangs up after 30 s. `bt_att_answer_unseen_mtu_request(h, true)` would answer a request that was never seen. It is
   **off**: the loss targets are met without it, and a device that asked nothing would receive a response it did not
   expect. `bt.log` shows whether the request comes. If connections drop with reason 0x13 about 30 s after they began,
   switch it on in `peak_session_start`.
2. **Can `/p/app/ltrn/cmd` be read?** The full poll reads it, so the lantern switch follows the device. If the
   device refuses the path (the first Peak Pro tried, firmware AR, does), or contradicts what the app has just written, it is not read again on that connection and
   the app's own flag stands. `bt.log` shows which.
3. **Reopening a chip that was taken away**, finding a link that died unseen, the repeated pairing after a lost
   refusal, and light writes on a program-form device have run against the simulator only.
4. **The link's timing.** A Peak Pro asks for another connection interval as it connects, and one of two hung up 33 s later
   (reason 0x3B) when it got no answer. It is answered now, and set by us when no request was heard (`bt/NOTES.md`).
   The other Peak Pro has been seen to get it; the one that hung up has not been logged with this build.
5. **What makes a steady program-form light steady** is a guess: one colour followed by zeros only, with `plDenom`
   absent or 1.

## B. Rules kept on purpose

1. **A start is never sent twice.** A start, a boost and a power-off are
   sent once. When the reply to a start is lost the state is read: preheating means it worked. When the reply to a
   boost is lost the status says that it failed, although it may have worked.
2. **Moods are recognised give or take one step per channel**, for runs saved by builds before this backend, which rounded
   differently. Anything further off shows as Custom. The pages should make and compare runs only through `peak_mood_make`.
3. **The worker can be ended and joined**, for the tests and for an orderly exit.

## C. Decisions

**The link**

1. Silence from a device that was already encrypted, while its service is opened or it is being unlocked, counts as
   "unreachable", and is retried. "Not a Peak Pro" and "unlock refused" need an actual answer.
2. The chip taken away in the middle of an attempt counts as "controller unavailable": tried again in 5 s.
3. Opening the chip: one attempt and six more, 5 s apart; then it waits for the user, whose next command starts a new
   count.
4. A discovery step that timed out is repeated once when the link is still there. It made the difference between 32 and
   37 of 40 connections at 35 % loss.
5. After a failed pick of a device that is not the one in use nothing is retried, and the device in use is not gone
   back to until the pages post a resume. "Needs pairing", "not a Peak Pro" and "unlock refused" are not retried either.
6. Paired without receiving a key has a status of its own.
7. Names: the device's own name, else the advertised one, else "Puffco".

**Reading**

8. Timing runs on the transport's monotonic clock. Only `cycle_start` is on the host's clock. The host's for
   both would not do: a clock that jumps would then upset the polling.
9. A poll is given up when its first question is not answered after all resends, or after two unanswered ones in a row,
   so that a waiting command gets its turn.
10. A long value whose large parts go unanswered is read in parts of 16 bytes.
11. The battery's fallback value is taken only when it makes sense as a percentage; whole numbers that could be tenths or
    hundredths of one are not guessed at.
12. The cycle's length is filled in later when the cycle is first seen before the duration was read. Boosts are not added:
    how much one adds is not known.

**Commands**

13. A command that needs the device belongs to the connection it was posted for. If that has ended, it is dropped. A
    dropped save still moves its counter.
14. Before a save or a light change the state is read afresh. If it cannot be read nothing is written.
15. Power-off: a lost reply is settled by whether the link drops within about 2 s. A drop within 10 s of the command
    counts as the power-off; after that a drop is a drop.
16. Brightness when the present value is unknown starts from 200.
17. Closing a long write that answers with an error after the close had to be sent twice counts as done: the first one was
    carried out.

**Moods**

18. HSV is computed in double precision. Duo's second colour is rounded to whole numbers before blending, and the first
    entry is always exactly the chosen colour. Values that fall on a half are rounded away from zero. The worked examples
    in `tests/test_peak_data.c` are computed by hand from the formulas.

**Files**

19. The remembered devices are in `puffcos.txt`, not in the host's settings. Anything unexpected in the file makes it read
    as empty; the next pairing replaces it.
20. `bt.log` is moved to `bt.old.log` at a start when it is over 2 MB, so that the two together stay bounded except within
    one very long run.

22. `link.txt` is there while a link is up: its handle and the time of the console's boot. Seen on a PS5: a run that ended
    without hanging up left its link in the controller, the Puffco stopped advertising, and a new connection to it waited
    in vain instead of failing with Connection Already Exists. Also seen there: Read RSSI answering with success for a
    handle closed two seconds earlier, so that answer alone doesn't prove a link.

**Notifications**

21. The worker counts the two events in the snapshot (`ready`, `low_battery`). The same rules are there as a function
    for pages that prefer to run them themselves.
