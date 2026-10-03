# Door button firmware and bench tests

Standalone Arduino firmware for the Olimex ESP32-PoE-ISO WROOM-32E,
4 MB flash. The default `bench` environment has
no network. The separate `ethernet` environment tests Ethernet link/DHCP only.
Those two environments have no credentials or HTTP requests. The separate
`status` environment performs authenticated HTTPS GETs only. These diagnostic
environments never control the door. The explicit `control` environment adds
physical-button toggles and requests a server-managed three-hour unlock.
No environment activates Wi-Fi or exposes an application server.
Existing server applications are unchanged.

## Build and load

Use PlatformIO Core (`pip install platformio` in a dedicated virtual environment).
From this directory: `pio run`. Platform/framework versions resolve from
`platformio.ini`. Generic ESP32 build settings are intentional: this test
does not initialize SD, and the default bench does not initialize Ethernet.

Before the first upload, preserve the entire original 4 MB flash with esptool
`read-flash 0 0x400000 backups/original-4mb.bin`. Keep backups private; they
may contain existing device configuration. Upload with
`pio run -t upload --upload-port /dev/cu.usbserial-110` (adjust port as needed).

## Wiring plan (power off before wiring)

Use EXT pin labels, not connector position guesses. Verified for WROOM only.
GPIO16 is deliberately avoided because of the board's I2C pull-up. Leave SD slot empty and
UEXT peripherals disconnected; GPIO13/14 also have SD/SPI roles.

| Signal | ESP32 GPIO / supply |
|---|---|
| Input circuit signal, Perma-Proto column 7 | GPIO33 |
| Input pull-up rail | 3.3 V, never 5 V |
| Input ground rail | GND |
| Red MOSFET driver signal | GPIO13 |
| Green MOSFET driver signal | GPIO14 |
| Blue MOSFET driver signal | GPIO32 |

Input circuit: 10 kΩ from 3.3 V to signal; 100 nF from signal to GND;
1 kΩ between signal and normally-open contact; switch common to GND.
Internal pull-up keeps the disconnected input stable during the initial test.
The Adafruit 5648 drivers are active-high, with separate LED power;
do not attach the RGB LED cathodes directly to ESP32 GPIOs.
LED power/harness wiring must be checked separately before connecting.

Manufacturer references:
- [Olimex board pinout](https://github.com/OLIMEX/ESP32-POE-ISO/blob/master/DOCUMENTS/ESP32-POE-ISO-PINOUT.png)
- [Rev.N schematic](https://github.com/OLIMEX/ESP32-POE-ISO/blob/master/HARDWARE/ESP32-PoE-ISO-Rev.N/ESP32-PoE-ISO_Rev_N.pdf)

## Serial test, 115200 baud

Outputs start off on every reset. Commands: `s` status, `r` red, `g` green,
`b` blue, `o` all off, `t` local red/green toggle demo. Any direct color/off
command leaves demo mode. These colors never represent actual door status.

Button edges must remain stable for 40 ms; one event per press, release to
re-arm. A button held at startup is ignored until released. Status prints
every five seconds. Opening the serial port can reset the board.

Verification checklist: build; backup; upload/verify; boot banner and serial
commands; confirm released input while disconnected; then power off and wire.
After wiring: verify each color, one event per press, no repeats while held,
release/repress, and safe all-off reset. Real hardware checks remain necessary.

Host logic tests (requires a C++17 compiler):
`c++ -std=c++17 -Wall -Wextra -Werror -I tests tests/bench_test.cpp -o /tmp/door-bench-test && /tmp/door-bench-test`.
This exercises the actual firmware loop with simulated GPIO/time, including
startup-held input, bounce, hold, release, colors, demo, and clock rollover.

With external hardware disconnected, `python tools/serial_check.py PORT`
(requires pyserial) resets the board, checks its banner/input and commands,
and ends with outputs off. This does not verify physical LED output.

## Initial bench verification, 2026-10-02

- ESP32-D0WD-V3 revision 3.1, 4 MB flash identified over USB.
- Full original flash saved privately in `backups/original-4mb.bin`;
  esptool verify-flash reported a matching digest before upload.
  SHA-256: `cd3517473707d59c3d915b52a3e16213cadce80d9ffb2b4371958fb7acb51a08`.
- Firmware build and host logic tests passed.
- Upload completed with flash hashes verified.
- USB startup banner, GPIO mapping, released input, zero presses and
  serial color/demo commands verified on board; ended with demo and outputs off.
- Physical input: one event per press, no repeats while held, three additional
  presses verified. Individual red/green/blue and off confirmed visually by user.
- Combined local red/green toggle confirmed visually; eight press/release cycles
  recorded. No production connectivity.

## Ethernet/PoE diagnostic environment

Build `pio run -e ethernet`; upload `pio run -e ethernet -t upload --upload-port PORT`.
This replaces the local toggle demo. Button presses are deliberately ignored.
The original bench test remains available with `-e bench`.

Uses Olimex's WROOM PHY configuration (addr 0, power GPIO12, MDC23, MDIO18,
LAN8720-compatible PHY, GPIO17 clock output):
[manufacturer configuration](https://github.com/OLIMEX/ESP32-POE/blob/master/SOFTWARE/PLATFORMIO/esp32-poe-iso.json).
Hostname is `door-button-bench`. Normal Ethernet stack/DHCP traffic is expected;
there are no application network requests or inbound application services.

- Blinking blue: waiting for Ethernet link and a nonzero IPv4 address.
- Steady blue: link is up and an IPv4 address is assigned. This does NOT prove
  server reachability or anything about the door.
- Blinking red: Ethernet initialization failed.

USB serial reports initialization, link, IP, gateway, MAC, speed, and duplex
every five seconds and on changes. Send `s` for status; other commands ignored.
Blue illumination can occur before a cable is connected as a waiting indicator.

Bring-up: upload via USB only; verify init OK/link DOWN; disconnect USB;
power from the PoE switch cable alone and observe blinking then steady blue.
Check the switch/DHCP lease for the hostname/MAC to obtain its address.
Use PoE alone when verifying PoE power, so USB cannot mask a power problem.
Keep the assembly on an insulating surface and never change wiring under power.

Network indication host test:
`c++ -std=c++17 -Wall -Wextra -Werror tests/network_indicator_test.cpp -o /tmp/door-network-test && /tmp/door-network-test`.
Ethernet hardware initialization and DHCP/PoE results must be verified separately.

Ethernet diagnostic verification, 2026-10-02: both environments build; both
host tests pass; diagnostic uploaded with flash hashes verified. USB-only
startup reports `ETH initialization: OK`, `link=DOWN`, `ip=0.0.0.0` as expected
without an Ethernet cable. User subsequently confirmed blinking then steady blue
on PoE alone. Reserved IPv4 address: `10.7.100.65`.

## Status-only HTTPS environment

Run `python tools/provision_status.py` from an authorized SSH workstation to
fetch the existing scoped device token and public root CA into
`private/device_secrets.h` (Git-ignored, directory 0700, file 0600).
Never commit the generated header, build outputs, or flash backups. The token
is embedded in the binary: physical flash extraction could recover it. No
flash encryption or secure boot has been enabled. Revoke/rotate the backend
token if the device or a credential-bearing artifact is lost.

Build/upload with `pio run -e status` and
`pio run -e status -t upload --upload-port PORT`. This environment has exactly
one HTTP request site, a GET to the fixed HTTPS state endpoint for Door Access
Hub (`a1614180-d15d-49e7-8179-accbb6685a5c`). The button is ignored. The token
has backend toggle permission, but this firmware has no toggle request path.

Uses the existing private CA to validate `home.grace`, including hostname and
certificate dates. No insecure fallback; redirects disabled. Requires DNS,
TCP443, and NTP (UDP123; pool.ntp.org, time.cloudflare.com, then DHCP gateway).
If time synchronization or HTTPS fails, it remains unknown rather than bypassing
verification. The existing hostname `door-button-bench` is retained.

- Red: fresh authenticated response says locked.
- Green: fresh authenticated response says unlocked.
- Blinking blue: waiting, disconnected, stale, or an error; NOT a lock state.

GET polling runs in a separate task, five seconds after each request completes.
The display loop remains responsive even during DNS/TLS/HTTP delays. Responses
must have HTTP200, a bounded Content-Length/body, the exact door ID, a boolean
locked value, and numeric nonnegative cache age. Remaining validity is reduced
by both backend cache age and the request duration. After 30 seconds total age,
the indication becomes unknown. Errors and link loss invalidate prior state.
Logs omit credentials and bodies; serial command `s` prints diagnostics only.

Host tests after the status dependency is installed:

```bash
c++ -std=c++17 -Wall -Wextra -Werror tests/status_policy_test.cpp -o /tmp/door-status-test
/tmp/door-status-test
c++ -std=c++17 -Wall -Wextra -Werror -I .pio/libdeps/status/ArduinoJson/src tests/status_payload_test.cpp -o /tmp/door-payload-test
/tmp/door-payload-test
```

Tests cover state colors, expiry, disconnection, clock rollover, strict types,
door scope, latency-adjusted freshness, and malformed/oversized responses.
User confirmed end-to-end PoE HTTPS reads: red while locked, then green after
unlocking through the existing control app.

Status-only verification, 2026-10-02: build, policy tests and payload tests
passed; token/header exclusion and owner-only permissions checked. Upload
completed with verified hashes. USB-only startup confirmed the correct banner,
Ethernet initialization OK, link DOWN, clock WAITING, indication UNKNOWN.
No HTTPS requests occur until Ethernet and time synchronization are ready.

## Door control environment

Build with `pio run -e control`; upload with
`pio run -e control -t upload --upload-port PORT`. Disconnect PoE and use USB
alone for the upload. The default environment remains the offline bench test.
The control build reuses the verified HTTPS state reader and adds a GPIO33
active-low, 40 ms debounced switch handler. A stable release is required after
boot. Holding the switch never repeats. A press is accepted only with fresh
authenticated state and no operation or safety stop in progress.

Each accepted press calls the scoped toggle endpoint with `duration_min: 180`.
The server chooses the action from the current live lock state: locked becomes
unlocked for three hours, unlocked becomes locked immediately. A concurrent
action in the web app can change the state between the displayed poll and the
press; the server's live state wins. The server owns the durable relock deadline,
not the board. Verify that deadline in the app during commissioning.

Busy, unknown, stale, or fault conditions blink blue and ignore presses; ignored
presses are not queued. An accepted press that cannot begin within ten seconds
is discarded without sending. Red/green always come from a subsequent state
read, never an optimistic local toggle.

Before sending, a UUID is saved and read back in ESP32 Preferences/NVS. A failed
write prevents the request. The response timeout is 35 seconds, longer than
nginx's 30-second upstream timeout. At most two retries use the **same UUID and
body**, with two seconds between attempts; no retry begins at or after 90
seconds from the operation start. Only the exact 409 error `request is still
being reconciled` is retryable; other 4xx responses stop retries. There is no
automatic replay after reboot.
A matching, validated HTTP200 response is required before clearing the journal.
An uncertain response or failed journal removal latches a safety stop across
reboots. Status reads continue, but the lamp remains blinking blue and presses
are refused. USB `s` reports the safety stop; logs never print credentials.

V3 adds automatic network recovery while stopped: every ten seconds when
Ethernet/time are ready, it makes a verified HTTPS GET to the existing state
route with its saved `request_id`. Only a bounded, valid response for the exact
door/request with status `completed` or `operator_resolved` can clear the
journal. It never retries a POST during recovery, including after reboot.
It separately polls fresh door state afterward; historical results never drive
the indicator. Input is re-armed only after a stable release. Pending, unknown,
unauthorized, malformed, or unavailable responses leave the stop intact and
continue read-only recovery checks. Confirmed record retention on the server is
required; automatic age-based pruning is disabled. A remote operator can resolve
an uncertain record after investigation; network recovery then clears the stop
without USB. Corrupt storage/firmware is not repairable by this mechanism.

### Uncertain-result recovery

Do not repeatedly reboot, erase flash/NVS, or generate a fresh request ID to
"retry" an uncertain operation. Save the logged request ID, check the backend
request record, actual door state, and timed-unlock deadline, and establish that
no operation remains in flight. The current backend does not automatically
resolve pending request records; records expire after 24 hours, so long-delayed
retries could execute again on older backends. Current backend retention avoids
that expiry. V3 automatic recovery is limited to recorded terminal outcomes;
there is no single-key override. As a fallback, after independently confirming
the specific request completed or was explicitly operator-resolved on the
server, disconnect Ethernet/PoE, connect USB alone, and send a newline-terminated
`recover-completed UUID` at 115200 baud, replacing UUID with that exact request
ID. Recovery refuses a mismatched ID, active operation, queued press, or online
network. It removes only the matching pending journal entry, clears cached
indication, and requires a new stable button release. It never calls the server
or modifies the door/deadline. Verify the success message and `safety_stop=NO`,
including after reboot. Do not use recovery for an unresolved server request.
Status-only firmware is available for diagnosis and does not clear this journal.

### Control tests

From this directory after installing the control dependency:

```bash
c++ -std=c++17 -Wall -Wextra -Werror -I .pio/libdeps/control/ArduinoJson/src tests/control_test.cpp -o /tmp/door-control-test
/tmp/door-control-test
c++ -std=c++17 -Wall -Wextra -Werror -I tests/control_fakes -I tests -I .pio/libdeps/control/ArduinoJson/src tests/control_runtime_test.cpp -o /tmp/door-control-runtime-test
/tmp/door-control-runtime-test
```

Tests use fake networking and storage; they never contact a real controller.
They cover debounce, startup-held input, hold suppression, clock rollover,
response identity/schema, duplicate-safe retries, journal failures, reboot with
a pending request, unavailable network, expired presses, and busy input.
Live physical toggle and three-hour deadline verification are separate,
user-triggered commissioning steps; software tests do not establish them.

Control v2 regression coverage includes a seven-second successful response,
timeout/pending/success with an identical request body, exhausted pending
retries, permanent conflicts, the 90-second retry-start window, and exact-ID
offline recovery (including mismatches, busy state, and storage errors).

Control verification, 2026-10-02: control and status builds passed; control
policy/runtime tests and existing bench/status tests passed; all 17 backend
unit tests passed using fake controllers. Control uploaded at 115200 baud with
flash hashes verified. USB-only boot confirmed `DOOR BUTTON CONTROL v1`,
`busy=NO`, `safety_stop=NO`, Ethernet initialization OK, link DOWN, clock WAITING.
No live toggle request was sent during development or upload. Physical toggle
and deadline checks remain pending.

First live test, 2026-10-02: the user-triggered unlock succeeded and the server
saved the 180-minute deadline. V1 timed out after five seconds; its duplicate
received pending/409 just before the original response completed at roughly
seven seconds, leaving the button's safety stop latched. V2 fixes the response
timeout and bounded pending-response handling described above. Both builds
and host tests passed; the upload hashes verified. After rechecking completed
server request `f0a6829e-38b5-4c48-bba6-61cb8be064c7`, only its matching device
journal entry was cleared via offline USB. A subsequent USB restart confirmed
v2 and `safety_stop=NO`. No additional door command or deadline change was made.
V2's live physical toggle still requires user verification.

Subsequent v2 testing confirmed both toggle directions, but a later lock
received stale `unlock` confirmation and latched the safety stop. Server-only
repair deployed 2026-10-03 00:04 UTC: extended button confirmation, persisted
direction, recent read-only retry reconciliation, pending-record retention,
and saving successful results before audit enrichment. All 29 offline backend
tests passed; service health and deployed hashes verified. Backup:
`/opt/unifi-access/button-reconcile-backup-io8zmq47`.
Legacy request `c0ef1ca8-f3c5-4a25-a603-119d897c2859` was explicitly resolved as
`operator_reconciled_locked`, based on the later web lock and no active timer;
this does not assert the original command succeeded. No command was replayed.
No firmware was changed. The device still needs offline USB recovery of this
exact ID, followed by user-operated live tests; enclosure USB access is pending.

V3 network recovery prepared 2026-10-03: control build and host recovery tests
passed; 33 backend tests passed. Matching read-only server endpoint deployed and
verified with the scoped device token. Service active; deployed app hash matches
the tested source. Backup: `/opt/unifi-access/network-recovery-backup-e1tuhmfg`.
No proxy update was necessary. Firmware upload awaits USB connection; preserve
the existing local journal so the first PoE boot can verify network recovery of
the already operator-resolved request. No live door command was sent.

V3 upload completed subsequently over USB at 115200 baud with flash hashes
verified. Startup reported `DOOR BUTTON CONTROL v3 -- NETWORK RECOVERY`,
Ethernet initialization OK, link DOWN, and `safety_stop=YES`. The existing
request journal was deliberately preserved; no USB recovery command was sent.
Next commissioning step: disconnect USB, reconnect PoE, and verify that the
read-only network lookup clears the stop and fresh state drives the indicator
without any button press or toggle request.

User subsequently confirmed v3 network recovery (red without a press) and both
toggle directions. Intent-preserving server recovery deployed 2026-10-03 at
10:34 Central: 47 offline tests passed using production Python; deployed hashes
and service health verified. Existing unlock timer was preserved byte-for-byte,
including its 12:33:21 Central deadline. Backup:
`/opt/unifi-access/intent-recovery-backup-bng8uhqx`.
No firmware, USB, proxy, or cron change; no live fault injection or test door
commands. The server now reconciles new pending requests in the background,
preserving deadlines and respecting newer tracked actions. See the door-service
README for compatibility boundaries and cases that still need operator review.
