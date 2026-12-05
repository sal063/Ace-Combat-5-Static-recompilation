#!/bin/bash
# Builds a self-contained "Ace Combat 5.app" from build/clang.
#
#   scripts/make_macos_app.sh [output-dir]
#
# Needs: a finished build in build/clang, the recompiler output in generated/
# (ps2_image.bin), and Homebrew's sdl3, vulkan-loader and molten-vk.
# Set AC5_DISC to the ISO to pre-select it; otherwise the app asks on first run.
#
# The app contains code recompiled from your own copy of the game: keep it for
# your own use and do not share it.
set -euo pipefail

SRC="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$SRC/..}"
APP="$OUT/Ace Combat 5.app"
BIN="$SRC/build/clang/ac5"
BREW="$(brew --prefix)"

[ -x "$BIN" ] || { echo "build first: cmake --build build/clang"; exit 1; }
[ -f "$SRC/generated/ps2_image.bin" ] || { echo "run the recompiler first"; exit 1; }

rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources/data" \
         "$APP/Contents/Frameworks" "$APP/Contents/Resources/vulkan/icd.d"

# Game binary and the libraries it links, rewritten to load from the bundle.
cp "$BIN" "$APP/Contents/MacOS/ac5-bin"
FW="$APP/Contents/Frameworks"
cp -L "$BREW/opt/sdl3/lib/libSDL3.0.dylib"            "$FW/"
cp -L "$BREW/opt/vulkan-loader/lib/libvulkan.1.dylib" "$FW/"
cp -L "$BREW/opt/molten-vk/lib/libMoltenVK.dylib"     "$FW/"
chmod u+w "$FW"/*.dylib
for lib in libSDL3.0.dylib libvulkan.1.dylib libMoltenVK.dylib; do
    install_name_tool -id "@rpath/$lib" "$FW/$lib"
done
for lib in libSDL3.0.dylib libvulkan.1.dylib; do
    old="$(otool -L "$BIN" | awk -v l="$lib" '$1 ~ l {print $1}')"
    install_name_tool -change "$old" "@rpath/$lib" "$APP/Contents/MacOS/ac5-bin"
done
# drop the Homebrew rpath so only the bundled copies are ever found
for rp in $(otool -l "$BIN" | awk '/LC_RPATH/{f=1} f&&/path /{print $2; f=0}'); do
    install_name_tool -delete_rpath "$rp" "$APP/Contents/MacOS/ac5-bin"
done
install_name_tool -add_rpath "@executable_path/../Frameworks" "$APP/Contents/MacOS/ac5-bin"

cat > "$APP/Contents/Resources/vulkan/icd.d/MoltenVK_icd.json" <<'EOF'
{
    "file_format_version" : "1.0.0",
    "ICD": {
        "library_path": "../../../Frameworks/libMoltenVK.dylib",
        "api_version" : "1.4.0",
        "is_portability_driver" : true
    }
}
EOF

cp -R "$SRC/build/clang/shaders" "$APP/Contents/Resources/shaders"
cp "$SRC/generated/ps2_image.bin" "$APP/Contents/Resources/data/"

# optional icon: AC5_ICON=/path/to/AppIcon.icns
ICON_KEY=""
if [ -n "${AC5_ICON:-}" ] && [ -f "$AC5_ICON" ]; then
    cp "$AC5_ICON" "$APP/Contents/Resources/AppIcon.icns"
    ICON_KEY="    <key>CFBundleIconFile</key><string>AppIcon</string>"
fi

cat > "$APP/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
$ICON_KEY
    <key>CFBundleName</key><string>Ace Combat 5</string>
    <key>CFBundleDisplayName</key><string>Ace Combat 5</string>
    <key>CFBundleIdentifier</key><string>local.ac5.macos-port</string>
    <key>CFBundleVersion</key><string>1</string>
    <key>CFBundleShortVersionString</key><string>0.1</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleExecutable</key><string>Ace Combat 5</string>
    <key>LSMinimumSystemVersion</key><string>12.0</string>
    <key>NSHighResolutionCapable</key><true/>
    <key>LSApplicationCategoryType</key><string>public.app-category.games</string>
</dict>
</plist>
EOF

# Launcher: finds the disc, keeps saves/settings in Application Support.
cat > "$APP/Contents/MacOS/Ace Combat 5" <<'EOF'
#!/bin/bash
HERE="$(cd "$(dirname "$0")" && pwd)"
RES="$HERE/../Resources"
FW="$HERE/../Frameworks"
SUP="$HOME/Library/Application Support/Ace Combat 5"
mkdir -p "$SUP"
CFG="$SUP/disc_path.txt"

DISC=""
[ -f "$CFG" ] && DISC="$(head -n1 "$CFG")"
if [ -z "$DISC" ] || [ ! -e "$DISC" ]; then
    DISC="$(osascript -e 'POSIX path of (choose file with prompt "Select your Ace Combat 5 (USA, SLUS-20851) disc image" of type {"iso"})' 2>/dev/null)" || exit 0
    [ -n "$DISC" ] || exit 0
    printf '%s\n' "$DISC" > "$CFG"
fi

# first-run defaults: borderless fullscreen at the display's native resolution,
# widescreen view filling the display with a centred 4:3 HUD
# (F11 toggles windowed; Esc asks before quitting)
if [ ! -f "$SUP/ac5_settings.ini" ]; then
    cat > "$SUP/ac5_settings.ini" <<'INI'
[graphics]
preset = 4
internal_resolution = 0
anisotropy = 16
[display]
window_mode = 1
aspect = 1
widescreen = 1
hud_layout = 1
present_mode = 1

[keyboard]
; MacBook layout (no numpad). SDL scancodes: primary, secondary (0 = none)
select       =  43 229   ; Tab, Right Shift
l3           =  25   0   ; V
r3           =   5   0   ; B
start        =  40   0   ; Return
up           =  12   0   ; I   (D-pad)
right        =  15   0   ; L
down         =  14   0   ; K
left         =  13   0   ; J
l2           =   4   0   ; A
r2           =   7   0   ; D
l1           =  20   0   ; Q
r1           =   8   0   ; E
triangle     =  22   0   ; S
circle       =   6   0   ; C
cross        =  27   0   ; X
square       =  29   0   ; Z
lstick_up    =  82   0   ; Up arrow   (flight)
lstick_down  =  81   0   ; Down arrow
lstick_left  =  80   0   ; Left arrow
lstick_right =  79   0   ; Right arrow
rstick_up    =  23   0   ; T
rstick_down  =  10   0   ; G
rstick_left  =   9   0   ; F
rstick_right =  11   0   ; H
INI
fi

export VK_DRIVER_FILES="$RES/vulkan/icd.d/MoltenVK_icd.json"
export PS2_SHADER_DIR="$RES/shaders"
export PS2_SETTINGS_FILE="$SUP/ac5_settings.ini"
export PS2_SAVE_DIR="$SUP/saves"
export PS2_MOD_DIR="$SUP/mods"
cd "$SUP"
exec "$HERE/ac5-bin" --data "$RES/data" --disc "$DISC" --watchdog 0 "$@" 2> "$SUP/last_run.log"
EOF
chmod +x "$APP/Contents/MacOS/Ace Combat 5"

# optional: pre-select the disc image
if [ -n "${AC5_DISC:-}" ]; then
    SUP="$HOME/Library/Application Support/Ace Combat 5"
    mkdir -p "$SUP"
    printf '%s\n' "$AC5_DISC" > "$SUP/disc_path.txt"
fi

# ad-hoc signature (Apple Silicon refuses to run modified, unsigned binaries)
codesign --force --sign - "$FW"/*.dylib
codesign --force --sign - "$APP/Contents/MacOS/ac5-bin"
codesign --force --sign - "$APP"
echo "built: $APP"
