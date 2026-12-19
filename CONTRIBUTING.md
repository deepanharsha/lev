# Contributing to lev

Thanks for helping. lev is a young, volunteer-run project; small, focused
contributions are the easiest to review. Please read the
[code of conduct](CODE_OF_CONDUCT.md) first.

## Ways to help right now

* **Run it on real hardware.** Nothing has been tested on an ESP yet. A
  report of "compiled and worked / failed with this error" on any board is valuable.
* Review the [protocol spec](docs/PROTOCOL.md) for mistakes or things that would
  be hard to implement.
* Pick an unchecked item in [docs/TODO.md](docs/TODO.md).
* Improve the beginner docs: anything that confused you is a docs bug.

## Setting up

You need a C++11 compiler (g++ or clang), `make`, and Python 3. No other packages.

```
make test             # unit, fuzz and mutation tests under AddressSanitizer + UBSan
make embedded-flags   # compile the way the firmware does: -Os, no exceptions, no RTTI
make check-vectors    # test vectors match tools/levp_ref.py
make arduino-stubs    # syntax-check Arduino-only headers and examples against stand-ins
```

CI runs the same commands. A pull request should leave all of them green.

## Repository layout

| Path | What |
|---|---|
| `src/core/` | Portable engine. No Arduino includes, no heap, no exceptions. Keep it that way. |
| `src/*.h`, `src/Lev.cpp` | Arduino-facing layer (`Lev`, transports, helpers). |
| `test/` | Host tests; `test/stubs/` has fake Arduino/Wi-Fi headers for syntax checks. |
| `tools/levp_ref.py` | Reference codec. It generates `test/vectors.inc`. |
| `docs/` | Documentation; `PROTOCOL.md` is the source of truth for the wire format. |
| `examples/` | Sketches; they are syntax-checked by `make arduino-stubs`. |

## Rules of the road

* **Footprint matters.** Targets include an ESP8266 with 80 KB of RAM. No heap in
  `src/core`, no `std::string`/`std::vector` there, no virtual functions on
  controls. Say what a change costs in flash and RAM when it is not obvious.
* **Protocol changes start in `docs/PROTOCOL.md`** and `tools/levp_ref.py`; then
  regenerate vectors (`make vectors`) and make the C++ match. Never edit
  `test/vectors.inc` by hand.
* **Tests come with the change.** For a bug, add a test that fails without the fix.
  We check tests by deliberately breaking the code ("mutation checks"); a test that
  still passes with the bug re-introduced is not a test of that bug.
* **Be honest about what was tested.** If code could only be compiled and not run
  on a board, say so in the PR and in `docs/TODO.md`.
* Style: follow the surrounding code. Two-space indent, `LEV`/`Lev` prefixes,
  `-Wall -Wextra -Werror -pedantic` clean.
* Every source file starts with `// SPDX-License-Identifier: LGPL-2.1-or-later`.
  Documentation is CC BY-SA 4.0.

## Pull requests

1. Fork, branch from `main`, keep the change small.
2. Run the four `make` commands above.
3. Describe what changed and why, and how you tested it.
4. By contributing you agree your code is licensed under LGPL-2.1-or-later and your documentation under CC BY-SA 4.0.

## Use of AI tools

Parts of lev are written with AI assistance (the README says so). Contributions
that used AI tools are welcome under the same rules: you are responsible for
understanding and testing what you submit.
