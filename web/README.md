# YapeSDL web shell

The web build has its own page and touch layer instead of Emscripten's default `YapeSDL.html`.

|File|Purpose|
|-|-|
|`shell.html`|The page: layout, styles, log, `Module` setup. Used as `--shell-file`.|
|`yape-touch.js`|Touch layer: on-screen keyboard, D-pad, FIRE, toolbar. Linked with `--pre-js`.|

## Build

The `Release|Emscripten` and `ReleaseEmbedPrg|Emscripten` configurations of
`YapeSDL.VS14.Ems.vcxproj` add to the link step:

&#x20;   --shell-file "$(ProjectDir)web\\shell.html" --pre-js "$(ProjectDir)web\\yape-touch.js"


The output goes to `Emscripten/<configuration>/`, which is not under version control.
Publish `YapeSDL.html`, `.js`, `.wasm` and `.data` together, from the same build: a stale mix fails
with an error such as "Import #0 'env': module is not an object or function". Hard-reload after uploading.

Visual Studio does not relink when only the files in `web/` change; touch `main.cpp` or relink.

## Running and debugging

"Start without debugging" starts the local web server and the browser only if the configuration's
Debugging page uses the **Local Windows Debugger**. Set it for both Emscripten configurations.
The page must be served over http: opening `YapeSDL.html` from disk does not work.

## Trying the page without relinking

&#x20;   python web/make-dev-page.py


writes `index.html` and a copy of `yape-touch.js` into `Emscripten/ReleaseEmbedPrg`, for use with an
existing `YapeSDL.js`. Features that need emulator changes (menu state, joystick mapping, toolbar
commands) need a rebuilt emulator.

`?bare` on the page URL turns off everything except blocking the browser's own shortcuts, for A/B tests.

## Controls

* **Top row**

  * **Reset**: hard reset. It clears RAM, resets the memory banks and reloads the ROMs of the current machine.
  * **Menu**: opens or closes the emulator menu.
  * **Pause**.
  * **Joy**: shows the joystick mapping and cycles it: none, port 1, port 2, both.
With none, the D-pad acts as cursor keys.
  * Full screen.
* **D-pad**: 3x3 pad. Slide a finger across the cells for directions and diagonals.
In the menu, up/down repeat, right enters and left goes back.
* **FIRE**: the joystick fire button. In the menu it starts the selected file (like Shift+ENTER).
`Auto` toggles autofire, the arrows button swaps the pad and fire sides.
* **Keyboard**: collapsible panel with the Plus/4 keys.
Tap SHIFT, C= or CTRL once to latch it for the next key, twice to lock it, or hold it for a momentary press.
* Every key stays down at least 70 ms so the 50/60 Hz keyboard scan sees short taps.
* On phones in portrait the pads and keys are smaller and the footer hint is hidden; the keyboard
hint is below the keyboard. The page scrolls if the keyboard does not fit.
* Settings (autofire, pad side, ...) are stored in `localStorage` under `yape.\*`.

## How the page talks to the emulator

**Page to emulator.** The toolbar posts commands as `SDL\_USEREVENT`s: `Module.\_yapeUserCommand(cmd)`
(in `main.cpp`) pushes the event and `poll\_events` runs it. The command numbers are
`enum UserCommand` in `interface.h`; `CMD` in `yape-touch.js` must match it.

|Command|Value|Action|
|-|-|-|
|`USERCMD\_HARD\_RESET`|1|`machineReset(3)`|
|`USERCMD\_MENU`|2|open or close the menu|
|`USERCMD\_PAUSE`|3|pause / resume|
|`USERCMD\_SWAP\_JOY`|4|cycle the joystick mapping|

A command that arrives while the menu is open closes the menu and is run afterwards
(`UI::wait\_events` in `interface.cpp`); MENU only closes it.

**Keys.** The keyboard, D-pad and FIRE inject DOM `KeyboardEvent`s on the canvas; SDL reads them like
a real keyboard. Keys send the PC keys that the Plus/4 matrix in `keyboard.cpp` reads: ESC = ```,
@ = \[, \* = , ; = ', : = ;, + = -, - = =, = = ], POUND = End, HELP = F4, RUN/STOP = Tab,
C= = left Ctrl, CTRL = right Ctrl.

The emulator reads the arrow keys as cursor keys, so with a joystick port mapped the D-pad and FIRE
send numpad keys (8/2/4/6 and 0) instead. `keyboard.cpp`, `keys64.cpp` and `keysvic.cpp` read them as an
extra joystick source in the web build only. With no mapping, or in the menu, the D-pad sends the arrows.

**Emulator to page.** `Module.onMenuChange(1|0)` is called when the menu opens or closes
(`setMainLoop`), and `Module.onJoyChange(mode)` when the joystick mapping changes and at startup
(0 none, 1 port 1, 2 port 2, 3 both).

## Known issue: crackling sound in Chrome and Edge

While music plays and keys are pressed, the sound can crackle in Chromium-based browsers; Firefox is fine.
SDL2 on Emscripten plays through a `ScriptProcessorNode` that runs on the main thread, so a busy main
thread starves it. An AudioWorklet output was tried and did not help, so it is not part of the repository.

