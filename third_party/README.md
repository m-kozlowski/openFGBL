# Third-party sources

The CMSIS subsets support offline STM32H753 builds with GCC. Trailing
whitespace is normalized.

- cmsis-device-h7 (STMicroelectronics v1.10.8, [source][cmsis-device-h7])
  provides `stm32h753xx.h` and `system_stm32h7xx.h`.
  See [cmsis-device-h7/LICENSE.md](cmsis-device-h7/LICENSE.md).
- CMSIS_5 (Arm 5.9.0, [source][cmsis-5]) provides Cortex-M7 core, cache,
  MPU and GCC support. See [CMSIS_5/LICENSE.txt](CMSIS_5/LICENSE.txt).

The [fgbl-service-core](https://github.com/m-kozlowski/fgbl-service-core)
submodule uses the [MIT license][core-license]. The bundled
[LZ4 1.10.0](https://github.com/lz4/lz4/tree/v1.10.0/lib) by Yann Collet
uses the [BSD 2-Clause license][lz4-license]. A local modification to the
safe decoder rejects zero match distances on all three decode paths.
Include both copyright notices and licenses when distributing binaries.

[BearSSL 7bea48e][bearssl] by Thomas Pornin provides the i31 RSA-PSS
verifier, MGF1 and SHA-256 for signature checks. BLE uses its m31 X25519,
ChaCha20, Poly1305, SHA-256, HMAC and HKDF implementations under the same
[MIT license](bearssl/LICENSE.txt). The subset includes the public headers
required by BearSSL's internal header. Trailing whitespace is normalized
and one comment is transliterated to ASCII.

[cmsis-device-h7]: https://github.com/STMicroelectronics/cmsis-device-h7/tree/277b283ad9ab79ea85ee42920e371b019d7defb0/Include
[cmsis-5]: https://github.com/ARM-software/CMSIS_5/tree/2b7495b8535bdcb306dac29b9ded4cfb679d7e5c/CMSIS/Core/Include
[core-license]: https://github.com/m-kozlowski/fgbl-service-core/blob/master/LICENSE
[lz4-license]: https://github.com/m-kozlowski/fgbl-service-core/blob/master/third_party/lz4/LICENSE
[bearssl]: https://www.bearssl.org/gitweb/?p=BearSSL;a=tree;h=7bea48e5e850ab4cafbe68d3765cdaba13a86d6f
