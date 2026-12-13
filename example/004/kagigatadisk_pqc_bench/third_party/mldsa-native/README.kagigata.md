# mldsa-native (vendored)

- Upstream: https://github.com/pq-code-package/mldsa-native
- Version: tag `v2.1.0`, commit `c9999d77599a9f0f0281ad745ad59a83f177b22c`
- License: Apache-2.0 OR ISC OR MIT (see `LICENSE`)

Only the portable C library is kept: `mldsa/mldsa_native.{c,h}`,
`mldsa/mldsa_native_config.h` (upstream's reference configuration, not used
by the build), `mldsa/src/*.{c,h,inc}`, `mldsa/src/fips202/*.{c,h}` and the
backend API headers `mldsa/src/native/{api,meta}.h`,
`mldsa/src/fips202/native/{api,auto}.h`. The assembly backends (AArch64,
x86_64, RV32IM, Armv8.1-M MVE), tests, proofs and examples are left out:
none of them applies to the RP2350's Cortex-M33, and `mldsa_native.c` only
includes them for those architectures. No file was modified.

The firmware's configuration is `../../src/mldsa_config.h`, and
`../../src/mldsa_build.c` builds ML-DSA-44 and ML-DSA-65 from it.

To update: replace the files above with the same ones of a newer release,
then build and run `make -C test/host test` and `tools/kgfido.py selftest`.
