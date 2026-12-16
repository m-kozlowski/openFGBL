# Service and recovery

Use CAN or BLE to inspect a device that cannot start APPL or to repair
an interrupted update. Before connecting, read the
[warnings in the README](../README.md#before-you-start).

## Contents

- [Enter CAN service](#enter-can-service)
- [Connect over BLE](#connect-over-ble)
- [Read the indicators](#read-the-indicators)
- [Find the entry reason](#find-the-entry-reason)
- [Recover an interrupted write](#recover-an-interrupted-write)
  - [Pending OTA updates](#pending-ota-updates)
- [Flash protection](#flash-protection)
- [Return to APPL](#return-to-appl)
- [When CAN service cannot start](#when-can-service-cannot-start)

## Enter CAN service

If an FGBL write failed and the device has not restarted, keep it powered
and [recover the interrupted write](#recover-an-interrupted-write)
before any reset.

If APPL is running, use [`as11_flash.py`][tools] to run
[`service enter`][enter] and restart the device in CAN service. If CAN
service is already running, the command connects to the existing session.

OpenFGBL can enter CAN service automatically after a startup or
installation failure. If APPL cannot start, first check for a running
session with [`service info`][info]. If it responds,
[check the entry reason](#find-the-entry-reason) before resetting.
If CAN does not respond, [read the indicators](#read-the-indicators).

If no session is running, enter CAN service manually.

1. Hold Start/Stop during reset or power-on. Alternatively, send the
   [CAN entry burst][enter] during the same window.
2. Release the button or stop the burst when Start/Stop begins
   alternating between white and green.
3. Run [`service info`][info] to confirm the connection. The indicator
   starts before the CAN controller is ready.

Manual entry takes precedence over pending boot and update requests.

Before writing, run [`service diagnostics`][diagnostics]. If
`Write readiness` shows `Flash timing unconfirmed` or
`Voltage scaling unconfirmed`, the session permits only reads, status
queries and reset.

## Connect over BLE

OpenFGBL advertises as `OpenFGBL-XXXXXXXX` while in service mode. To
connect without a CAN adapter, hold Start/Stop during power-on and
release it when the indicator starts alternating white and green.

1. Find the advertised name with a BLE scanner. Use the full name in
   place of the example below. You can also use the device address or
   an existing Air11 alias.
2. Run `as11_flash.py -d ble:OpenFGBL-1234ABCD service diagnostics`.
3. If the client asks for confirmation, press and release Start/Stop
   within 30 seconds. This grants the connected client full service access.

By default, the tool uses a new key for each connection. To reuse an
approval, [configure a client key][ble-client] for the device. OpenFGBL
remembers the last such key you approved until reset. Approving a
different persistent key replaces it. One-time connections and
[clients trusted at build time](../README.md#trusted-ble-clients) leave
that approval in place.

CAN resumes when the BLE client disconnects. If the device is in
service mode but the radio is unavailable, connect over CAN.

## Read the indicators

| Start/Stop | LCD backlight | What it means |
|------------|---------------|---------------|
| Dark for one second, then alternating white and green every second | Off | CAN service, including after a failed OTA preparation, erase or write. Confirm with [`service info`][info]. |
| Same one-second pattern | On | OTA validation, erase or programming is in progress. Keep power connected. |
| Steady white or green | On | OpenFGBL is checking the installed image. Wait for the result. |
| Alternating every 250 ms, `service info` responds | On or off | The installed image check failed during OTA. Read [`Entry` and `Failure`](#find-the-entry-reason) in the reply. |
| Alternating every 250 ms with no CAN response | On or off | See [When CAN service cannot start](#when-can-service-cannot-start). |

APPL supplies the screen contents during OTA. A backlit screen can be
blank if APPL did not prepare a message.

## Find the entry reason

Run [`service info`][info] before resetting the device. `Entry` tells you
why this session started. A new manual session reports `5 (Manual)`,
even if an earlier boot failed. Reconnecting to a running session
preserves its original reason.

`Failure` identifies the operation that caused OpenFGBL to enter CAN
service. During OTA, `Retry` identifies the earlier failure that triggered
a retry. Its `Result` can be `Successful` even if installation later
failed on another sector.

| Reason | Cause |
|-------:|-------|
| 3 | The installed bootloader, CONF or APPL failed its CRC check, or a required CONF or APPL signature failed. |
| 5 | Start/Stop or CAN activity requested manual entry. |
| 7 | A flash read failed while checking the installed image. |
| 8 | OpenFGBL could not enable and verify hardware watchdog start. |
| 9 | OTA target preparation, erase, programming, read-back or final verification failed. The [update remains pending](#pending-ota-updates). |
| 10 | Flash protection setup or verification failed. |
| 11 | OpenFGBL counted 11 automatic starts without reaching APPL and cleared the counter. Planned restarts count towards this limit. |
| 12 | The supply monitor could not start or complete a measurement during boot or OTA. A low reading can instead delay an update or restart the device. |
| 13 | OpenFGBL could not establish the boot clocks or switch clocks for APPL handoff. |

Run [`service diagnostics`][diagnostics] to check the installed firmware,
supply, clocks and write readiness. The report also identifies the staged
update and shows [whether installation is pending](#pending-ota-updates).

Repeat the scan after a repair. The checks describe the device at the
time of the scan, so they can differ from the failure at entry.

## Recover an interrupted write

**If an FGBL write fails, do not reset or power off the device.**
The service runs from RAM and can still accept a new image even if
the bootloader sector has been erased. If the device resets before
FGBL is restored, recovery may require SWD.

If the device has already restarted and OpenFGBL can still start, use
[manual entry](#enter-can-service) to regain access before automatic
installation.

1. Run [`service diagnostics`][diagnostics]. The `FGBL` line at the top
   identifies the bootloader running from RAM, even if its sector in
   flash is blank. Check `Installed firmware` and `Failed flash sectors`.
   The latter lists [sectors marked][marks] after failed operations.
   The service blocks all internal flash programming until every marked
   sector has been successfully erased.
   After an interrupted OTA installation, check the whole target.
   OpenFGBL erases it before programming the first sector.
2. For FGBL, see the [access rules](boot_contract.md#security-info). Use
   [`service read-flash`][read] to save the affected regions and compare
   them with the intended image.
3. [`service write-flash`][write] erases and programs one sector at a
   time. If one sector is marked, restore it first. If several are marked,
   use a client that can erase all of them before programming. Specify the
   region or range explicitly. For OpenFGBL, select `FGBL` and use the
   complete 128 KiB [installation image](../README.md#build).
4. Run `service diagnostics` again. If you replaced FGBL, compare the
   read-back with the intended image. The running OpenFGBL applies its
   own [CRC16 rule][checks] to the new image. For a different trailer
   format, such as stock FGBL 2.1, the check can report `Invalid` even
   after a correct write.
5. If the update affected CONF or APPL, compare both regions with the
   corresponding parts of the intended firmware image. Each can pass its
   own checks even when they come from different builds.

### Pending OTA updates

Check `OTA pending` in [`service diagnostics`][diagnostics] before
resetting the device. If it reads `No`, OpenFGBL skips installation
even when `Upgrade file` reads `Present`.

If `OTA pending` reads `Yes`, OpenFGBL [retries installation][pending]
from the beginning the next time it checks for updates during boot.
This can overwrite a repair made through CAN service.

- **Retry the update.** Confirm that `Staged target` is the region you
  intend to replace and that you have resolved the cause of the failure.
  Run `service diagnostics --full` to check the [staged container][checks].
  If the container is readable and the required checks pass, leave the
  request pending to retry.
- **Keep the repaired firmware.** Clear the request with
  [`service write-rtc-bkp BKP5R 0x78041234`][rtc]. Clearing the request
  leaves the staged file in place.

## Flash protection

Check for a [pending OTA update](#pending-ota-updates) before confirming
a [protection change][protection]. After either command succeeds,
`as11_flash.py` requests a reset.

- **Enable protection.** `service enable-security` queues the change for
  the next reset. Allow the device to complete its restarts. After APPL
  starts, run [`as11_config.py -d DEVICE get _SBE`][get]. `On` confirms
  that the secure area covers exactly the FGBL sector.
- **Remove protection.** `service disable-security` reports success after
  OpenFGBL verifies that protection is off. An incompatible option layout
  can require recovery through SWD and a flash erase.

If the reply is lost and the service is still running, check the current
protection and any outstanding request before repeating the command.

- [`service security-info`][info] shows the current hardware flags.
- [`service read-rtc-bkp BKP3R`][rtc] shows any pending request to
  [start, continue or verify protection](boot_contract.md#backup-registers).
  A consumed request does not confirm success. Verification can still
  be pending when protection is already active.

## Return to APPL

Check for a [pending OTA update](#pending-ota-updates) before restarting.
Release Start/Stop and stop any CAN entry burst. Run
[`service reset`][info]. OpenFGBL processes outstanding boot requests
and validates CONF and APPL before starting the application. If CAN
service starts again, check the [entry reason](#find-the-entry-reason).

## When CAN service cannot start

On a device with an active secure area, OpenFGBL can start a rescue image
when CAN service cannot start.

The rescue image waits for an SWD debugger with flash protection still
active. Once the rescue image starts, OpenFGBL makes no further attempts
to initialize CAN until reset.

FGBL contains the rescue image. If damage prevents FGBL from starting,
the rescue image cannot run.

[pending]: boot_contract.md#installation-results
[checks]: boot_contract.md#diagnostics
[marks]: https://github.com/m-kozlowski/fgbl-service-core/blob/master/docs/protocol.md#write-0x05
[protection]: boot_contract.md#fgbl-protection
[enter]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/tools/as11_flash.md#enter
[tools]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/tools/as11_flash.md#fgbl-service
[info]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/tools/as11_flash.md#info--reset
[diagnostics]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/tools/as11_flash.md#diagnostics
[read]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/tools/as11_flash.md#read-storage
[write]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/tools/as11_flash.md#write-storage
[rtc]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/tools/as11_flash.md#rtc-backup-registers
[get]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/tools/as11_config.md#get
[ble-client]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/tools/as11_flash.md#openfgbl-over-ble
