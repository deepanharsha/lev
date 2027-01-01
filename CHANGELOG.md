# Changelog

All notable changes are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versions follow
[Semantic Versioning](https://semver.org/) once 1.0 is released.

## [Unreleased]

### Added
- LEVP protocol v1 specification (draft) and Python reference codec with test vectors.
- Portable core: COBS codec, framing, session engine, control registry, state push engine.
- `Lev` facade; USB Serial, Wi-Fi access point, BLE (NimBLE and Bluedroid) and Classic Bluetooth SPP transports (the last three never tested on hardware).
- `levBindPin` / `levBindPwm` helpers, `LEV.h` umbrella header, three examples.
- Android `:protocol` and `:core` Kotlin modules (protocol client, demo board, session controller), tested with `make test-kotlin`; no app yet.
- Host tests with AddressSanitizer and UBSan, GitHub Actions CI.
- Documentation: getting started, controls cookbook, troubleshooting, contributing, security.

No release has been made. The API may still change.
