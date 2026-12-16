# Trusted BLE clients

By default, OpenFGBL trusts every X25519 public key in this directory
(`*.pem`) for full BLE service access without pressing Start/Stop.

Run these commands in `keys/ble/` with a new filename for each device.
Keep the private key on the host.

```sh
openssl genpkey -algorithm X25519 -out ~/bedroom.pem
openssl pkey -in ~/bedroom.pem -pubout -out bedroom.pub.pem
```
