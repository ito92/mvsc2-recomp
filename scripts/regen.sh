#!/usr/bin/env bash
# scripts/regen.ps1 for macOS and Linux: translate the game into src/recomp/gen, then apply the post-regen patches
# (scripts/patch_gen.py, which reads the list from patch_gen.ps1). Paths default to the README's layout beside this repo:
#
#   ../tools/xboxrecomp      the toolkit, f0f8a46 + patches/*.patch
#   ../MvsC2/extracted       your extracted game files (default.xbe and data)
#
# Override with XBOXRECOMP_DIR, GAME_DIR and PYTHON (a Python 3 with capstone).
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TOOLKIT="${XBOXRECOMP_DIR:-$REPO/../tools/xboxrecomp}"
GAME="${GAME_DIR:-$REPO/../MvsC2/extracted}"
PY="${PYTHON:-python3}"
case "$PY" in */*) PY="$(cd "$(dirname "$PY")" && pwd)/$(basename "$PY")" ;; esac   # the steps run in the toolkit
XBE="$GAME/default.xbe"
LOGS="$(dirname "$GAME")"
GEN="$REPO/src/recomp/gen"

[ -f "$XBE" ] || { echo "FATAL: $XBE not found (set GAME_DIR)" >&2; exit 1; }
[ -d "$TOOLKIT/tools/recomp" ] || { echo "FATAL: toolkit not found at $TOOLKIT (set XBOXRECOMP_DIR)" >&2; exit 1; }
"$PY" -c "import capstone" 2>/dev/null || { echo "FATAL: $PY has no capstone (pip install capstone, or set PYTHON)" >&2; exit 1; }

step() {
    local name="$1"; shift
    echo "start $name $(date)"
    if ! (cd "$TOOLKIT" && "$@"); then
        echo "FATAL: $name failed (logs in $LOGS)" >&2
        exit 1
    fi
}

mkdir -p "$GEN"
step xbe_parser sh -c "\"$PY\" -m tools.xbe_parser \"$XBE\" --json \"$GAME/default_analysis.json\" > \"$LOGS/xbe_out.txt\" 2>&1"
step disasm sh -c "\"$PY\" -m tools.disasm \"$XBE\" --text-only -v --force --extra-sections D3D,D3DX,XGRPH,DSOUND,XPP \
    --seed-functions \"$REPO/config/seed_functions.json\" > \"$LOGS/disasm_out.txt\" 2> \"$LOGS/disasm_err.txt\""
step func_id sh -c "\"$PY\" -m tools.func_id \"$XBE\" -v > \"$LOGS/funcid_out.txt\" 2>&1"
step abi sh -c "\"$PY\" -m tools.abi_analysis \"$XBE\" -v > \"$LOGS/abi_out.txt\" 2>&1"
step recomp sh -c "\"$PY\" -m tools.recomp \"$XBE\" --all --split 250 --gen-dir \"$GEN\" --game-name \"Marvel vs. Capcom 2\" \
    > \"$LOGS/recomp_out.txt\" 2> \"$LOGS/recomp_err.txt\""
echo "done $(date)"

# Post-generation fixes (the generated code is not in git, so a silently unpatched build would look like a regression).
python3 "$REPO/scripts/patch_gen.py"
