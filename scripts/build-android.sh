#!/usr/bin/env bash
# Builds a sideloadable Android APK.
#
#   scripts/build-android.sh [--min-api N] [--jobs N] [--embed-game] [--game-dir DIR] [--debuggable]
#
# Cross-compiles the game with the NDK into libmain.so (SDL2 is built from source beside it) and packages with Gradle.
# The APK carries no game files: on its first start the app asks for the folder that holds them, with Android's folder
# picker (an SD card works; see MvC2Activity.java). --embed-game puts your copy of the game folder in the APK instead
# (the app copies it out on its first start): such an APK is for personal sideloading only, never share it. arm64-v8a only: the game's
# memory layout needs a 64-bit address space (see docs in README.md). Needs a GPU with OpenGL ES 3.0.
# Generate the code first (scripts/regen.sh). Output: build_android/MvC2Recomp.apk
#
# Needs the Android SDK and NDK (~/Library/Android/sdk, or ANDROID_HOME / ANDROID_NDK_HOME), Android Studio's JDK
# (or JAVA_HOME), the SDL2 source (../tools/SDL2, or SDL2_SOURCE_DIR) and Gradle (GRADLE, or it is downloaded).
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
NDK="${ANDROID_NDK_HOME:-$(ls -d "$SDK"/ndk/* 2>/dev/null | sort -V | tail -1)}"
export JAVA_HOME="${JAVA_HOME:-/Applications/Android Studio.app/Contents/jbr/Contents/Home}"
SDL_SRC="${SDL2_SOURCE_DIR:-$REPO/../tools/SDL2}"
GAME="${GAME_DIR:-$REPO/../MvsC2/extracted}"
GRADLE_VERSION=9.1.0
ABI=arm64-v8a
MIN_API=22
JOBS="$(sysctl -n hw.ncpu 2>/dev/null || nproc)"
DEBUGGABLE=false
EMBED=false
while [ $# -gt 0 ]; do
    case "$1" in
        --min-api) MIN_API="$2"; shift 2 ;;
        --jobs) JOBS="$2"; shift 2 ;;
        --game-dir) GAME="$2"; shift 2 ;;
        --debuggable) DEBUGGABLE=true; shift ;;
        --embed-game) EMBED=true; shift ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -d "$NDK" ] || { echo "Android NDK not found (sdkmanager --install 'ndk;29.0.14206865')" >&2; exit 1; }
[ -x "$JAVA_HOME/bin/java" ] || { echo "No JDK at $JAVA_HOME (install Android Studio or set JAVA_HOME)" >&2; exit 1; }
[ -f "$SDL_SRC/CMakeLists.txt" ] || { echo "SDL2 source not found at $SDL_SRC (set SDL2_SOURCE_DIR)" >&2; exit 1; }
if $EMBED; then
    [ -f "$GAME/default.xbe" ] || { echo "game files not found at $GAME (set GAME_DIR or --game-dir)" >&2; exit 1; }
fi
ls "$REPO"/src/recomp/gen/recomp_*.c >/dev/null 2>&1 || { echo "no generated code: run scripts/regen.sh first" >&2; exit 1; }

WORK="$REPO/build_android"
STAGE="$WORK/stage"
mkdir -p "$WORK/deps"
STRIP="$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip | head -1)"

# ---- Native libraries ----
echo "[1/4] building libmain.so ($ABI, API $MIN_API)"
B="$WORK/$ABI-api$MIN_API"   # per API level: SDL2 caches what the libc of that level has
cmake -S "$REPO" -B "$B" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$ABI" -DANDROID_PLATFORM="android-$MIN_API" \
    -DCMAKE_BUILD_TYPE=Release -DSDL2_SOURCE_DIR="$SDL_SRC" >/dev/null
cmake --build "$B" -j "$JOBS"
rm -rf "$STAGE"; mkdir -p "$STAGE/jniLibs/$ABI" "$STAGE/assets/game" "$STAGE/res"
cp "$B/libmain.so" "$B/sdl2/libSDL2.so" "$STAGE/jniLibs/$ABI/"
"$STRIP" --strip-unneeded "$STAGE/jniLibs/$ABI/"*.so

# ---- Game files (--embed-game), copied to the app's files folder on the first start of each install ----
if $EMBED; then
    echo "[2/4] staging the game files"
    # Empty files are left out: an APK carries no empty folder, and some extractions write the disc's empty folder
    # media/sounds as an empty file. The game makes that folder itself at start (src/main.c, ensure_empty_dirs).
    (cd "$GAME" && find . -type f ! -empty ! -name '*.json' ! -name '.DS_Store' | while read -r f; do
        mkdir -p "$STAGE/assets/game/game/$(dirname "$f")"
        cp "$f" "$STAGE/assets/game/game/$f"
    done)
    echo "      $(du -sh "$STAGE/assets/game" | cut -f1)"
else
    echo "[2/4] no game files in the APK: the app asks for their folder"
fi

# ---- Launcher icon and TV banner from resources/mvc2.png (sips ships with macOS) ----
ICON="$REPO/resources/mvc2.png"
for d in mdpi:48 hdpi:72 xhdpi:96 xxhdpi:144 xxxhdpi:192; do
    name="${d%%:*}"; px="${d##*:}"
    mkdir -p "$STAGE/res/mipmap-$name"
    sips -s format png -z "$px" "$px" "$ICON" --out "$STAGE/res/mipmap-$name/ic_launcher.png" >/dev/null
done
mkdir -p "$STAGE/res/drawable"
sips -s format png -z 180 180 "$ICON" --out "$WORK/banner-icon.png" >/dev/null
sips -p 180 320 --padColor 091034 "$WORK/banner-icon.png" --out "$STAGE/res/drawable/banner.png" >/dev/null

# ---- Gradle packaging ----
echo "[3/4] packaging the APK"
GRADLE_BIN="${GRADLE:-$WORK/deps/gradle-$GRADLE_VERSION/bin/gradle}"
if [ ! -x "$GRADLE_BIN" ]; then
    curl -fsSL -o "$WORK/deps/gradle.zip" "https://services.gradle.org/distributions/gradle-$GRADLE_VERSION-bin.zip"
    (cd "$WORK/deps" && unzip -q -o gradle.zip)
    GRADLE_BIN="$WORK/deps/gradle-$GRADLE_VERSION/bin/gradle"
fi
echo "sdk.dir=$SDK" > "$REPO/android/local.properties"
(cd "$REPO/android" && "$GRADLE_BIN" --no-daemon -q assembleRelease \
    -PsdlDir="$SDL_SRC" -PstageDir="$STAGE" -PminSdk="$MIN_API" -Pdebuggable="$DEBUGGABLE")
cp "$REPO/android/app/build/outputs/apk/release/app-release.apk" "$WORK/MvC2Recomp.apk"
echo "[4/4] APK: $WORK/MvC2Recomp.apk ($(du -h "$WORK/MvC2Recomp.apk" | cut -f1))"
