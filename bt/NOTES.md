# The Bluetooth stack and the simulator: notes for whoever builds on them

Everything a layer above needs is in three headers: `bt/bt.h` (the stack), `bt/bt_usb.h` (the console's transport,
one call) and `sim/sim.h` (the PC simulator). `bt/bt_internal.h` and `sim/sim_internal.h` are not for you.

The layer above exists: `puffco/` (the Lorax client, the link and the session; `API.md` describes it to the pages) and
`sim/sim_peak.h` (a simulated Peak Pro). These notes are for work on it or below it.

Contents: 1 the rules, 2 return codes, 3 the API by task, 4 a connect attempt, 5 what the stack does by itself,
6 the transports, 7 the simulator, 8 writing tests, 9 the Makefile, 10 measured under loss.

---

## 1. The rules

- **One thread.** A `bt_host` has no locks. Every `bt_` call on it must come from the same thread (the session's
  worker). The cheap getters (`bt_link_up`, `bt_att_mtu`, `bt_get_counters`, ...) are not safe from another thread
  either: copy what the UI needs into your own snapshot.
- **Calls block.** Anything that talks to the controller or the device waits for the answer, resends, and returns
  only with an outcome. Bounds are in section 3. Nothing ever waits without a limit.
- **Time passes only inside the stack.** The stack takes the time from the transport (`bt_now`) and waits only in
  the transport's wait. Do the same: to let time pass, call `bt_wait` or `bt_pump`; never `sleep`, never a
  condition variable with a timeout of its own while a link is up. Reasons: the device's own requests are answered
  only while one of the stack's calls is running (a device left unanswered for 30 s drops the link), and under
  the simulator the clock is virtual and stands still unless the transport's wait is called.
- **A call that answers at once must not become a busy loop.** `bt_gatt_next_notification` returns
  `BT_ERR_LINK_DOWN` immediately when the link is down, every call returns `BT_ERR_CLOSED` or `BT_ERR_GONE`
  immediately in those states. `bt_wait` lets its whole time pass in every state, closed and gone included: use it
  for "try again in 5 s".
- **Only the commands the app needs are sent.** No HCI Reset anywhere.
  `tests/fixture.h` checks this after every test (`fx_end`); keep that check in your own tests.
- **Lengths.** A value for `bt_gatt_write` or `bt_gatt_write_cmd` must fit the MTU: `len + 3 <= bt_att_mtu(h)`,
  else `BT_ERR_PARAM`. Before the MTU is exchanged that is 20 bytes.

## 2. Return codes

One convention for every call that can fail:

| Value | Meaning |
|---|---|
| 0 | done |
| negative | a `BT_ERR_` code, below |
| positive | a code from the other side in the call's own protocol: an ATT error code from `bt_gatt_` and `bt_att_` calls, the device's Pairing Failed reason from `bt_pair`, a `BT_ENC_` outcome from `bt_encrypt` |

| Code | When |
|---|---|
| `BT_ERR_TIMEOUT` | Nothing came back after every resend, and the link is still there (the stack asked). The request may have been carried out. |
| `BT_ERR_LINK_DOWN` | The link is known down: a Disconnection Complete was seen, or the controller answered "unknown handle". Recorded; `bt_link_down_reason` tells why. |
| `BT_ERR_GONE` | The device node refused a command or a write (the controller was "taken away"). Every link is down, every call answers this until `bt_open` is called again. |
| `BT_ERR_CLOSED` | The stack is not open. |
| `BT_ERR_UNAVAILABLE` | `bt_open` only: the chip could not be opened. The transport is closed; try again later. |
| `BT_ERR_PARAM` | Bad argument, or a value too long for the MTU. Nothing was sent. |
| `BT_ERR_PROTOCOL` | The answer made no sense (a discovery response out of its range, a short PDU). |
| `BT_ERR_REFUSED` | `bt_connect`, `bt_scan_start`: the controller refused; `bt_last_hci_status` has the status. |
| `BT_ERR_NO_ANSWER` | `bt_connect` only: the device did not answer (out of range, asleep, off). |
| `BT_ERR_BUSY` | `bt_connect` while a link is up. |
| `BT_ERR_IO` | A write to the controller failed but the controller is still there. From `bt_gatt_write_cmd`: the command did not leave, and was not resent. |
| `BT_ERR_NOT_FOUND` | Discovery: no such service, or the characteristic has no CCCD. |
| `BT_ERR_PAIRING` | `bt_pair` stopped the pairing itself; `bt_pair_own_reason` (key size too small 0x06, confirm value wrong 0x04, short-term key not accepted 0x08). |

`bt_err_name(rc)` gives a short text for the log. `bt_att_needs_pairing(rc)` is true for the two ATT errors that
mean "encrypt this link first" (0x05 and 0x0F).

## 3. The API by task

### Open the controller

```c
bt_transport tp = bt_ps5_transport(log_fn, log_arg);   /* console; sim_transport(s) on a PC */
bt_host *h = bt_host_new(&tp, log_fn, log_arg);        /* the transport struct is copied     */
int rc = bt_open(h);
```

- `BT_OK`: open and brought up. A bring-up whose answers were all lost still succeeds, with defaults (ACL length
  27, three packets in flight); a missing address is asked for again by `bt_pair`.
- `BT_ERR_UNAVAILABLE`: the chip is not there or is busy (another copy of the app holds it for a moment). The
  transport is left closed. The policy "every 5 s, six times" is yours: `bt_wait(h, 5000)` works while closed.
- `BT_ERR_GONE`: the device refused during bring-up; also left closed.
- Takes a few ms; up to about 4.5 s when every answer is lost.
- `bt_open` on an open, healthy stack does nothing and returns 0.

### Scan

```c
uint8_t uuid[16] = { /* the service UUID, least significant byte first */ };
rc = bt_scan_start(h, uuid);            /* or NULL: no UUID to watch for */
int n = bt_scan_listen(h, 4000);        /* blocks 4 s; number of distinct devices, or negative */
bt_scan_stop(h);
for (int i = 0; i < bt_scan_count(h); i++) {
    const bt_scan_device *d = bt_scan_get(h, i);   /* addr, addr_type, rssi (best), name, company, has_uuid */
}
```

- One entry per address; facts from several reports are merged (name from the scan response, company id from the
  advertisement, the best RSSI). A lost report only means a fact arrives later or not at all: check `has_company`,
  `has_uuid` and `name[0]` rather than expecting all of them. `bt_scan_listen` may be called repeatedly.
- `n == 0` (no device of any kind) is the sign of a dead radio; "no Puffco among n devices" is another outcome.
- The result stays readable until the next `bt_scan_start`. Room for 40 devices; `bt_scan_overflow` counts the
  reports that found no room.
- `addr_type` must be carried into `bt_connect` and stored with the remembered device.
- A refused enable returns `BT_ERR_REFUSED` and leaves an empty result. Lost answers are tolerated: if the scan
  did start, the reports say so.
- `bt_scan_listen` only listens, so a controller taken away during it shows as "nothing heard"; the next command
  (`bt_scan_stop`, `bt_scan_start`) finds out and `bt_is_gone` turns true.

### Connect

```c
rc = bt_connect(h, d->addr, d->addr_type);
```

- `BT_OK`: the link is up, `bt_link_handle` is valid, the ATT MTU is 23 until exchanged, nothing is encrypted.
- `BT_ERR_NO_ANSWER`: nothing in 8 s (then the creation was cancelled; nothing is left pending).
- `BT_ERR_REFUSED`: see `bt_last_hci_status`. 0x0B after two attempts means a link exists whose handle could not
  be found.
- A running scan is stopped first. A link left by an earlier run ("Connection Already Exists") is found, closed,
  and the connection made again, inside the call.
- A lost Connection Complete is survived by asking the controller for the handle ("found by asking" in the log
  and counters).
- Usually 0.1 to 0.2 s. Out of range: 8.5 to 9 s. With a stale link and heavy loss: up to about 30 s.
- A failed connect can, rarely, leave a link in the controller that the stack could not find (every answer of the
  search lost). The device then stays connected and silent until the next `bt_connect` to it, which closes that
  link first. Nothing to do about it above, but do not be surprised by a device that looks connected in a test.

### Pair (no key, or the key was refused)

```c
bt_bond bond;
rc = bt_pair(h, &bond);
```

- `BT_OK`: the link is paired and encrypted. `bond.bonded` tells whether a long-term key came with it; if so store
  `bond.key`, `bond.ediv`, `bond.rand` (and `bond.key_size` if you like). Not bonded is usable now and pairs again
  next time. `bond.response` holds the device's Pairing Response as received (the stack logs it too).
- positive: the device's Pairing Failed reason. `BT_SMP_NOT_SUPPORTED` (0x05) is "not in pairing mode".
- `BT_ERR_TIMEOUT`: no answer to a step in three sends, and the link is still there (the stack asked): run
  `bt_pair` once more from the top.
- `BT_ERR_LINK_DOWN`: the link died on the way; a link that vanished silently is noticed here in under 25 s.
- `BT_ERR_PAIRING`: stopped on our side, see section 2.
- Worst case about 40 s (three steps of 3 x 3 s, 2.5 s for the encryption, 6 s for the keys); normally 0.2 s.
- The device's own ATT requests are answered throughout.

### Encrypt with a stored key

```c
rc = bt_encrypt(h, key, ediv, rand, BT_ENC_WAIT_STORED_KEY);
```

| Result | Meaning | Do |
|---|---|---|
| `BT_ENC_ON` | the controller reported it | go on |
| `BT_ENC_PROBABLY_ON` | no event came and the link is alive (the stack asked) | go on; the first protected read proves it either way |
| `BT_ENC_KEY_MISSING` | the device no longer has this key; link up, not encrypted | pair |
| `BT_ENC_REFUSED` | any other refusal; link up, not encrypted; `bt_last_hci_status` | pair |
| `BT_ERR_LINK_DOWN` | the link is gone (noticed in under 3 s for a link that vanished silently) | "unreachable", keep the key |

- After `BT_ENC_PROBABLY_ON`, a protected read that answers "needs pairing" means the key's refusal was lost on the
  way: pair, and read again.
- `bt_link_encrypted` is what the stack was told, so it stays false after `BT_ENC_PROBABLY_ON`.

### MTU

```c
bt_att_exchange_mtu(h);          /* once per connection, after the link is secured; failure is not fatal */
uint16_t mtu = bt_att_mtu(h);    /* 23 to 185: the smaller of ours and the device's */
```

The MTU also changes when the device asks first (it usually does, within 10 ms of the connection): read
`bt_att_mtu` when you need it, do not cache it across calls.

### Discover

```c
uint16_t first, last, cccd;
bt_gatt_char c[24];
int n;
rc = bt_gatt_find_service(h, service_uuid, &first, &last);    /* BT_ERR_NOT_FOUND: not this kind of device */
rc = bt_gatt_find_chars(h, first, last, c, 24, &n);           /* in handle order */
rc = bt_gatt_find_cccd(h, &c[i], &cccd);                      /* BT_ERR_NOT_FOUND: it has none */
```

- UUIDs are 16 bytes in wire order (least significant byte first), as they appear in advertising data and in
  `bt_gatt_char.uuid`; compare with `memcmp`. `uuid_len` is 2 for the 16-bit ones.
- `value_handle` is what to read, write and match notifications against; `props` has the `BT_GATT_PROP_` bits.
- The handles can be stored with the remembered device and used on the next connection without any of these
  calls. If stored handles fail for a reason other than "needs pairing" or "link down", discover again.
- `BT_ERR_PROTOCOL` from these calls means a response did not fit the question. It is rare and worth one more try.

### Read, write, subscribe

```c
size_t len;
rc = bt_gatt_read(h, handle, buf, sizeof buf, &len);     /* a longer value is cut to the buffer */
rc = bt_gatt_write(h, handle, data, n);                  /* Write Request: answered, resent if not */
rc = bt_gatt_write_cmd(h, handle, data, n);              /* Write Command: sent once, see below */
rc = bt_gatt_subscribe(h, cccd, false);                  /* true: indications */
```

- Requests (`read`, `write`, `subscribe`, the discovery calls, the MTU exchange) are sent up to five times, 1.5 s
  apart: at most 7.5 s, then the stack asks whether the link exists and returns `BT_ERR_TIMEOUT` or
  `BT_ERR_LINK_DOWN`. A positive result is the device's ATT error.
- **`bt_gatt_write_cmd` is never resent by the stack**, under any fault. 0 means "handed to the controller", not
  "the device has it". `BT_ERR_IO` means it did not leave. Whether to send a command again is the caller's
  decision (a new sequence number for what is safe to repeat; never for what is not).

### Notifications, and pumping while waiting

```c
bt_notification n;
rc = bt_gatt_next_notification(h, &n, 1500);     /* 0, BT_ERR_TIMEOUT, BT_ERR_LINK_DOWN, BT_ERR_GONE */
if (rc == 0 && n.value_handle == reply_handle) { /* n.data, n.len */ }

bt_gatt_drop_notifications(h);                   /* before a command whose reply you will wait for */
rc = bt_wait(h, 5000);                           /* idle for 5 s, serving the link */
rc = bt_pump(h, 100);                            /* returns after the first traffic or 100 ms */
```

- Notifications and indications of every subscribed characteristic come through this one queue, in order of
  arrival, with their value handle. Indications are confirmed by the stack.
- The queue holds 16; when nobody takes them the oldest are dropped (counted). Take them, or drop them before a
  request and reply exchange.
- A reply can be lost, and so can one fragment of it; either way it simply never arrives.
- Two notifications that each lose a fragment, back to back, can in principle be glued into one wrong PDU of the
  right length. The stack cannot see that. A protocol on top should check what it receives (sequence number,
  length, status) rather than trust that a notification is whole.
- `bt_wait(h, ms)` is the way to do nothing: it returns `BT_ERR_LINK_DOWN` as soon as a link that was up goes
  down, `BT_ERR_GONE` when the controller is taken away, else 0 after the whole time.

### Find out that the link died

- Every blocking call ends at once with `BT_ERR_LINK_DOWN` when a Disconnection Complete for the link arrives.
- `bt_link_up(h)` is the cheap check; `bt_link_down_reason(h)` is the HCI reason (0x13 the device hung up, 0x08
  supervision timeout, 0x3E the connection never got established, 0x3D the two ends hold different keys) or
  `BT_DOWN_BY_US`, `BT_DOWN_VANISHED`, `BT_DOWN_GONE`, `BT_DOWN_NEVER`.
- A Disconnection Complete can be lost. `bt_link_check(h)` asks the controller (one Read RSSI, up to three sends):
  0 alive, `BT_ERR_LINK_DOWN` (now recorded), `BT_ERR_TIMEOUT` (no answer, still unknown). The stack calls it
  itself wherever a wait ran out (ATT, pairing, encryption), so a `BT_ERR_TIMEOUT` from those calls already means
  "and the link was still there". Call it yourself when a reply of your own protocol stays away.
- A link that is recorded and then reported down with 0x3E within a second or so never carried data: treat it as
  "could not connect".

### Disconnect, close, reopen

```c
bt_disconnect(h);     /* always leaves the link down; up to 2 s when the event is lost, 3.5 s at worst */
bt_close(h);          /* closes the transport; sends nothing */
bt_host_free(h);      /* bt_close, then frees */
```

- Disconnect before closing. `bt_close` on a live link walks away from it: the controller keeps the link, and the
  next run finds it as a stale one (handled by `bt_connect`, at the cost of a second or two).
- **Taken away.** When a call returns `BT_ERR_GONE`: the link is down (`BT_DOWN_GONE`), `bt_is_gone(h)` is true,
  and every call returns `BT_ERR_GONE` without touching the device. Call `bt_open(h)`: it closes the stale device
  and opens it afresh, once. Then connect as usual; the stored key still works.
- Settings made with `bt_set_random` and `bt_att_answer_unseen_mtu_request` survive close and open.

## 4. A connect attempt, in the stack's calls

The whole attempt, as the tests do it (`connect_attempt` in `tests/test_faults.c` is this code, used for the
runs under loss):

```c
if (bt_connect(h, addr, addr_type) != BT_OK) -> "unreachable"
if (have_key) {
    rc = bt_encrypt(h, key, ediv, rand, BT_ENC_WAIT_STORED_KEY);
    if (rc < 0) -> disconnect, "unreachable" (keep the key)
    secured = rc == BT_ENC_ON || rc == BT_ENC_PROBABLY_ON;
}
if (!secured) {
    rc = bt_pair(h, &bond);
    if (rc == BT_ERR_TIMEOUT) rc = bt_pair(h, &bond);      /* once more from the top */
    ...                                                    /* 0x05: not in pairing mode; link down; other */
}
bt_att_exchange_mtu(h);                                    /* not fatal */
handles: stored, or bt_gatt_find_service / find_chars / find_cccd
rc = bt_gatt_read(h, version_handle, ...);
if (bt_att_needs_pairing(rc) && secured by key && not paired in this attempt)
    -> drop the key, bt_pair, read again (at most once)
bt_gatt_subscribe(h, reply_cccd, false); ...
on any failure after bt_connect: bt_disconnect(h)
```

## 5. What the stack does by itself

- Answers the device's own ATT requests whenever one of its calls is running: Exchange MTU with 185 (and adopts
  the smaller value), discovery and read or write requests with the error responses of the Core spec. This starts with
  the first packet of the link, including packets that arrive before the Connection Complete.
- Grants the device's Connection Parameter Update Request if its numbers are valid, and has the controller apply it
  (LE Connection Update), at an interval as near to 30 to 50 ms as the device's range allows. One of two Peak Pros
  hung up 33 s after connecting, reason 0x3B, while this went unanswered. The request can be lost on its way in (one of the first three
  connections watched on a console), so a link on which none was heard for 2 s is set to 15 ms, which is what a Peak Pro asks for. Other signaling requests get a Command Reject.
- Ignores the device's SMP Security Request and anything on other L2CAP channels (counted as `pdus_ignored`).
- Keeps at most three ACL packets in flight (fewer if the controller has fewer buffers) and takes a credit back
  after 100 ms if its completion event never came.
- Throws away what it cannot trust: cut-off transfers, PDUs with a fragment missing, half-built PDUs older than
  1 s, advertising reports that arrive while no scan of its own runs, discovery responses outside the range asked
  about.
- Logs the Pairing Response, each resend that gives up, and why a link went down. `bt_log_counters(h)` writes two
  lines of totals: worth calling once per connection attempt and at the end of a session.

One thing it does **not** do unless told. The device's own Exchange MTU Request can be lost on its way in like any
other packet, and a request that was never seen is never answered: the device then hangs up 30 s after the
connection (reason 0x13). `bt_att_answer_unseen_mtu_request(h, true)` makes `bt_att_exchange_mtu` send one
Exchange MTU Response at its end on a link where no request from the device has been seen
(`bt_att_peer_asked_mtu`). In the simulator this removes most of what still fails under heavy loss (section 10).
It is off by default because a device that has no request open receives a response it did not ask for, and what a
real Peak Pro does then has not been tried; the stacks commonly used in such devices ignore it. It is a decision
for a test on the hardware, see `puffco/OPEN.md`.

## 6. The transports

`bt_transport` (in `bt/bt_transport.h`) is six functions: open, close, send a command, send an ACL packet, wait for
traffic up to N ms, and the clock. Received transfers are handed to the stack from inside those calls. Two exist:

- **Console:** `bt_ps5_transport(log, log_arg)` in `bt/bt_usb.h`; one static instance, PS5 build only
  (`bt/bt_usb_ps5.c` holds the ioctls, `bt/bt_usb.c` the rules and is tested on the PC with a fake device node in
  `tests/test_usb.c`). It finds `/dev/ugen0.2` (then the other nodes), checks the descriptor before sending
  anything, and never touches the second function of the chip.
- **PC:** `sim_transport(s)`.

Link `bt/bt_usb_ps5.c` only into the console build; a PC build that needs a transport links `sim/` instead.

## 7. The simulator

A `sim` is a world: one controller, any number of peripherals, a virtual clock, faults. It is deterministic: the
same seed and the same calls give the same run. Every `sim_` function takes the world's lock, so it may be called
from a test thread while another thread runs the stack. Callbacks you register run with that lock held, on the
thread that is inside the transport; they may call `sim_` functions.

### The world and the clock

```c
sim *s = sim_new(seed);
bt_transport tp = sim_transport(s);
bt_host *h = bt_host_new(&tp, log, NULL);
...
bt_host_free(h); sim_free(s);
```

- The clock starts at 1000 ms and moves only inside the transport's wait: to the next delivery, or to the end of
  the wait. A test with minutes of timeouts runs in milliseconds.
- `sim_now(s)`; `sim_after(s, ms, fn, arg)` runs a function of yours at a later instant (to flip a switch in the
  middle of a blocking call); `sim_advance(s, ms)` lets time pass while the stack is *not* listening: what
  the controller sends meanwhile waits in 48 event slots and 16 ACL slots, as on the console, and the surplus is
  lost.
- **A test that hangs fails.** When the clock passes the limit (`sim_set_time_limit`, default two virtual hours)
  the process says why and exits with status 3; so does a stack that keeps waiting 0 ms with nothing to receive.
  The Makefile adds a real-time limit of 600 s per test program on top.

### The stack on a thread of its own

A worker thread that loops over `bt_wait` on a free-running virtual clock would burn through hours of virtual
time in a second. Hold the clock instead:

```c
sim_hold_clock(s, true);          /* before the worker starts */
... start the worker ...
sim_run(s, 2000);                 /* exactly 2 s of virtual time pass; returns when the worker has used them
                                     up and is back in the transport's wait */
... look at shared state, flip switches, post a command ...
sim_run(s, 500);
...
sim_hold_clock(s, false);         /* before joining the worker: lets it run free to its end */
```

- Between two `sim_run` calls nothing moves, so the test may read what the worker wrote and change the world
  without races, and the whole run stays deterministic.
- `sim_grant(s, ms)` only grants (for a ticker that feeds real time to an interactive PC build, for example).
- For this to work the worker must spend all of its waiting inside the transport (`bt_wait`, `bt_pump`, or any
  blocking `bt_` call), also when it has nothing to do, when the stack is closed, and when the link is down. A
  worker that sleeps on a condition variable stops the clock: `sim_run` then gives up after 30 real seconds with a
  message and exit status 3. To take commands from the UI, poll the queue between short waits
  (`bt_pump(h, 20)` returns after the first traffic or 20 ms).
- Examples: `test_stack_on_its_own_thread` in `tests/test_faults.c`, and all of `tests/test_session.c`.

### The controller

Defaults: address 00:11:22:33:44:55 (`sim_ctrl_set_address`), LE buffers of 27 bytes and 4 packets
(`sim_ctrl_set_le_buffers`; a length of 0 makes it report shared buffers, `sim_ctrl_set_classic_buffers`), handles
from 0x0040 (`sim_ctrl_set_first_handle`), encryption takes 30 ms (`sim_ctrl_set_encryption_delay`).
`sim_ctrl_set_exists_in_event` reports "Connection Already Exists" in the event instead of the status;
`sim_ctrl_set_coalesce_events` packs events of one instant into one transfer;
`sim_ctrl_leave_scan_running` and `sim_ctrl_leave_creation_pending` leave state behind as an earlier run would.

To inspect: `sim_ctrl_command_count(s, opcode)`, `sim_ctrl_last_command`, `sim_ctrl_opcodes_seen` /
`sim_ctrl_opcode_at`, `sim_ctrl_scanning`, `sim_ctrl_creating`, `sim_ctrl_link_count`, and `sim_get_stats(s)`:
opens, closes, refusals, resets (must stay 0), Read RSSI probes, and the host's own mistakes
(`host_acl_too_long`, `host_acl_bad_flag`, `host_acl_overflow`, `commands_unknown`, ...).

### A peripheral

```c
static const uint8_t addr[6] = {0x01, 0xA0, 0x33, 0x22, 0x11, 0xC0};   /* least significant byte first */
sim_periph *p = sim_periph_new(s, addr, 1 /* random address */);

uint8_t adv[31], rsp[31];
size_t n = sim_ad_flags(adv, 0, 0x06);
n = sim_ad_company(adv, n, 0x0C03, NULL, 0);          /* or sim_ad_uuid128(adv, n, uuid) */
size_t r = sim_ad_name(rsp, 0, "My Peak", true);
sim_periph_set_adv(p, adv, n, rsp, r);                /* the scan response is a report of its own */
sim_periph_set_rssi(p, -48);
```

It is powered, in range, connectable and **not pairable** until told otherwise. Switches:
`sim_periph_set_pairable`, `_set_in_range` (a link times out 2 s after leaving), `_set_powered`,
`_set_connectable`, `_set_answers_connections` (advertises, never connects), `_set_adv_interval`,
`_set_reports_combined`. `sim_periph_disconnect(p, 0x13)` makes it hang up. `sim_periph_set_link_hook` tells you
when its link goes up, down or encrypted. `sim_periph_set_user` / `sim_periph_user` carry a pointer of yours.

After a connection it sends its own Exchange MTU Request (at 10 ms) and Security Request (at 12 ms), and drops the
link with reason 0x13 when its MTU request goes unanswered for 30 s (`sim_periph_set_mtu_request`,
`_set_security_request`, `_set_att_timeout`; counted in `att_timeouts`).

### Its attribute table

Attributes get consecutive handles from 0x0001 in the order of the calls. UUIDs are 2 or 16 bytes in wire order.

```c
static int my_read(void *ctx, sim_periph *p, uint16_t handle, uint8_t *out, size_t cap);
        /* fill out, return the length; or a negative ATT error code, e.g. -0x0E */
static int my_write(void *ctx, sim_periph *p, uint16_t handle, const uint8_t *data, size_t len,
                    bool with_response);
        /* return 0, or an ATT error code */

uint16_t svc   = sim_gatt_service(p, service_uuid, 16);
uint16_t ver   = sim_gatt_char(p, version_uuid, 16, 0x02, SIM_SEC_READ, NULL, NULL, NULL);
sim_gatt_set_value(p, ver, (const uint8_t *)"v1.2", 4);         /* no callback: a stored value */
uint16_t cmd   = sim_gatt_char(p, command_uuid, 16, 0x04, SIM_SEC_WRITE, NULL, my_write, me);
uint16_t reply = sim_gatt_char(p, reply_uuid, 16, 0x10, 0, NULL, NULL, NULL);
uint16_t cccd  = sim_gatt_cccd(p, SIM_SEC_WRITE);               /* belongs to the characteristic before it */
sim_gatt_descriptor(p, 0x2901, (const uint8_t *)"text", 4);
sim_gatt_skip_handles(p, 3);                                    /* a gap before the next service */
```

- `sim_gatt_char` returns the value handle (the declaration is the handle before it). The fourth argument is the
  properties byte.
- `SIM_SEC_READ` / `SIM_SEC_WRITE`: on a plain link a read or Write Request answers Insufficient Encryption (0x0F;
  `sim_periph_set_insufficient_code` for 0x05), counted in `insufficient`; a Write Command is dropped silently,
  counted in `commands_dropped`.
- A write callback may answer on the spot: `sim_gatt_notify(p, reply, data, len)` from inside it sends a
  notification (only while connected and the CCCD asks for it; values longer than the MTU allows are cut).
  `sim_gatt_indicate` likewise. To answer later, or to run a device's own state machine on virtual time, use
  `sim_after`.
- `sim_gatt_cccd_state`, `sim_gatt_get_value`, `sim_periph_mtu`, `sim_periph_connected`, `sim_periph_encrypted`,
  `sim_periph_handle` to inspect; `sim_periph_att_count(p, opcode)` counts the ATT PDUs the host sent;
  `sim_periph_host_answers` / `_host_answer` show what the host answered to the device's own requests.
- Server behaviour to exercise the client: `sim_periph_set_server_mtu`, `_set_entries_per_response` (discovery in
  several rounds), `_set_mute` (answers nothing), `sim_periph_send_att` / `_send_l2cap` (any PDU, as it is).

A complete example with three services, a protected value, a command and reply pair and a long value is
`fx_gadget` in `tests/fixture.h`.

### The simulated Peak Pro

`sim/sim_peak.h` builds one on top of a peripheral: `sim_peak_new(s, &config)`, and `sim_peak_periph(d)` for all the switches
above. Unlike a bare peripheral it starts in pairing mode. It has every value by its path (`sim_peak_get`, `_set`, `_fail`,
`_reads`, `_writes`), both forms of light, a heat cycle on virtual time (`sim_peak_start_cycle`, `_set_preheat`), and faults
at the level of its own protocol: `sim_peak_lose_commands`, `_lose_replies`, `_delay_replies`, `_set_silent`, `_refuse_unlock`,
`_set_limits_reply`, and a hook that runs ahead of every command. `sim_peak_get_stats` counts what it was asked to do, the
host's mistakes included: `oversize` and `locked` must stay 0. While the worker runs on a clock that is not held, the
counters are its own: read them after it has ended.

### Its Security Manager and bonds

Legacy Just Works responder with a real confirm check. After encryption with the short-term key it sends a fresh
long-term key, EDIV and Rand and stores them. `sim_periph_set_key_mode` (`SIM_KEYS_SENT`, `_NOT_OFFERED`,
`_OFFERED_NOT_SENT`), `_set_max_key_size`, `_set_auth_req`, `_set_strict_repeats` (fails the pairing when a PDU is
repeated), `_set_wrong_confirm`. The bond store: `sim_periph_bond_count`, `sim_periph_bond`, `sim_periph_add_bond`,
`sim_periph_forget_bonds` ("it forgot us": the next `bt_encrypt` answers `BT_ENC_KEY_MISSING`). Statistics in
`sim_periph_get_stats(p)`: `pairing_requests`, `pairings_completed`, `confirm_failures`, `smp_repeats`,
`last_request`, ...

A start of encryption with a key the device does not hold leaves an encrypted link unencrypted, on both sides.

### Faults

| Call | What it does |
|---|---|
| `sim_fault_loss(s, events %, acl to host %, acl to device %)` | random loss; `sim_fault_reseed` |
| `sim_fault_drop_every(s, nth event, nth acl to host, nth acl to device)` | periodic loss |
| `sim_fault_drop_event(s, code, sub, skip, count)` | lose particular events: `sub` is the LE subevent for 0x3E, the opcode for Command Complete (0x0E) and Command Status (0x0F); `SIM_ANY`, `SIM_FOREVER` |
| `sim_fault_drop_acl_to_host(s, skip, count)`, `_to_device` | lose particular ACL packets (fragments count one each) |
| `sim_fault_truncate_event(s, skip)`, `_truncate_acl` | cut the tail off a transfer |
| `sim_fault_link_vanish_next(s)`, `sim_fault_link_vanish(p)` | the link is gone and no Disconnection Complete comes |
| `sim_fault_take_away(s)` | the device node goes stale: commands and writes refused until close and open |
| `sim_fault_open_failures(s, n)` | opening fails n times; negative: until set to 0 |
| `sim_fault_acl_write_failures(s, skip, count)` | writes to the controller fail (not "gone") |
| `sim_fault_rx_stall(s, ms)` | nothing reaches the host for that long |
| `sim_inject_event`, `sim_inject_acl` | raw transfers into the host, for what no controller would send |
| `sim_fault_clear(s)` | all of the above off |

Examples: `sim_fault_drop_event(s, 0x3E, 0x01, 0, 1)` loses exactly the next LE Connection Complete;
`sim_fault_drop_event(s, 0x05, SIM_ANY, 0, SIM_FOREVER)` every Disconnection Complete;
`sim_fault_drop_event(s, 0x0F, 0x2019, 0, 1)` the next Command Status of LE Start Encryption.

Several rules may be active. A rule that hits hides the event from the rules after it, and a rule that is still
skipping counts every matching event it sees.

Loss on the console is inbound only. Loss toward the device exists in the simulator for testing the retries and
is not part of the hardware's behaviour.

### Seeing what happens

`sim_set_trace(s, fn, arg)` gives every packet through the transport as a line of text with its virtual time,
direction and fate:

```
  202077 cmd  0D 20 19 60 00 30 00 00 01 01 A0 33 22 11 C0 00 18 00 28 00 00 00 C8 00 00 00 00 00
  202077 evt  0F 04 00 01 0D 20
  202078 evt  3E 13 01 00 40 00 00 01 01 A0 33 22 11 C0 18 00 00 00 C8 00 00  (lost)
  202088 acl< 40 20 07 00 03 00 04 00 02 B9 00  (lost)
```

## 8. Writing tests

- `tests/testkit.h`: `CHECK`, `CHECK_EQ`, `CHECK_MEM`, `RUN(test_fn)`, `tk_finish(name)`. The CHECK macros are for
  the test's main thread only.
- `tests/fixture.h`: a world with a stack and one generic peripheral (`fx_start`, `fx_connect`, `fx_pair`,
  `fx_bonded_reconnect`), raw injection helpers, and `fx_end`, which checks after every test that the host made no
  mistake (no Reset, only listed opcodes, no oversized or wrongly flagged ACL packet, no overflow, no call on a
  closed transport) before freeing. The check alone is `fx_check_host(s)`, for a world built in another way.
- `tests/peakkit.h`: a world with simulated Peak Pros and a link driven from the test (`bench_connected`, `bench_add`,
  `bench_end`, `CHECK_OUTCOME`). The session's world is at the top of `tests/test_session.c`.
- Environment switches when running a test program by hand (`build/pc/test_stack`):
  `TEST_ONLY=text` runs the tests whose name contains the text; `TEST_LOG=1` prints the stack's log;
  `TEST_TRACE=1` prints every packet; `TEST_SEED=n` gives the runs under loss another seed.
- Each test should assert the outcome that is wanted, and bound its duration on the virtual clock
  (`sim_now` before and after) where there is one.

## 9. The Makefile

Append to the lists at the top and nothing else: `PUFFCO_SRC` (compiled for both), `PS5_ONLY_SRC`, `SIM_SRC` (PC
only: a simulated Peak Pro belongs here), `TESTS` (one program per `tests/<name>.c`, linked with everything).
`make test` runs every program and ends with `ALL TESTS PASSED (n test programs)`; `make ps5-check` compiles
`BT_SRC`, `PUFFCO_SRC` and `PS5_ONLY_SRC` with the SDK's compiler and ends with `PS5 CHECK PASSED`. Both use
`-Wall -Wextra -Werror`. `make test TESTS="test_stack"` runs a selection.

`make tsan` builds the session test once more with the thread sanitizer and ends with `THREAD CHECK PASSED`. Keep its flags
as they are: without `-fno-builtin` and with fortified headers gcc copies the snapshot in place, where the sanitizer does
not see it, and a missing lock goes unnoticed. Run it after any change to `puffco/peak_session.c`.

## 10. Measured under loss

`tests/test_faults.c` runs 40 connect attempts (section 4), alternating first pairings and reconnects with the
stored key, each followed by reads, eight commands with replies and a write, with events and inbound ACL packets
lost at random. A connect counts only if every step succeeded.

| Loss | Fixed seed in `make test` | Twelve other seeds | Pass mark |
|---|---|---|---|
| 20 % | 39 of 40 | 39 or 40 | 38 |
| 35 % | 35 of 40 | 30 to 37, one seed below the mark | 32 |
| 35 %, unseen MTU request answered | 39 of 40 | 36 to 40 | 32 |

What is left at 35 % is mostly one thing: the device's own MTU request is lost in 35 % of the connections, the
device hangs up 30 s later, and at that loss rate a connect attempt is often still under way then. The rest is five
answers lost in a row to one request (0.5 % per request at 35 %).

A layer on top that adds steps to the attempt (a handshake of several commands) adds exposure to both. Keeping the
attempt short matters more than anything else: stored handles instead of discovery, and no waits beyond the
stack's own.
