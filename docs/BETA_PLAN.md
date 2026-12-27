# Beta release plan (to do)

Requested by the project owner: once the firmware and the Android app are both
built, draft a **beta release** that ships them together. Nothing here is done
yet; this page records what "ready for beta" should mean so the work can be
checked off.

## What the beta is

* **Firmware library `0.1.0-beta.1`** (Arduino Library Manager / PlatformIO / GitHub release).
* **Android app `0.1.0-beta.1`** (Play **internal testing** track first, plus a signed APK on GitHub Releases).
* A **compatibility line** in both release notes: app beta 1 speaks LEVP v1 and works with library beta 1 and later 0.1.x.

## Entry criteria (all must be true before tagging)

Firmware:
- [ ] Each of `01_Blink`, `02_WifiRover`, `03_AllControls` compiled and run on a real **ESP32** and a real **ESP8266** (USB Serial and Wi-Fi at least).
- [ ] BLE verified on a real ESP32 with **both** NimBLE and Bluedroid, or the unverified backend removed from the beta.
- [ ] SPP verified on a real ESP32, or marked experimental in the docs.
- [ ] Measured flash and RAM on real boards recorded in `docs/FIRMWARE_API.md`.
- [ ] `lev_client.py` works against a real board over serial and Wi-Fi.

App:
- [ ] Connect over USB, Wi-Fi and BLE; PIN entry; identity prompt; all eight control types; edit mode; schema-changed prompt; logs (if granted).
- [ ] Held controls verified with the screen dimming, app backgrounded and Wi-Fi/BLE dropping (the board must release them).
- [ ] Demo mode with a simulated board (needed for Play review).
- [ ] Instrumented tests on at least two phones and two Android versions.

Both:
- [ ] Docs match behaviour (every statement marked "never tested on hardware" removed or confirmed).
- [ ] CI green; changelog entries; version numbers aligned.

## Release steps

1. Tag firmware `v0.1.0-beta.1` and follow [RELEASING.md](RELEASING.md).
2. Upload the app bundle to Play internal testing; follow [PLAY_RELEASE.md](PLAY_RELEASE.md).
   Start the closed-test clock early if the account type needs 12 testers for 14 days.
3. Publish a GitHub pre-release with: firmware ZIP, signed APK, the compatibility line, known issues.
4. Open a "Beta feedback" issue template asking for board model, core version, transport, phone model and Android version.

## Known gaps to state in the beta notes

Wi-Fi station mode, iOS, text readouts and std::function callbacks are not included.
