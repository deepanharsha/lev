# Controls cookbook

Every control is declared as a global variable and attached to your `Lev`
object. Optional settings are chained with dots and can appear in any order:

```cpp
LevSlider pan(lev, "Pan", 0, 180, 90);
...
pan.group("Arm").step(5).onChange(movePan);
```

Each control also accepts an optional **numeric id** as its second argument
(`LevSlider pan(lev, 7, "Pan", 0, 180, 90)`). Without one, lev numbers controls
automatically in declaration order. Give explicit ids if you plan to keep logs or
layouts that must survive reordering your sketch. Ids go from 1 to 16383 and must
be unique; `lev.begin()` reports a duplicate.

## Options every control has

| Call | Effect |
|---|---|
| `.group("Name")` | Puts the control in a named group on the phone. Up to 8 groups (`LEV_MAX_GROUPS`). |
| `.loggable()` | The app may offer to record this value when you allow logging. |
| `.interrupt()` | Changes are sent immediately, even in poll mode and ahead of batching. |
| `.hidden()` | The app does not draw it by default. |
| `.period(ms)` | Also push the value at least every `ms`, even when unchanged. |
| `.minInterval(ms)` | Never push it more often than every `ms` (tames noisy sensors). |

## Controls the phone drives

### LevButton: one tap

`.onChange(void f(bool pressed))`, or `.onPress(void f())` / `.onRelease(void f())`.
No state is kept; use it for "beep", "take photo", "reset".

### LevHoldButton: active only while held

Same callbacks as a button. If the phone disappears while held, lev delivers a
release for you. Use it for "forward" and anything that must stop on its own.

### LevToggle: on / off

`.onChange(void f(bool on))`, `toggle.isOn()`, `toggle.set(true)` from firmware
(the phone follows).

### LevSlider: a number in a range

`LevSlider s(lev, "Label", min, max, start)`

| Call | Effect |
|---|---|
| `.step(n)` | Smallest change the app offers (default 1). |
| `.decimals(d)` | Show `value / 10^d` (values stay integers on the wire). |
| `.spring(rest)` | Snaps back to `rest` when released, and counts as a held control. |
| `.onChange(void f(int v))` | Called with the new value. |
| `s.value()`, `s.set(v)` | Read it; set it from firmware (clamped to the range). |

### LevDPad: four directions

`.onChange(void f(uint8_t mask))`. Mask bits: 1 up, 2 down, 4 left, 8 right.
Helpers: `up()`, `down()`, `left()`, `right()`. `.eightWay()` allows diagonals
(two bits set). Counts as held.

### LevJoystick: two axes

`LevJoystick j(lev, "Label", range)` gives x and y from `-range` to `+range`.
`.onChange(void f(int x, int y))`, `j.x()`, `j.y()`. Springs to centre and counts as held.

## Controls the board drives

### LevReadout: a number shown on the phone

`LevReadout r(lev, "Label", type, "unit")`, type one of `LEV_U8`, `LEV_I16`,
`LEV_I32`, `LEV_F32`, `LEV_BOOL`.

| Call | Effect |
|---|---|
| `.decimals(d)` | With integer types, `r.set(3.72f)` is sent as 372 and shown as 3.72. |
| `.range(min, max)` | Lets the app draw a gauge; without it the app auto-ranges. |
| `r.set(x)` | Updates the value; the phone is told only if it changed. |
| `r.setFromISR(x)` | The same, for use inside an interrupt handler. |

### LevLed: a lamp

`led.set(0 or 1)` (values 2 to 255 are free for your own meanings).

## Callbacks with context

If you need to know *which* control called you, pass a context pointer:

```cpp
void onAny(bool on, void* ctx) { int pin = (int)(intptr_t)ctx; digitalWrite(pin, on); }
light1.onChange(onAny, (void*)4);
```

Callbacks are plain functions on purpose: they cost no heap and no extra flash.
Lambdas that capture variables (`std::function`) are not supported yet; see `docs/TODO.md`.

## Timing

Callbacks run inside `lev.update()`, on your own task, never in an interrupt. Keep
them short. Values you `set()` are sent by the next `lev.update()`.
