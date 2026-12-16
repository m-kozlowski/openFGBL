# OpenFGBL

OpenFGBL is a drop-in replacement for the stock bootloader (FGBL) on
ResMed Air11 devices. It boots stock or modified firmware and supports
the [native OTA update process](docs/boot_contract.md#native-ota) for
both `0005` and `0006` packages.

On factory-secured devices, you can back up the configuration (CONF)
and application (APPL) even when you cannot read out the original FGBL.
OpenFGBL lets you boot the device with just those two regions restored,
either unchanged or patched with Airbreak.

OpenFGBL adds a [service interface](docs/recovery.md) over CAN and
[Bluetooth Low Energy (BLE)](docs/recovery.md#connect-over-ble). Even
when APPL cannot start, you can
[diagnose a boot failure](docs/recovery.md#find-the-entry-reason),
install firmware, back up and restore internal flash and SPI NOR, read
and write RAM and RTC backup registers, and manage FGBL protection.

## Before you start

- **Interrupted FGBL write.** Keep the device powered while you
  [recover the interrupted write][interrupted]. If the device resets
  and FGBL can no longer start, recovery requires Serial Wire Debug (SWD).
- **RSA signatures.** With `REQUIRE_APCX_SIGNATURES` enabled, an invalid
  signature on either CONF or APPL prevents the application from starting.
  Airbreak patches invalidate the ResMed signatures. To recover, use CAN
  service or SWD to restore firmware that passes verification or install
  an OpenFGBL build with `REQUIRE_APCX_SIGNATURES` disabled.
- **Stock FGBL 1.1.0.** Do not restore this version while MCU `SECURITY`
  is enabled. It starts APPL directly without calling
  [`RSS_exitSecureArea`][rss]. With an active secure area, you can lose
  SWD access even if APPL starts. Remove
  [flash protection](docs/recovery.md#flash-protection) first.

## Build

Run `make` with Git, GNU Make, Arm GNU Toolchain (arm-none-eabi GCC and
binutils) and Python 3. Builds with public keys require the Python
`cryptography` package. Make checks out the pinned revision of the
[service core](third_party/README.md).

To use a separate checkout for the service and LZ4, run
`make FGBL_SERVICE_CORE=~/src/fgbl-service-core`.

Use `build/openfgbl-image.bin` for installation. It contains the complete
128 KiB [FGBL sector](docs/boot_contract.md#image-layout).

## Identify the running build

In service mode, run [`service info`][info] and read the `FGBL` line.
On an [Airbreak-patched APPL][airbreak] with `patch-airbreak-info`, query
`OpenFgblVersion` for the version and `OpenFgblPolicy` for the
[build policy](docs/boot_contract.md#openfgbl-manifest).

APPL reports a [compatibility identifier][boot-info] in
`BootloaderIdentifier`. That value alone cannot identify OpenFGBL.

## Security

[Flash protection](docs/recovery.md#flash-protection) restricts access
to the first 128 KiB of internal flash. The build settings below control
which signatures OpenFGBL requires and which OTA formats can replace
the bootloader.

By default, OpenFGBL accepts unsigned firmware. Adding a public key
alone leaves signature verification off. The
[integrity checks](docs/boot_contract.md#integrity-and-installation)
depend on the OTA format and target.

## Build configuration

Copy [config.example](config.example) to `config.local` for persistent
settings. To load another file instead, pass
`OPENFGBL_CONFIG=../openfgbl.config` to `make` or `make config`. An explicit
path must point to an existing file.

Each setting takes its value from the first available source in this order.

1. Assignment on the `make` command line
2. Environment variable
3. Selected configuration file
4. Built-in default

Run `make config` to see the effective settings, ordered public key paths,
fingerprints and boot-info `_SKF`. Use the same overrides with `make` to
build the image. Each switch accepts `0` or `1` and defaults to `0`.

| Setting | Effect when set to 1 |
|---------|----------------------|
| `REQUIRE_OTA0006_SIGNATURE` | Require a signature on every OTA `0006` container. |
| `REQUIRE_APCX_SIGNATURES` | Require signatures on both CONF and APPL at boot, during OTA and before enabling flash protection. |
| `DISALLOW_OTA0005_FGBL` | Reject OTA `0005` updates of FGBL and the full flash image (FGCB). |
| `DISALLOW_OTA0006_FGBL` | Reject OTA `0006` updates of FGBL and FGCB. |

Configure at least one [public key](#public-keys) to enable either
signature check. Each signature can use either configured key
independently.

To allow only signed `0006` containers to replace the bootloader, start
with the default configuration and run the following command.

```sh
make REQUIRE_OTA0006_SIGNATURE=1 DISALLOW_OTA0005_FGBL=1
```

Set both `DISALLOW` switches to block bootloader replacement over OTA.

## Public keys

`keys/resmed.pem` contains the ResMed public key used by stock FGBL 2.1.
By default, `make` includes it first so APPL sees the same
[boot-info fingerprint][boot-info] (`_SKF`) when staging OTA `0005`.

To add your own public key, save it as `keys/owner.pem`.
The default build includes it after the ResMed key. Use up to two
distinct RSA-4096 public keys with exponents that fit in three bytes.

Set `PUBLIC_KEYS` to replace the defaults with a space-separated list of
paths. The first key determines `_SKF`. An empty list selects no keys and
sets `_SKF` to zero.

```sh
PUBLIC_KEYS="keys/owner.pem keys/resmed.pem" make
PUBLIC_KEYS="" make
```

## Trusted BLE clients

By default, `make` includes the X25519 public keys in `keys/ble/*.pem`
in filename order. Each trusted client can use the full BLE service
without pressing Start/Stop, including after a reset.

[Generate a key pair](keys/ble/README.md) for each device and
[configure the client][ble-client] with the private key.

Set `BLE_TRUSTED_KEYS` to replace the defaults with a space-separated list
of PEM paths. An empty list builds without trusted clients.

```sh
make BLE_TRUSTED_KEYS=keys/ble/bedroom.pub.pem
make BLE_TRUSTED_KEYS=
```

## Technical references

- [Service and recovery](docs/recovery.md) for diagnosis and repair
- [Boot contract](docs/boot_contract.md) for APPL and host tools

## License

The [OpenFGBL License 1.0](LICENSE) covers the project code and
documentation. See sections 3 and 4 for distribution and paid installation.
[Third-party components](third_party/README.md) have separate licenses.

[interrupted]: docs/recovery.md#recover-an-interrupted-write
[rss]: https://www.st.com/resource/en/reference_manual/rm0433-stm32h742-stm32h743753-and-stm32h750-value-line-advanced-armbased-32bit-mcus-stmicroelectronics.pdf#page=250
[boot-info]: docs/boot_contract.md#boot-info
[info]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/tools/as11_flash.md#info--reset
[airbreak]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/as11/patch_airbreak_info.md#openfgbl-version-and-policy
[ble-client]: https://github.com/m-kozlowski/airbreak-plus/blob/master/docs/tools/as11_flash.md#openfgbl-over-ble
