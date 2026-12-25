# ps2recomp: Ace Combat 5

A static recompilation of **Ace Combat 5: The Unsung War** (PS2, NTSC-U) for Windows.

The game's main CPU code isn't emulated. A Python tool reads the original executable and translates every function into C ahead of time. GCC then compiles that together with a runtime that stands in for the rest of the console: the GS (drawn through Vulkan), the VU vector units, SPU2 audio, the IPU for the movies, the IOP modules, memory cards and controllers. What you get at the end is a normal `ac5.exe`.

The graphics are native too. The 3D (the aircraft, the cockpit, terrain, ground objects, the sky and clouds) doesn't go through an emulated Graphics Synthesizer. The vector programs the game runs on the VU1 to transform and light its models have been rewritten as native code, and the geometry is drawn as real GPU meshes, with vertex shaders, mipmapped textures and anisotropic filtering. The flight HUD, the radar and the radio captions are drawn at your window's resolution, so they stay sharp at any size. Whatever the native renderer doesn't cover yet (the menus, the hangar, some effects) still goes through the emulated GS, into the same frame.

The game is fully playable.

There's no game code or assets in this repo. You bring your own copy of the game and the recompiler builds the C code from it on your machine, which is also why `generated/` is in `.gitignore`.

**On a Mac?** See [BUILD_MACOS.md](BUILD_MACOS.md) for Apple Silicon build steps.

## Quick Start (prebuilt release)

If you downloaded a prebuilt release instead of compiling from source, you do **not** need MSYS2, CMake, Ninja, Python, or the Vulkan SDK:

1. Obtain your own copy of **Ace Combat 5: The Unsung War (USA, `SLUS-20851`)** as a `.iso` (or extracted disc folder).
2. Double-click `ac5.exe` to play (or place your `.iso` next to `ac5.exe`, or drag and drop the `.iso` onto `ac5.exe`). If no disc is found nearby, `ac5.exe` opens a file picker to select your `.iso` and remembers it in `ac5_settings.ini`.
3. Press **F4** (or click both sticks together, or press **Select + Start**, on a controller) at any time to open the settings menu.

A release contains no game files: `ac5.exe` reads the game's executable, `SLUS_208.51`, from your disc image each time it starts. Allow ~20 seconds on the initial black screen while the game boots.

## Quick setup (building from source)

Double-click `Setup-AC5.bat`. It does steps 1 to 4 below: it asks for your disc image and checks it, gets any missing build tools from MSYS2 (asking first; `glslc` comes from there too, so you don't need the Vulkan SDK), recompiles into `generated/`, builds into `build/gcc`, and writes `Play-AC5.bat`, which starts the game. It takes a while the first time. If it stops, run it again and it carries on. It then offers the HD HUD texture pack by [OstrichMods](https://ostrichmods.com/trilogy.html), downloaded from the author's own link (`-NoHud` skips it). It never downloads game files, and you still need your own disc image. Keep that image where it is, because the game reads it every time it starts.

## What you need

- **The game.** The US release, serial SLUS-20851, as an ISO or as the extracted disc files. Other regions won't work because the config files are tied to addresses in the US executable.
- **64-bit Windows, Linux (including Steam Deck), or Apple Silicon macOS** and a GPU with a Vulkan 1.2+ driver supporting Dynamic Rendering.
- **On Windows:** **[MSYS2](https://www.msys2.org)**, for GCC and SDL3 (3.4.0 or newer; an older install needs the same command again to upgrade). In the MSYS2 UCRT64 shell run:

  ```
  pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-sdl3 mingw-w64-ucrt-x86_64-pkgconf
  ```

  It has to be GCC 15 or newer (or Clang 18+ on Linux/macOS). The generated code relies on guaranteed tail calls (`[[gnu::musttail]]`), and with an older compiler you get a CMake warning and an exe that can run out of stack.
- **On Linux / Steam Deck:** install GCC 15+ or Clang 18+, SDL3 development headers, Vulkan headers/loader, `glslc`, CMake, Ninja, and Python 3, then run the same recompile and CMake steps with your Linux compiler (`cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release`).
- **CMake** 3.20 or newer, and **Ninja** (`pip install ninja` is the easiest way to get it).
- **The [Vulkan SDK](https://vulkan.lunarg.com)** (or distro `shaderc`/`glslc` package on Linux). The build uses `glslc` to compile the shaders.
- **Python 3.** Only the standard library is used, there's nothing to pip install. I'm on 3.12.

## Step 1: get the executable off the disc

The recompiler only needs one file from the disc, `SLUS_208.51`, which is the game's main executable. It's in the root of the ISO. Mount the ISO in Explorer (double-click it) or open it with 7-Zip, and copy that file somewhere.

Make sure it's the right one before going any further:

```powershell
Get-FileHash .\SLUS_208.51 -Algorithm SHA256
```

You should get:

```
C3594227605307806592416DBD723BF5771952E279EE281A40DA305426667385
```

The file should also be exactly 3,634,092 bytes. If the hash doesn't match, stop here. You've got a different region or a modified executable, and the recompile won't line up with the config files.

Keep the ISO around. The executable is just the code, the game still loads its models, textures, sound and movies off the disc while you play.

## Step 2: set up a terminal

Everything from here on is PowerShell, run from the root of this repo. Put MSYS2's UCRT64 `bin` folder at the front of your PATH first, so CMake can find `gcc` and `pkg-config`:

```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
```

That only applies to the window you're in. Change the path if MSYS2 isn't installed in `C:\msys64`. If you only just installed the Vulkan SDK, open a new terminal so it picks up the `VULKAN_SDK` variable.

## Step 3: recompile

```powershell
$env:PYTHONPATH = "tools"
python -m ps2recomp "C:\path\to\SLUS_208.51" -o generated `
    --ida-db config/ida_db.json `
    --ida-seeds config/ida_seeds.json `
    --symbols config/sdk_symbols.json `
    --symbols config/manual_symbols.json `
    --overrides config/overrides.json `
    --hooks config/hooks.json
```

This takes about 15 seconds, and the last line should be:

```
emitted 10742 functions into 43 files in 15.0s
```

(the time will be different for you). That gives you a `generated/` folder of about 50 MB:

- `ps2_code_0000.c` through `ps2_code_0042.c`: the recompiled functions
- `ps2_func_table.c` and `ps2_funcs.h`: the address to function table the runtime dispatches through
- `ps2_symbols.c`: names for the functions that have one
- `ps2_image.bin`: the executable's memory image, which the runtime loads at startup (`ps2_image.c` just records where it goes and how big it is)

Use all of those flags. There's a shorter version with only `--ida-db` sitting in an error message in `CMakeLists.txt`, don't go by that one. It does produce code that compiles, but it leaves out the overrides and hooks, and the game won't work without them. The overrides replace SDK functions that talk to hardware the PC doesn't have (SIF RPC, the CD drive, the pads and so on) with native handlers in `runtime/src/ps2_hle_*.c`. Recompile those faithfully and the game just sits there waiting on hardware that never answers.

The rest, in short:

- `ida_db.json` and `ida_seeds.json` are function boundaries and entry points exported from IDA. When I tested the recompiler on the SDK sample programs, it found roughly two thirds of the functions on its own and about 97% with the IDA data.
- `sdk_symbols.json` names the PS2 SDK functions linked into the game, found by signature matching. `manual_symbols.json` is the handful the matcher couldn't place.
- `hooks.json` hangs native handlers off a few of the game's own functions (scene changes, file opens, sound loading, the radio queue). They run first, then the original code carries on as normal.

If you want to actually read the output, add `--comments`. Every line then gets the original MIPS instruction written next to it. The files come out about half again as big, but the code is exactly the same.

## Step 4: build

```powershell
cmake -S . -B build/gcc -G Ninja -DCMAKE_BUILD_TYPE=Release `
    -DCMAKE_C_COMPILER=C:/msys64/ucrt64/bin/gcc.exe `
    -DCMAKE_CXX_COMPILER=C:/msys64/ucrt64/bin/c++.exe
cmake --build build/gcc
```

The shaders are compiled into `build/gcc/shaders/` and also embedded directly into `ac5.exe` and `gsreplay.exe` alongside `ps2_image.bin`, so `ac5.exe` can be moved and double-clicked on its own from any folder (external `shaders/` or `--data` overrides still work when present). That makes it a build for yourself. To give a build to anyone else, configure with `-DPS2_EMBED_IMAGE=OFF`: it leaves `ps2_image.bin` out, and the program reads it from the player's own disc instead.

Give it some time. Every generated file is basically one gigantic function and GCC takes its time with them. It takes me 3 to 5 minutes on a 12-thread CPU. There shouldn't be any warnings.

When it's done you'll have:

- `build/gcc/ac5.exe`: the game
- `build/gcc/shaders/`: the compiled shaders
- `build/gcc/gsreplay.exe`: a dev tool that replays graphics captures, not needed to play

## Step 5: play

Simply double-click `build\gcc\ac5.exe` directly from Explorer (no `.bat` file, external DLLs, or extra folders required — SDL3 and winpthread are statically linked, and shaders + `ps2_image.bin` are embedded inside `ac5.exe`). If your `.iso` isn't next to `ac5.exe` or in a parent folder, `ac5.exe` prompts you to pick it once and remembers the path in `ac5_settings.ini`. You can also launch from a terminal with explicit paths:

```powershell
.\build\gcc\ac5.exe --disc "C:\path\to\Ace Combat 5 - The Unsung War (USA) (En,Ja).iso"
```

- `--data` is optional (overrides the embedded `ps2_image.bin` with an external folder).
- `--disc` takes the ISO or a folder with the extracted disc (or drag-and-drop an `.iso` onto `ac5.exe`).
- `--watchdog N` gives up if the game hasn't delivered a frame in N seconds (`0` = disabled, default).

The window stays black for about 20 seconds before the first picture. That's normal, give it a moment. When launched from a terminal, logs go to stderr (when double-clicked from Explorer, the empty console window hides automatically; set `PS2_KEEP_CONSOLE=1` to keep it visible).

Where your stuff goes:

- Saves are written to a `saves` folder. The game uses the first card with saves on it in the folder you started it from, the root of this repo, or next to `ac5.exe`, and a new card goes in the root of this repo (or next to `ac5.exe` if you moved it out of the build folder). The memory card files get created the first time the game touches them. Set `PS2_SAVE_DIR` if you want them somewhere else. These are this runtime's own format, not PCSX2 memory cards. To bring a PCSX2 save over, run `python tools/import_pcsx2_save.py path\to\Mcd001.ps2 saves\card0.ps2mc`. It backs up the old card first.
- A save the game is rewriting stays on the card file until the new one is complete. Before the first change of each session the card is copied to `card0.ps2mc.bak1`; `.bak2` and `.bak3` are from the sessions before. To go back to one, close the game and rename it to `card0.ps2mc`. Set `PS2_TRACE_MC=1` to log card calls.
- Settings are saved to `ac5_settings.ini` next to `ac5.exe`.
- When the game starts it asks GitHub for the number of this project's latest release. If there is a newer one, a line says so for 10 seconds, and the menu has a button that opens the release page. Nothing is downloaded or installed. You can turn the check off in the menu (Quick tab), or with `check_for_updates = 0` in the settings file.
- Compiled graphics pipelines are cached in `ac5_pipelines.cache` and `ac5_pipelines.keys` next to `ac5.exe`, so a state that was compiled once doesn't cause a stutter the next time it shows up. Deleting them is harmless, they just get rebuilt.
- At start-up the save you last used is loaded, so Campaign offers Continue. **Continue from the latest save** turns this off.

### Controls

Controllers go through SDL, supporting both standard gamepads and generic USB joysticks / flight sticks (such as the Logitech Extreme 3D Pro, including axes, buttons, and POV hats). For gamepads, buttons map by position: the bottom face button is Cross, right is Circle, left is Square, top is Triangle. Bumpers are L1/R1, triggers are L2/R2, clicking the sticks gives L3/R3, and Back and Start are Select and Start. For flight sticks, pick your device in the **Controller** tab of the F4 menu and click each action to bind axes, buttons, or hat directions.

Press **F4** (or **Select + Start** on a gamepad) to open the settings menu, where you can also configure true Hor+ widescreen/ultrawide support, high frame rate transform interpolation (>60 FPS), internal resolution, and mouse flight.

L1, R1, L2 and R2 all keep a trigger's analog travel. To throttle with the triggers and yaw with the bumpers, like newer Ace Combat games, bind the triggers to L1/R1 and the bumpers to L2/R2.

L1, R1, L2 and R2 all keep a trigger's analog travel. To throttle with the triggers and yaw with the bumpers, like newer Ace Combat games, bind the triggers to L1/R1 and the bumpers to L2/R2.

Keyboard defaults:

| PS2 | Keyboard |
| --- | --- |
| D-pad | Arrow keys |
| Cross, Circle, Square, Triangle | X, S, Z, A |
| L1, R1 | Q, E |
| L2, R2 | 1, 3 |
| Left stick | Numpad 8, 4, 2, 6 (W also works for up) |
| Start, Select | Enter, Right Shift |

You can rebind all of it in the settings menu.

**Controller layout** can be Classic (the PS2's, as above) or Modern, which swaps L1 with L2, R1 with R2, and Square with Select.

Mouse buttons and the wheel can be bound like keys.

**Fly with the mouse** (experimental, off by default) makes mouse movement push the left stick, which springs back to centre; **Yaw with roll** can add rudder to sideways movement. Sensitivity, pitch direction, and the spring back (separate for roll and pitch) are in the Keyboard tab.

Each press of Square steps the map zoom through standard, medium, and big. Turn off **Square steps the map zoom** to make it a plain button.

Other keys:

- **F4**, clicking both sticks together, or **Select + Start** opens and closes the settings menu
- **F11** or **Alt+Enter** toggles fullscreen
- **F12** saves the window as a PNG in a `screenshots` folder next to the settings file (they contain the game's artwork, so keep them for your own use)
- **Esc** asks before quitting (Enter or Y quits, Esc or N cancels), or closes the settings menu if it's open
- **F1** cycles ambient occlusion: off, on, and occlusion only
- **F2** and **F3** are depth views for debugging: F3 cycles off, grey, and bands, and F2 picks which buffer is shown. They are off unless you tick **Cycle debug views** in the Keyboard tab or set `debug_views = 1` under `[input]` in the settings file
- **Diagnostic capture buttons** (F5 to F10) are off unless you tick **Diagnostic capture buttons** in the Keyboard tab or set `debug_hotkeys = 1` under `[input]` in the settings file:
  - **F5** saves a scene capture (picture, draw list, and textures) into the `captures` folder
  - **F6** starts or stops a graphics recording
  - **F7** traces the next frame's draw calls to the log
  - **F8** captures the machine state
  - **F9** captures the graphics data for the current screen
  - **F10** turns extra diagnostic counters on or off

### Field of view and post-stall manoeuvres

Both are off until you turn them on in the menu (F4) or in `ac5_settings.ini`.

- `[display] fov_extra`: 0 to 30 degrees added to the view in missions.
- `[game] post_stall = 1`: cobra and kulbit. Below 550 km/h hold L1+R1 and pull back; let go for a cobra, keep holding for a kulbit. The behaviour follows the PC mod "ACZ Enhanced Gunplay" by Volcano Water, Gamingroach, and SuperOstrich; all credit to them.

## Texture packs

The game can draw replacement textures in place of its own. No textures come with this project; you bring your own.

Make a `texture_replacements` folder in the folder you start the game from and put a pack's PNG files in it (`PS2_TEXREP_DIR` moves it). The files have to be named the way PCSX2 names texture packs and made for the US disc (SLUS-20851). They can sit in subfolders. **Use replacement textures** in the menu (F4) turns them on and off.

Larger (HD) files work too; use 2x or 4x the original size, and the menu sets how much graphics memory they may use. If two folders hold the same name, list the folders in `texture_replacements\priority.txt`, the winner first.

Give each pack its own folder. The **Textures** tab lists the packs, with a switch for each and a button to rescan while the game runs. A `priority.txt` line starting with `-` turns that pack off. To find out why a file isn't picked up:

```powershell
python tools\texpacks\texpack_check.py texture_replacements
```

**Save textures to texture_dumps** in the menu saves what the game draws, so you can look at it. Those file names are not the names a pack uses.

Packs hold game artwork, so don't share them or commit them to a repository.

## Mods

Mods go in a `mods` folder in whatever folder you start the game from, one folder per mod. Nothing gets repacked or rebuilt. The game reads its files through a layered file system, and a mod is just another layer on top of the disc. That works the same with the ISO and with extracted disc files.

A mod can:

- replace files, including files inside `DATA.PAC`, by dropping them in its `files/` folder under the name the game uses for them
- change the game's named tuning values with a `params.txt`
- apply PCSX2 `.pnach` patches that change data (code patches can't work on recompiled code, and get refused with a message)
- run Lua scripts that hook the game's functions, read and write its memory, react to frames and scene changes, and rewrite the controller input
- run native code from a DLL, but only if its `mod.toml` says `native = true`

`mods/README.md` explains all of it. The Lua API is `runtime/include/ac5mod.h`, and that header stays documented on purpose.

To name files inside `DATA.PAC` you need `config/pac_names.txt`, which is already in the repo. If you want to rebuild it, `python -m modkit.export_names` generates it from `datapack.bin` in the PS4 release. `python -m modkit extract` pulls files out of the archive under the same names, so you have something to start from. Both need `PYTHONPATH` pointing at `tools`.

If the game misbehaves, set `PS2_NO_MODS=1` first. That turns the whole mod layer off, and if the problem is still there, it isn't a mod. `PS2_MOD_DIR` loads mods from a different folder. The log ends with a summary of every mod, conflict, hook and patch.

`tests/mods` has the mods I test the mod layer with. `python tools/make_test_mods.py` adds the ones that need files from your own disc, because those can't be in the repo.

## Replacement cutscenes

A video of your own can be shown instead of one of the game's movies. Put it in a `movie_replacements` folder in whatever folder you start the game from, as `.mp4` or `.webm`, named after the movie: `movie00` to `movie30` (`MOVIE.PAC`), `movie_ne00` to `movie_ne02` (`MOVIE_NE.PAC`) or `brief00` to `brief31` (`BRIEF.PAC`). The log prints each movie's name as it starts, so you can find the one you want. `PS2_MOVIE_DIR` moves the folder.

The video has to hold the same pictures as the original, one for one, or run at a higher frame rate. The game's sound, subtitles, timing, and skipping stay as they are. It is decoded by Windows (Media Foundation), so which codecs work depends on your Windows; on other systems the game's own picture is shown. No videos come with this project.

## Picture and sound

These are in the settings menu (F4).

**Ambient occlusion** (experimental) darkens creases in the 3D scene, such as terrain folds. The HUD, clouds, and sky are not shaded.

**Debanding** smooths the faint stripes in skies and haze.

The graphics preset follows your graphics chip at each start: High on a card with its own memory, Medium on integrated graphics. Debanding is on only with a card. Picking a preset or changing a graphics option keeps your choice instead.

**16:9**: the game's own screen setting is kept on 16:9 (**Set native 16:9 on game by default**), and **Cutscenes fill the screen** removes the black bar under story cutscenes, cropping about 5% at each side.

**Speakers** can be set to 5.1 surround, upmixed from the game's stereo mix. It needs Windows set up for 5.1 or 7.1 speakers.

**Native PS2** sets every option back to the game as the PS2 had it. It asks first, and leaves fixes, window settings, and control bindings alone.

## Optional: recompile the VU1 microprograms as well

The PS2's VU1 runs small vector programs that the game uploads to it while it's running. They aren't in the executable as code, so `ps2recomp` never sees them. The ones the native renderer has replaced never run at all, and by default the runtime interprets the rest. You can record the ones the game really uses and compile those to C too, which is faster for whatever the native renderer doesn't cover yet.

1. Record them. Set the census variable and play like normal:

   ```powershell
   $env:PS2_VU_CENSUS = "1"
   .\build\gcc\ac5.exe --data generated --disc "C:\path\to\game.iso" --watchdog 0
   ```

   Get through the menus and into a mission, because some of the programs only get uploaded once you're actually flying. A short run that never leaves the menus only records the menu programs. Quit with Esc and Enter when you're done, and on the way out it writes `out\vu_programs\` (a `manifest.json` plus a `.bin` for each program).

2. Turn them into C. `PYTHONPATH` still needs to point at `tools` for this:

   ```powershell
   Remove-Item Env:PS2_VU_CENSUS
   python -m vurecomp --programs out/vu_programs -o generated/ps2_vu1_progs.inc
   ```

   `python -m vurecomp --programs out/vu_programs --stats` shows what got recorded, if you're curious.

3. Rebuild. There's a catch here: Ninja won't notice the new file on its own, because `ps2_vu.c` only includes it if it exists and nothing depended on it before. A plain `cmake --build` just says "no work to do". Touch `ps2_vu.c` first so it gets recompiled:

   ```powershell
   (Get-Item runtime\src\ps2_vu.c).LastWriteTime = Get-Date
   cmake --build build/gcc
   ```

Next time the game draws something with the VU1, the log should get a line like `vu1: 15 recompiled microprograms available` (15 is what a census through a full mission gave me, yours depends on how far you played). If you ever want to compare against the interpreter, set `PS2_VU_RECOMP=0`.

## Regenerating the config files

You don't need to. Everything in `config/` is already generated and committed, so you don't need IDA or the PS2 SDK to build. If you want to redo them anyway:

- `tools/ida/export_db.py` and `tools/ida/export_seeds.py` are IDA scripts that produce `ida_db.json` and `ida_seeds.json`.
- `tools/identify_sdk.py` rebuilds `sdk_symbols.json` by matching the game against the SDK's EE libraries. Point `PS2SDK_DIR` at your SDK and `AC5_DISC` at the extracted disc folder first.

## What's in here

- `tools/ps2recomp/`: the recompiler (ELF in, C out)
- `tools/vurecomp/`: the VU1 microprogram recompiler
- `tools/`: test and check scripts
- `runtime/`: everything that stands in for the console, plus the settings menu and the mod layer
- `runtime/src/rn/`: the native renderer
- `runtime/shaders/`: the GLSL shaders, compiled at build time
- `config/`: the IDA export, symbol tables, overrides and hooks
- `third_party/imgui/`: Dear ImGui, used for the settings menu
- `third_party/lua/`: Lua 5.4.9, used for mod scripts
- `tools/modkit/`: reads `DATA.PAC` by file name
- `mods/`: where mods go, see `mods/README.md`
- `tests/mods/`: the mods the mod layer is tested with
- `generated/`: the recompiler's output, which you create in step 3

## Troubleshooting

- **CMake says `Cannot find source file: .../generated/ps2_func_table.c`.** You haven't done step 3 yet, or the output went somewhere other than `generated`.
- **CMake can't find Vulkan, `sdl3` or `glslc`.** Either the PATH line from step 2 didn't run in that window, the MSYS2 packages or the Vulkan SDK aren't installed, or the terminal was already open when you installed the SDK.
- **CMake warns that the compiler has no musttail attribute.** Your GCC is too old, you need 15 or newer.
- **ac5.exe won't start and complains about a missing DLL.** See the DLL note in step 5.
- **The log says `vk: cannot open shader`.** The `shaders` folder isn't next to `ac5.exe` anymore. Put it back, or set `PS2_SHADER_DIR` to wherever the `.spv` files are.
- **The game quits by itself with `==== WATCHDOG: the guest delivered no field for 10 seconds`.** You left out `--watchdog 0`.

## Legal

Ace Combat is a trademark of Bandai Namco Entertainment. This project isn't affiliated with or endorsed by them in any way. No game files are included, and I won't share any, so please don't ask.

The code in this repo is released under the Apache License 2.0, see `LICENSE`. Dear ImGui is MIT licensed and keeps its own license in `third_party/imgui/LICENSE.txt`. Lua is MIT licensed too, see `third_party/lua/LICENSE.html`.
