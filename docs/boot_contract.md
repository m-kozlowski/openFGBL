# OpenFGBL boot contract

This reference defines the interface between OpenFGBL, the Air11
application (APPL) and host tools. The APPL behavior described here
covers stock APPL 8.4.0 through 8.8.0 (vid03).

MUST, SHOULD and MAY indicate requirements, recommendations and options
for APPL or the host. See the [recovery guide](recovery.md) for device
operation.

## Contents

- [Image layout](#image-layout)
- [Identity and handoff](#identity-and-handoff)
  - [OpenFGBL manifest](#openfgbl-manifest)
  - [Boot-info](#boot-info)
  - [APPL handoff](#appl-handoff)
- [Backup registers](#backup-registers)
  - [Boot selection](#boot-selection)
- [Native OTA](#native-ota)
  - [Container layout](#container-layout)
  - [Integrity and installation](#integrity-and-installation)
  - [Installation results](#installation-results)
  - [Settings and interrupted resets](#settings-and-interrupted-resets)
- [Service protocol](#service-protocol)
  - [BLE transport](#ble-transport)
  - [Internal flash retries](#internal-flash-retries)
  - [Diagnostics](#diagnostics)
  - [Security info](#security-info)
- [FGBL protection](#fgbl-protection)
  - [Service command results](#service-command-results)

## Image layout

Firmware images use three contiguous regions of internal flash.

| Region | Flash address | Size in bytes |
|--------|---------------|--------------:|
| FGBL (bootloader) | `0x08000000` | `0x020000` |
| CONF (configuration) | `0x08020000` | `0x020000` |
| APPL (application) | `0x08040000` | `0x1c0000` |

APCX combines CONF and APPL in that order (`0x1e0000` bytes). FGCB
combines FGBL, CONF and APPL (`0x200000` bytes).

OpenFGBL, CONF and APPL each store a big-endian CRC16 in the last two
bytes of their region. The CRC covers all preceding bytes in the region,
including the signature when present. It uses polynomial `0x1021`, initial
value `0xffff`, no reflection and no final XOR. The OpenFGBL image has no
region signature.

When [`REQUIRE_APCX_SIGNATURES`](../README.md#build-configuration) is
enabled, OpenFGBL requires this trailer in both CONF and APPL. Offsets
are relative to the byte immediately past the end of each region.

| Offset | Size in bytes | Field |
|-------:|--------------:|-------|
| `-522` | 4 | Trailer marker, little-endian `1` |
| `-518` | 4 | Second trailer header word, any value |
| `-514` | 512 | RSA-PSS signature |
| `-2` | 2 | Big-endian CRC16 |

The signature covers all bytes from the start of the region through
the eight-byte trailer header.

Region and OTA signatures use RSA-4096 PSS with SHA-256, MGF1 with
SHA-256 and a 32-byte salt. Each signature can match either configured
public key independently.

## Identity and handoff

Use the manifest or CAN `INFO` to identify the OpenFGBL build. APPL
uses the compatibility identifier in boot-info for `BootloaderIdentifier`.
The CAN service version identifies the service implementation separately.

### OpenFGBL manifest

The 12-byte manifest starts at FGBL image offset `0x4024`. At startup
OpenFGBL copies it to ITCM at `0x0000fef0`. Entry into CAN service or
OTA clears the first word of the ITCM copy so that a replacement
bootloader cannot inherit a valid manifest across reset.

| Offset | Size in bytes | Field |
|-------:|--------------:|-------|
| `0x00` | 8 | ASCII `OpenFGBL` |
| `0x08` | 1 | Major version |
| `0x09` | 1 | Minor version |
| `0x0a` | 1 | Patch version |
| `0x0b` | 1 | [Build policy](../README.md#build-configuration) |

The policy byte uses the [OpenFGBL policy bits][security-info] from the
bootloader-specific `SECURITY_INFO` reply.

### Boot-info

The 256-byte boot-info record starts at ITCM address `0x0000ff00`.
OpenFGBL clears its magic at startup and writes the magic last when
publishing a valid record before handoff. Multibyte integers in this
record are little-endian.

| Offset | Size in bytes | Field |
|-------:|--------------:|-------|
| `0x00` | 4 | Magic `0xcafebead`. APPL reports `_SBA=Yes` when present. |
| `0x04` | 4 | Format `1` (FGBL 2.1 layout). |
| `0x08` | 1 | FGBL secure-area status, reported by APPL as `_SBE`. |
| `0x09` | 3 | Zero. |
| `0x0c` | 36 | Compatibility identifier `2.1.0.8046cc2bd`. |
| `0x30` | 32 | Primary public key digest, or all zeros if no key is configured. |
| `0x50` | 176 | Zero. |

The 36-byte identifier consists of a NUL-padded 24-byte ASCII string
followed by three 32-bit words (`46`, `1` and `0`). If the boot-info magic
is absent, APPL reads only the 36-byte identifier at `0x08004000`.
OpenFGBL stores `1.1.0.736edbdfd` there. In this case APPL reports
`_SBA=No`, `_SBE=Off` and `_SKF=0`.

The secure-area status is 1 only when MCU `SECURITY` is active, bank
swapping is off and the bank 1 secure area covers exactly FGBL. The
[CAN hardware flags](#security-info) report the presence of a secure
area without checking its exact bounds.

The digest uses the [service key encoding][security-info]. APPL reads
its first four bytes as the little-endian fingerprint `_SKF`. The first
configured key determines `_SKF` regardless of the signature policy or
the presence of a second key. RPC can return `_SKF` as a signed integer.
The host MUST compare fingerprints as unsigned 32-bit values.

When `_SBA=Yes`, APPL compares `_SKF` with the 32-bit word at offset
`0x10` in the `0005` descriptor (container offset `0x68`) during staging.

### APPL handoff

OpenFGBL reads the initial stack pointer and reset handler from the first
two words of APPL. On direct handoff it sets VTOR to the APPL base,
loads the stack pointer and branches to the reset handler with interrupts
disabled. With an active secure area, the ROM starts APPL from the same
vector table after closing secure access.

IWDG1 is running at handoff with a nominal timeout of 20 seconds. APPL
MUST refresh it during startup and normal operation.

If APPL uses the [manifest](#openfgbl-manifest) or
[boot-info](#boot-info), it MUST preserve the corresponding ITCM record
until it has read or copied the required fields.

## Backup registers

OpenFGBL and APPL exchange boot requests and results through the RTC
backup registers. Each comparison uses all 32 bits unless the table
says otherwise.

| Register | Value | Meaning |
|----------|-------|---------|
| `BKP0R` | 0 to 11 | Automatic starts since the last APPL handoff or boot limit. |
| `BKP1R` | `0x7231` | Installation success marker. The [APPL settings loader](#settings-and-interrupted-resets) tests the low 16 bits. |
| `BKP3R` | `0x1b183ca7` | Request one direct APPL boot. |
| `BKP3R` | `0xa1c01075` | Request FGBL protection. |
| `BKP3R` | `0x4f465349` | Continue protection setup after enabling MCU `SECURITY`. |
| `BKP3R` | `0x4f465356` | Verify protection after the ROM reset. |
| `BKP3R` | `0x91c1d9aa` | Boot request consumed. |
| `BKP4R` | `0x7016` | Installed CONF or APPL failed its boot CRC check. |
| `BKP4R` | `0x7101` | The [OTA installer][integrity] rejected the required `0006` container signature. |
| `BKP4R` | `0x7102` | Required CONF or APPL signature failed at boot or during OTA validation. |
| `BKP5R` | `0x78043955` | Staged update pending. |
| `BKP5R` | `0x78041234` | Update request cleared. |
| `BKP16R` | `0x71380289` | APPL requests settings reset after installation. |
| `BKP16R` | `0x34524322` | APPL requests settings retention. |

The host MUST NOT infer installation success or failure from `BKP4R`
alone. A successful boot check leaves the previous value intact.
The APPL supervisor clears `0x7101` after notification and retains
`0x7016` and `0x7102`.

### Boot selection

OpenFGBL checks the watchdog before processing boot requests. If IWDG1
is set to software start, OpenFGBL attempts to enable hardware start.
It resets after verifying the change or enters CAN service with
reason 8 on failure.

[Manual CAN service entry](recovery.md#enter-can-service) preserves the
counter and requests. Automatic startup proceeds in this order.

1. If `BKP0R` is at least 11, OpenFGBL clears it and enters CAN service.
   Otherwise it starts the boot clocks. A clock failure here leaves the
   counter and requests intact.
2. OpenFGBL increments `BKP0R`, including on planned restarts. It reads
   `BKP3R` and immediately writes the consumed value even for an unknown
   request.
3. The previous value of `BKP3R` selects the path below.

| Request | Action |
|---------|--------|
| Direct APPL boot | Start APPL if CONF and APPL pass validation. Skip the FGBL and supply checks for this boot. Leave any OTA request pending. |
| Start or continue protection setup | Check FGBL, CONF and APPL, then perform the [protection step](#fgbl-protection). Leave any update pending. |
| Verify protection | Check FGBL and the resulting protection state, then follow the normal supply and update checks. |
| Any other value | Check FGBL and the supply voltage, then read `BKP5R`. Install a pending update or validate CONF and APPL. |

The startup supply check runs after OpenFGBL consumes `BKP3R` and
before it reads `BKP5R`. If the first reading is low, OpenFGBL waits
for the supply to recover and resets. A later dip causes a reset at the
end of the check. If monitor setup or measurement fails, OpenFGBL enters
CAN service with reason 12. In each case the OTA request remains intact.

Every APPL handoff requires valid CONF and APPL CRCs and any required
signatures. A read failure takes precedence over a CRC or signature
error. A failed FGBL CRC or flash read enters CAN service without
writing `BKP4R`. An installed CONF or APPL CRC mismatch writes `0x7016`.
If both CRCs pass but a required signature fails, OpenFGBL writes
`0x7102`. The [entry reason](recovery.md#find-the-entry-reason)
distinguishes image validation errors from read failures.

After the handoff clock transition succeeds, OpenFGBL publishes boot-info
and clears `BKP0R` immediately before passing control to APPL. A reset
inside APPL starts a new series.

## Native OTA

APPL stages the update in `nor:2:\UPGRADE\Upgrade.abc` on the NOR
upgrade volume (`0xa80000..0xffffff`). For `0005`, APPL checks the
[compatibility fingerprints][fingerprints] for the selected target.
OpenFGBL checks region integrity independently of firmware versions.

For `0006`, a successful `CheckUpgradeFile` confirms the upload hash.
OpenFGBL validates the staged component data after reset and can still
reject the container.

When requesting installation, APPL writes the settings policy to `BKP16R`
before setting the pending request in `BKP5R`.

The first four file bytes give the little-endian length of the container
that follows. The length excludes the prefix. OpenFGBL validates the
file chain for the full allocation and uses only the declared container
bytes. Unmapped logical sectors read as zeros. See
[Installation results](#installation-results) for how a read failure
affects a pending request.

### Container layout

The table lists the fields OpenFGBL interprets during installation.
See the [OTA protocol][ota] for the application-side descriptor fields
and staging requirements.

Offsets start at the `OTA!` magic. The next four bytes contain ASCII
`0005` or `0006`. The 16-byte field at `0x48` contains the NUL-padded
ASCII component `PacificFG`. Numeric fields below are little-endian
32-bit integers. Both formats select one [image target](#image-layout).

| Field | `0005` offset | `0006` offset |
|-------|---------------|---------------|
| 512-byte RSA-PSS signature | Absent | `0x58` |
| Descriptor marker (1) | `0x58` | `0x258` |
| Four-byte ASCII target (FGBL, CONF, APPL, APCX or FGCB) | `0x5c` | `0x25c` |
| Combined length of segment table and data | `0x98` | `0x298` |
| CRC32 of segment table and data | `0x9c` | Absent |
| Segment count (1 to 255) | `0xa0` | `0x29c` |
| CRC32 of all preceding container bytes | `0xa4` | Absent |
| Segment table | `0xa8` | `0x2a0` |

Each eight-byte table entry contains the byte length followed by the
absolute flash address. Segment addresses can appear in any order.
Segment data follows the table in entry order. The installer reconstructs
and programs sectors in ascending address order.

OpenFGBL accepts only nonempty, disjoint segments entirely within the
target. It rejects a table and data length that does not match the rest
of the container. Gaps in the target represent `0xff` bytes, including
gaps within a flash word.

### Integrity and installation

Both formats allow all five targets by default. A
[build restriction](../README.md#build-configuration) on bootloader
replacement rejects both FGBL and FGCB for that format before the
segment table is read.

- **`0005`.** Both checksums use reflected IEEE CRC32 with initial value
  and final XOR `0xffffffff`. The header checksum covers `[0, 0xa4)`.
  The data checksum covers `[0xa8, end)` in file order.
- **`0006`.** With `REQUIRE_OTA0006_SIGNATURE` enabled, the signature
  covers `[0x258, end)`, including the 72-byte descriptor, the table and
  the data in file order. The installer clears `BKP4R` immediately before
  checking this signature and writes `0x7101` on failure.

For either format, OpenFGBL checks each incoming CONF and APPL against
the [region integrity rules](#image-layout) before erase. If the
container and region CRC checks pass but a required region signature
fails, OpenFGBL writes `BKP4R = 0x7102` and rejects the update.

The installer accepts a replacement FGBL without interpreting its
trailer. Only a verified `0006` container signature authenticates the
incoming bootloader. OpenFGBL compares the full FGBL read-back with the
reconstructed sector, including its trailer.

OpenFGBL checks that the target is writable and prepares the first
sector. It erases the entire target in ascending address order before
programming the first sector.

The installer allows one sector retry across the entire installation.
It repeats a failed erase on the same sector. For a programming or
immediate read-back failure, it erases the sector again and restarts
programming from the beginning of that sector.

After programming any target, OpenFGBL validates **both** installed
CONF and APPL, including regions outside the target.

### Installation results

The stage at which a read fails determines whether the OTA request
remains pending. Mounting ends when OpenFGBL has built the NOR sector
map and validated the FAT boot sector. File access starts with the
first read of the FAT and includes the directory and file chain.
After validation, OpenFGBL rereads the file to prepare sectors for
programming. A read failure at this stage leaves the request pending
even if the first erase has yet to start.

| Outcome | Result |
|---------|--------|
| Volume unavailable or mount fails | Keep the request pending. Check installed CONF and APPL. On success request one direct APPL boot in `BKP3R` and reset. On failure enter CAN service. |
| File open, initial read or container validation fails | Clear the request (`BKP5R = 0x78041234`) and reset. Leave `BKP1R` unchanged. |
| Low supply detected during OTA before the first erase | Reset with the request still pending. |
| Low supply detected after erasure starts | Pause at the next idle flash boundary until the supply stabilizes, then continue. |
| Supply measurement fails during OTA | Keep the request pending and enter CAN service with reason 12. |
| Target preparation, erase, programming or verification fails after any applicable retry | Keep the request pending and enter CAN service. |
| Installation verified | In order, write `BKP5R = 0x78041234`, `BKP4R = 0`, `BKP1R = 0x7231` and `BKP3R = 0x1b183ca7`. Then reset. |

A bootable loader retries a retained request from the beginning the
next time [boot selection](#boot-selection) reaches the pending update
check. A final verification failure leaves `BKP4R` at its current value.
Loss of the backup registers removes the request. An automatic boot
then follows the installed image checks.

### Settings and interrupted resets

APPL requests a settings reset when the low half of `BKP1R` is `0x7231`
and the full `BKP16R` is `0x71380289`. When the settings loader reports
success, APPL clears `BKP1R` and then `BKP16R`. This includes successful
initialization with defaults after a read error, an empty file or a bad
file CRC. If initialization fails, APPL leaves both registers intact.

An interruption can cause an unexpected settings reset or prevent a
requested one.

- An APPL boot while the volume is unavailable can clear the settings
  policy before a later retry installs the update.
- A reset before the first clear can preserve both values. A stale
  success value combined with a new reset policy can satisfy the reset
  condition even when the new update was rejected.
- A reset after clearing `BKP5R` but before writing `BKP1R` can leave an
  installed update without a new success value.

APPL owns the fault state in `BKP7R` and `BKP8R`. Its separate bulk reset
path clears backup SRAM and `BKP0R` through `BKP30R`, including pending
requests, then records completion in `BKP6R`.

## Service protocol

OpenFGBL implements the [shared service protocol][protocol]. The `INFO`
build ID is `OpenFGBL X.Y.Z`. The build ID and policy describe the
running image until reset, even during replacement of FGBL.

### BLE transport

BLE carries the same [service packets][protocol] as CAN. The host MUST
connect to the `OpenFGBL-` advertisement for the intended device and
subscribe to notifications. The suffix is eight uppercase hex digits.

| Host operation | Characteristic UUID |
|----------------|---------------------|
| Write | `a6220002-35f1-4b20-afae-cb089d2044aa` |
| Subscribe | `a6220003-35f1-4b20-afae-cb089d2044aa` |

Each connection starts a [Noise XN](https://noiseprotocol.org/noise.html)
handshake. The host MUST initiate `Noise_XN_25519_ChaChaPoly_SHA256` with
the ASCII prologue `OpenFGBL BLE v1` without a terminator. OpenFGBL
authenticates the host's X25519 key. The device has no static Noise key.

Each handshake or transport message has a two-byte little-endian prefix.
It counts the bytes following the prefix, including any authentication
tags. Each GATT write or notification carries consecutive bytes of one
framed message. The fragment limit is the smaller of 244 bytes and the
ATT MTU minus three. The host SHOULD fill each write to that limit.

| Sender | Message bytes after prefix | Noise handshake payload |
|--------|---------------------------:|-------------------------|
| Host | 32 | Empty |
| OpenFGBL | 48 | Empty |
| Host | 65 | One byte, `0x00` for one connection or `0x01` to reuse local approval |

The host MUST complete the handshake within 30 seconds of connection.
A one-time client MUST generate a fresh static key for each connection.
For `0x01`, the host MUST use the same static key to claim a
[previous approval](recovery.md#connect-over-ble).

All subsequent messages use Noise transport encryption with a 16-byte
tag per message. OpenFGBL sends a single plaintext byte inside each
approval message. `0x00` requests a button press within 30 seconds.
`0x01` grants access and can arrive immediately. The host MUST wait for
`0x01` before sending service requests. The approved connection owns
the service until it closes or loses its subscription.

Each request or reply occupies one Noise message. The host MUST wait
for the full reply before sending another request. A failed authentication
tag or a gap of two seconds in a partial request ends the connection.

After validating a successful `RESET` or `ENABLE_SECURITY` reply, the
host MUST send an encrypted receipt within two seconds. Its four-byte
plaintext contains `0x06`, the command byte and the reply sequence in
little-endian order. OpenFGBL performs the deferred action only after
a matching receipt.

### Internal flash retries

For `FGCB`, the service retries a failed erase, program or readback once
per request while the sector is writable and the supply is stable. A
`WRITE` or `WRITE_LZ4` that crosses a sector boundary shares this retry
between both fragments. The service refuses to overwrite nonblank data.

The host SHOULD allow time for two sector erases on `ERASE`. A write can
include an erase and reconstruction of the entire 128 KiB sector,
including data from earlier requests.

### Diagnostics

Use the [`DIAGNOSTICS` layout][diagnostics] to read the
[entry reason](recovery.md#find-the-entry-reason) and failure records.
A nonzero address identifies the start of the affected block or sector
in internal flash. During OTA reconstruction it identifies the destination
sector even when the read from NOR failed. A region CRC or signature
failure identifies the region and leaves the address at zero. A write
refusal covering the entire target leaves both fields at zero.

After a [mount failure](#installation-results), the failure record
identifies the installed image check that led to CAN service.

| Operation | Meaning |
|----------:|---------|
| 1 | Check the installed image during boot |
| 2 | Prepare the OTA target or reconstruct a sector |
| 3 | Erase a flash sector |
| 4 | Program flash |
| 5 | Verify the installed image after OTA |
| 6 | Monitor the supply |
| 7 | Set up the boot clocks |
| 8 | Switch clocks for APPL handoff |
| 9 | Set up hardware watchdog start |
| 10 | Configure or verify flash protection |

| Error | Meaning |
|------:|---------|
| 1 | Region CRC16 mismatch |
| 2 | Required region signature invalid |
| 3 | Storage read failed |
| 4 | Target or sector not writable |
| 5 | Erase or erase verification failed |
| 6 | Flash write failed |
| 7 | Read-back mismatch |
| 8 | Timeout |
| 9 | Setup failed |
| 10 | Reconstructed sector differs from the validated sector |

The 64-byte scan replies include the reset flags captured at service
entry and the boot counter. OpenFGBL reads `BKP0R` when the scan starts,
except for entry reason 11. In that case it reports the value saved
before clearing the counter. The [service protocol][diagnostics] uses
`0xffffffff` for an unavailable counter, so the host cannot distinguish
that case from a saved count of `0xffffffff`.

Installed image checks follow the [flash access rules](#security-info).
The FGBL check applies the OpenFGBL CRC16 rule to the image in flash.
If access to a region is denied, its CRC result stays `Not checked`.
A failed read reports `Read error`. A required signature stays
`Not checked` unless the region passes CRC16.

OpenFGBL inspects the staged file even when no installation is pending.
The basic scan checks the header and segment table, including the header
CRC32 for `0005`. A malformed container can still have a recognizable
format and target. The [remaining work field][diagnostics] tells the
host when it can stop after the basic checks.

A full scan reads the entire payload. For `0005` it checks the CRC32 over
the segment table and payload. For `0006` it verifies the signature if
required by the build policy. Otherwise it reports `Not required` after
reading the payload. A successful container check cannot guarantee
installation. The installer also checks the reconstructed regions,
target policy and writability.

### Security info

Use the [`SECURITY_INFO` layouts][security-info] to decode the common
and bootloader-specific replies.

- Both hardware flags are `0xff` while flash option programming is busy.
  A nonempty bank 1 secure area with MCU `SECURITY` active sets the second
  flag even when its bounds do not match FGBL exactly. Use the
  [boot-info status](#boot-info) for exact coverage at handoff.
- The common reply reports a zero FGBL signature requirement. Its OTA
  replacement permissions are the inverse of the corresponding
  `DISALLOW` switches.
- The bootloader-specific reply carries the
  [manifest policy byte](#openfgbl-manifest).

The bootloader refuses reads overlapping secure flash. While MCU `SECURITY`
is active, it also refuses internal flash reads during option programming
or bank swapping. Replacing FGBL through the service or OTA requires
MCU `SECURITY` to be clear.

## FGBL protection

APPL and the service can both request protection of the FGBL sector.
APPL accepts the `EnableSecurity` RPC when `_SBA=Yes` and writes the
protection request to [`BKP3R`](#backup-registers) for the next reset.

| ID | Command | Meaning of success |
|----|---------|--------------------|
| `0x0d` | `ENABLE_SECURITY` | Installed images passed validation. OpenFGBL queues protection in `BKP3R` after CAN transmission or the BLE host receipt confirms delivery. |
| `0x0e` | `DISABLE_SECURITY` | OpenFGBL verified that protection is off before replying. |

The host MUST send an empty payload with either command. Success replies
have empty payloads. The host requests a reset separately.

The controller can confirm transmission of a successful reply even if
the host times out. An `ENABLE_SECURITY` request can therefore be pending
after a timeout. See [Flash protection](recovery.md#flash-protection)
for how to check the device state after a lost reply.

Enabling protection requires valid installed CRCs and any configured
CONF and APPL signatures. Setup can span multiple resets. The continuation
and verification requests in `BKP3R` take effect before pending OTA. If
the requested protection is already active, setup succeeds without another
option change.

`DISABLE_SECURITY` requires a valid FGBL CRC. It cancels pending
protection steps in `BKP3R` before changing the options. An interrupted
change can leave an empty area with MCU `SECURITY` still active. A
repeated request resumes at the remaining step. If protection is
already off, a valid request succeeds without programming options.

### Service command results

OpenFGBL defines `SecurityConflict` (`0x0e`) for an incompatible flash
option state. Both commands require an empty bank 2 secure area. The
bank 1 secure area must be empty or cover exactly FGBL with MCU
`SECURITY` and `DMES1` set. Other results use the [shared statuses][status].

The table groups failure conditions by status. Row order does not
specify validation order.

| Status | `ENABLE_SECURITY` | `DISABLE_SECURITY` |
|--------|-------------------|--------------------|
| `BadLength` | Nonempty payload. | Nonempty payload. |
| `WriteFailure` | Writes unavailable for this session. | Writes unavailable or cancellation of a pending protection step failed. |
| `SecurityConflict` | Incompatible option state for setup. | Incompatible option state for removal. |
| `ReadFailure` | Installed image read failed. | Bootloader read failed. |
| `VerifyFailure` | A [flash sector is marked][marks], a CRC failed or a required signature failed. | FGBL CRC or protection change failed verification. |

[integrity]: #integrity-and-installation
[ota]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/as11/ota_protocol.md
[fingerprints]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/as11/ota_protocol.md#0005-compatibility-fingerprints
[protocol]: https://github.com/m-kozlowski/fgbl-service-core/blob/master/docs/protocol.md
[marks]: https://github.com/m-kozlowski/fgbl-service-core/blob/master/docs/protocol.md#write-0x05
[diagnostics]: https://github.com/m-kozlowski/fgbl-service-core/blob/master/docs/protocol.md#diagnostics-0x0a
[security-info]: https://github.com/m-kozlowski/fgbl-service-core/blob/master/docs/protocol.md#security_info-0x09
[status]: https://github.com/m-kozlowski/fgbl-service-core/blob/master/docs/protocol.md#status-values
