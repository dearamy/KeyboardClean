#!/bin/bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

universal=0
debug=0
release_sign="${KEYBOARDCLEAN_RELEASE:-0}"
for arg in "$@"; do
    case "$arg" in
        --debug) debug=1 ;;
        --universal) universal=1 ;;
        --release)
            universal=1
            release_sign=1
            ;;
        -h|--help)
            cat <<'EOF'
Usage: ./build.sh [--debug] [--universal] [--release]

  --debug      Build a fast incremental Debug binary (ideal for local dev iteration).
  --universal  Build a Universal Binary (arm64 + x86_64).
  --release    Build Universal Release Binary signed with Developer ID Application,
               Hardened Runtime (--options runtime), and secure timestamp.

Environment variables:
  KEYBOARDCLEAN_SIGN_IDENTITY     Signing identity (falls back to .keyboardclean-signing-identity or "-").
  KEYBOARDCLEAN_CODESIGN_TIMEOUT  Seconds before codesign fails fast (default: 30 local, 60 --release; 0 disables).
EOF
            exit 0
            ;;
        *)
            printf 'Unknown option: %s\n' "$arg" >&2
            exit 1
            ;;
    esac
done

if [[ "$debug" == "1" && "$release_sign" == "1" ]]; then
    printf 'error: --debug cannot be combined with --release / KEYBOARDCLEAN_RELEASE=1.\n' >&2
    exit 1
fi

signing_identity="${KEYBOARDCLEAN_SIGN_IDENTITY:-}"
if [[ "$release_sign" == "1" ]]; then
    if [[ -z "$signing_identity" ]]; then
        signing_identity="$(security find-identity -v -p codesigning 2>/dev/null \
            | sed -n 's/^[[:space:]]*[0-9]*)[[:space:]]*\([0-9A-F]\{40\}\)[[:space:]]*"Developer ID Application:.*$/\1/p' \
            | head -n 1)"
    fi
    if [[ -z "$signing_identity" || "$signing_identity" == "-" ]]; then
        cat >&2 <<'EOF'
error: --release requires a Developer ID Application signing identity.
Install a "Developer ID Application" certificate in your Keychain or set KEYBOARDCLEAN_SIGN_IDENTITY.
EOF
        exit 1
    fi
elif [[ -z "$signing_identity" && -r .keyboardclean-signing-identity ]]; then
    signing_identity="$(tr -d '[:space:]' < .keyboardclean-signing-identity)"
fi

config="release"
if [[ "$debug" == "1" ]]; then
    config="debug"
fi

# Isolate SwiftPM scratch paths per configuration/arch so `swift test` (debug)
# and `./build.sh` (release / universal) do not invalidate each other's build cache.
build_args=(--configuration "$config")
scratch_dir="$PWD/.build"
if [[ "$config" == "release" && "$universal" == "1" ]]; then
    scratch_dir="$PWD/.build/release-universal-spm"
    build_args+=(--scratch-path "$scratch_dir" --arch arm64 --arch x86_64)
elif [[ "$config" == "release" ]]; then
    scratch_dir="$PWD/.build/release-spm"
    build_args+=(--scratch-path "$scratch_dir")
elif [[ "$universal" == "1" ]]; then
    scratch_dir="$PWD/.build/debug-universal-spm"
    build_args+=(--scratch-path "$scratch_dir" --arch arm64 --arch x86_64)
fi

swift build "${build_args[@]}"

swift_bin="$(xcrun --find swift 2>/dev/null || command -v swift)"
swift_mtime="$(stat -f '%m' "$swift_bin" 2>/dev/null || echo 0)"
bin_cache_key="${PWD}|${swift_bin}|${swift_mtime}|${build_args[*]}"
bin_cache_file="$scratch_dir/.bin-path-${config}-u${universal}.cache"
bin_dir=""
if [[ -r "$bin_cache_file" ]]; then
    cached_key="$(sed -n '1p' "$bin_cache_file")"
    cached_dir="$(sed -n '2p' "$bin_cache_file")"
    if [[ "$cached_key" == "$bin_cache_key" && -n "$cached_dir" && -x "$cached_dir/KeyboardClean" ]]; then
        bin_dir="$cached_dir"
    fi
fi
if [[ -z "$bin_dir" ]]; then
    bin_dir="$(swift build "${build_args[@]}" --show-bin-path)"
    mkdir -p "$scratch_dir"
    printf '%s\n%s\n' "$bin_cache_key" "$bin_dir" > "$bin_cache_file"
fi

app="$PWD/dist/KeyboardClean.app"
staging="$(mktemp -d "$PWD/.build/keyboardclean.XXXXXX")"
cleanup() { rm -rf -- "${staging:-}"; }
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

bundle="$staging/KeyboardClean.app"
mkdir -p "$bundle/Contents/MacOS" "$bundle/Contents/Resources" "$PWD/dist"
install -m 755 "$bin_dir/KeyboardClean" "$bundle/Contents/MacOS/KeyboardClean"
install -m 644 Info.plist "$bundle/Contents/Info.plist"
install -m 644 assets/icon/AppIcon.icns "$bundle/Contents/Resources/AppIcon.icns"
install -m 644 assets/icon/AppIconLocked.icns "$bundle/Contents/Resources/AppIconLocked.icns"
plutil -lint "$bundle/Contents/Info.plist"

run_codesign() {
    local timeout_sec="$1"
    shift
    if [[ "$timeout_sec" =~ ^[0-9]+$ ]] && (( timeout_sec > 0 )) && command -v python3 >/dev/null 2>&1; then
        set +e
        python3 - "$timeout_sec" "$@" <<'PY'
import subprocess, sys
timeout = int(sys.argv[1])
cmd = sys.argv[2:]
try:
    res = subprocess.run(cmd, timeout=timeout)
    sys.exit(res.returncode)
except subprocess.TimeoutExpired:
    sys.exit(124)
PY
        local status=$?
        set -e
        if [[ "$status" -eq 124 ]]; then
            cat >&2 <<EOF
error: codesign timed out after ${timeout_sec}s.
Common causes on macOS:
  1. Keychain authorization dialog (SecurityAgent) is waiting for GUI approval:
     Open Keychain Access -> your signing certificate private key -> Access Control
     -> allow codesign ("Always Allow"), or pass KEYBOARDCLEAN_SIGN_IDENTITY="-" for ad-hoc local builds.
  2. Network stall contacting Apple's timestamp server (--release / --timestamp):
     Use local ./build.sh or ./build.sh --debug for dev iteration, or raise KEYBOARDCLEAN_CODESIGN_TIMEOUT.
EOF
            exit 124
        fi
        return "$status"
    fi
    "$@"
}

if [[ "$release_sign" == "1" ]]; then
    codesign_timeout="${KEYBOARDCLEAN_CODESIGN_TIMEOUT:-60}"
    run_codesign "$codesign_timeout" codesign --force --sign "$signing_identity" --options runtime --timestamp "$bundle"
else
    codesign_timeout="${KEYBOARDCLEAN_CODESIGN_TIMEOUT:-30}"
    run_codesign "$codesign_timeout" codesign --force --sign "${signing_identity:--}" --timestamp=none "$bundle"
fi
codesign --verify --deep --strict "$bundle"

rm -rf -- "$app"
mv -- "$bundle" "$app"
printf 'Built %s\n' "$app"
