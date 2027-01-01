// UNVERIFIED: written without network access, so Gradle itself has never run on it.
// The protocol module is checked with `make test-kotlin` (see android/README.md).
rootProject.name = "lev-android"
include(":protocol")
include(":core")
