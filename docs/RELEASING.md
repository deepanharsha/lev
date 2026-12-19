# Releasing the library

How a new version of the firmware library (the Arduino/PlatformIO package) is
published. The Android app has its own process; its Google Play steps will be in
a separate document once the app exists.

## Versioning

[Semantic Versioning](https://semver.org/). Before 1.0 the API may change between
minor versions. The *wire protocol* has its own version (`LEV_PROTO_MAJOR`,
currently 1) and only changes in a breaking way with a new major.

## Checklist

1. `main` is green in CI and `make test embedded-flags check-vectors arduino-stubs` pass locally.
2. Test at least one sketch on a real ESP32 **and** a real ESP8266, over at least
   one transport each. (Not yet done for any release: this is the gate for 0.1.0.)
3. Update the version in `library.properties` and `library.json`.
4. Move the `[Unreleased]` entries in `CHANGELOG.md` under the new version and date.
5. Commit, then tag: `git tag v0.1.0 && git push origin v0.1.0`.
6. Create a GitHub release from the tag with the changelog text.
7. **Arduino Library Manager:** after the first tagged release, request inclusion
   by opening a pull request to `arduino/library-registry` adding the repository
   URL (see that repository's README). Later tags are picked up automatically.
   Run `arduino-lint --library-manager submit` first and fix what it reports.
8. **PlatformIO Registry:** `pio pkg publish` from the repository root (needs a
   PlatformIO account), or let the registry's GitHub integration publish tags.

## After release

Reopen `## [Unreleased]` in the changelog. Do not move or reuse a published tag.
