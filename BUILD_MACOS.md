# Building on macOS (Apple Silicon)

These steps build the game on an Apple Silicon Mac, either to run from a terminal
or as a double-clickable `Ace Combat 5.app`. Intel Macs haven't been tried.

As with the Windows build, there's no game code or assets in this repo. You need
your own copy of the game, and the app you build from it is for your own use:
don't share it.

## What you need

- **The game.** The US release, serial SLUS-20851, as an ISO or as the extracted
  disc files.
- **Xcode Command Line Tools**, for Apple Clang:

  ```bash
  xcode-select --install
  ```

- **[Homebrew](https://brew.sh)**, then:

  ```bash
  brew install cmake ninja pkgconf python sdl3 vulkan-headers vulkan-loader molten-vk shaderc
  ```

  There's no need for the LunarG Vulkan SDK. `shaderc` provides `glslc`, and
  MoltenVK runs Vulkan on top of Metal.

Run everything below from the root of this repo.

## Step 1: get the executable off the disc

The recompiler needs one file from the disc, `SLUS_208.51`. macOS's `tar` can
read it straight out of the ISO:

```bash
mkdir -p ../game
```

```bash
tar -xf "/path/to/Ace Combat 5.iso" -C ../game SLUS_208.51
```

Check that it's the right one:

```bash
shasum -a 256 ../game/SLUS_208.51
```

You should get:

```
c3594227605307806592416dbd723bf5771952e279ee281a40da305426667385
```

If it doesn't match, stop here: you have a different region or a modified
executable, and the config files won't line up with it.

Keep the ISO. The game loads its models, textures, sound and movies from it
while you play.

## Step 2: recompile

```bash
PYTHONPATH=tools python3 -m ps2recomp ../game/SLUS_208.51 -o generated \
    --ida-db config/ida_db.json \
    --ida-seeds config/ida_seeds.json \
    --symbols config/sdk_symbols.json \
    --symbols config/manual_symbols.json \
    --overrides config/overrides.json \
    --hooks config/hooks.json
```

Use all of those flags. The README's step 3 explains what they do.

## Step 3: build

```bash
cmake -S . -B build/clang -G Ninja -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build/clang
```

The generated files are large, so this takes a few minutes. You get
`build/clang/ac5` and its `build/clang/shaders` folder.

## Step 4a: make the app

```bash
scripts/make_macos_app.sh
```

This writes `Ace Combat 5.app` into the folder **above** the repo. Pass another
folder as an argument to put it somewhere else. The app carries its own copies of
SDL3, the Vulkan loader, MoltenVK and the shaders.

Two optional variables:

- `AC5_DISC=/path/to/game.iso` pre-selects the disc image. Without it the app asks
  the first time you open it.
- `AC5_ICON=/path/to/AppIcon.icns` gives the app an icon.

The app keeps its files in `~/Library/Application Support/Ace Combat 5`:

| File | What it is |
| --- | --- |
| `ac5_settings.ini` | settings |
| `saves/` | memory cards |
| `mods/` | mods |
| `disc_path.txt` | where your disc image is |
| `last_run.log` | log from the last launch |

On first launch it starts in borderless fullscreen with the widescreen view on.
Rebuilding the app never overwrites an existing settings file.

## Step 4b: or run from the terminal

```bash
build/clang/ac5 --data generated --disc "/path/to/Ace Combat 5.iso" --watchdog 0
```

The window can stay black for a while before the first picture. Run this way,
saves go to `./saves`, and settings go next to the binary in `build/clang`.

## Controls

The app sets up a layout that works on a MacBook keyboard, with no numpad:

| PS2 | Keyboard |
| --- | --- |
| Left stick (flight) | Arrow keys |
| Right stick | T, F, G, H |
| D-pad | I, J, K, L |
| Cross, Circle, Square, Triangle | X, C, Z, S |
| L1, R1 | Q, E |
| L2, R2 | A, D |
| L3, R3 | V, B |
| Start | Return |
| Select | Tab or Right Shift |

Running from the terminal uses the defaults listed in the README instead.
Controllers recognized by SDL work either way.

- **F4** opens the settings menu, where you can rebind everything.
- **F11** or **Option+Return** toggles fullscreen.
- **Esc** asks before quitting (Return or Y quits, Esc or N goes back).

On a MacBook you may need to hold **fn** for F4 and F11.

## Widescreen

`widescreen = 1` widens the 3D view to the shape of the picture instead of
stretching it, and `hud_layout = 1` keeps the HUD 4:3 in the centre. Both are
under `[display]` in the settings file, and the F4 menu has them too.

`aspect` picks the shape: `0` stretch to the window, `1` auto, `2` 4:3, `3` 16:9,
`4` custom (set `aspect_custom` to width divided by height).

Known issue: in widescreen, the afterburner glow on the player's aircraft sits
slightly high compared with the nozzles.

## Troubleshooting

- **CMake says `Cannot find source file: .../generated/ps2_func_table.c`.** Do
  step 2 first.
- **CMake can't find Vulkan, `sdl3` or `glslc`.** Check that the `brew install`
  line finished without errors.
- **The build fails after you moved or renamed the folder.** CMake stores full
  paths. Delete `build/clang` and run step 3 again.
- **The app doesn't start.** Look at
  `~/Library/Application Support/Ace Combat 5/last_run.log`.
- **The app asks for the disc again.** The ISO moved. Pick it in the dialog. If
  it's in a cloud-synced folder, make sure it's downloaded to the Mac.

The optional VU1 recompile step in the README hasn't been tried on macOS.
