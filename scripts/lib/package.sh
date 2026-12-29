# shellcheck shell=bash
# `bloodshot package`: a folder with a film and everything it needs on another Windows PC.
# Sourced by scripts/bloodshot.

package_usage() {
  cat <<'USAGE'
usage: bloodshot package <example> [dir] [--asset PATH]...

Build a film and put it in a new folder (default target/package/<example>) with its DLLs, FFmpeg,
licences and assets, and Open Image Denoise when target/oidn has it. Copy the folder to another Windows 10 or 11 x64 PC and run the film from
inside it; that PC needs only a graphics driver.

The files and folders that the film's own source names are copied. Pass --asset for each path in
the checkout that it finds another way, such as a material pack.
USAGE
}

# The paths in the film's string literals that exist in the checkout. For "assets/a/$name.png",
# the folder. SampleKit.load_default reads assets/sfx.
film_assets() {
  local text path
  while IFS= read -r text; do
    path="${text#\"}"
    path="${path%\"}"
    if [[ "$path" == *'$'* ]]; then
      path="${path%%\$*}"
      [[ "$path" == */* ]] || continue
      path="${path%/*}"
    fi
    case "$path" in
      ""|/*|.|..|../*|*/..|*/../*|*:*|*\\*|target|target/*) continue ;;
      */*) if [[ -e "$ROOT/$path" ]]; then printf '%s\n' "$path"; fi ;;
    esac
  done < <(grep -rhoE '"[^"]+"' --include='*.blood' "$1" || true)
  if grep -rqF 'SampleKit.load_default(' --include='*.blood' "$1"; then echo assets/sfx; fi
}

# The Visual C++ runtime that may be redistributed, beside the compiler named in LIB.
vc_runtime_dir() {
  local dirs dir found="" candidate
  IFS=';' read -r -a dirs <<< "${LIB:-}"
  for dir in ${dirs[@]+"${dirs[@]}"}; do
    dir="$(cygpath -u "$dir")"
    [[ "$dir" == */VC/Tools/MSVC/* ]] || continue
    for candidate in "${dir%/Tools/MSVC/*}"/Redist/MSVC/*/x64/Microsoft.VC*.CRT; do
      if [[ -f "$candidate/vcruntime140.dll" ]]; then found="$candidate"; fi
    done
    [[ -z "$found" ]] || break
  done
  printf '%s\n' "$found"
}

run_package() {
  local film="" out="" asset path runtime glslc bin="$ROOT/target/win/bin" share="$ROOT/target/win/share"
  local -a assets=()
  while [[ $# -gt 0 ]]; do
    case "$1" in
      -h|--help) package_usage; exit 0 ;;
      --asset)
        [[ $# -ge 2 ]] || { package_usage >&2; exit 2; }
        assets+=("$2"); shift ;;
      -*) echo "bloodshot package: unknown flag '$1'" >&2; exit 2 ;;
      *)
        if [[ -z "$film" ]]; then film="$1"
        elif [[ -z "$out" ]]; then out="$(caller_path "$1")"
        else package_usage >&2; exit 2; fi ;;
    esac
    shift
  done
  [[ -n "$film" ]] || { package_usage >&2; exit 2; }
  if [[ $WINDOWS != 1 ]]; then
    echo "bloodshot package: Windows only" >&2
    exit 2
  fi
  build_if_needed "$film"
  out="${out:-$ROOT/target/package/$EXAMPLE_NAME}"
  if [[ -e "$out" ]]; then
    echo "bloodshot package: $out exists; remove it or name another folder" >&2
    exit 1
  fi
  for path in "$bin/wgpu_native.dll" "$bin/ffmpeg.exe" "$bin/ffprobe.exe"; do
    [[ -f "$path" ]] || { echo "bloodshot package: missing $path (run scripts/windows-setup.ps1)" >&2; exit 1; }
  done
  runtime="$(vc_runtime_dir)"
  if [[ -z "$runtime" ]]; then
    echo "bloodshot package: no Visual C++ runtime under VC/Redist; add the C++ Redistributable in the Visual Studio Installer" >&2
    exit 1
  fi
  while IFS= read -r path; do
    if [[ -n "$path" ]]; then assets+=("$path"); fi
  done < <(film_assets "${EXAMPLE_DIR:-$EXAMPLE_FILE}" | LC_ALL=C sort -u)
  for asset in ${assets[@]+"${assets[@]}"}; do
    case "$asset" in
      /*|*:*|*\\*|..|../*|*/..|*/../*)
        echo "bloodshot package: --asset '$asset' must be a path from the checkout's root" >&2; exit 2 ;;
    esac
    [[ -e "$ROOT/$asset" ]] || { echo "bloodshot package: no $asset in this checkout" >&2; exit 1; }
  done

  mkdir -p "$(dirname "$out")"
  PACKAGE_STAGE="$(mktemp -d "$(dirname "$out")/.package.XXXXXX")"
  trap 'rm -rf "$PACKAGE_STAGE"' EXIT
  cp "$EXAMPLE_BIN" "$bin"/*.dll "$bin/ffmpeg.exe" "$bin/ffprobe.exe" "$PACKAGE_STAGE/"
  cp "$runtime"/vcruntime140*.dll "$PACKAGE_STAGE/"
  cp "$ROOT/LICENSE" "$ROOT/THIRD-PARTY-NOTICES.md" "$share/FFmpeg-LICENSE.txt" "$PACKAGE_STAGE/"
  if [[ -f "$ROOT/target/oidn/OpenImageDenoise.dll" ]]; then
    mkdir "$PACKAGE_STAGE/oidn"
    cp "$ROOT/target/oidn"/*.dll "$ROOT/target/oidn"/*.txt "$PACKAGE_STAGE/oidn/"
  fi
  glslc="$(command -v glslc.exe || true)"
  if [[ -n "$glslc" ]]; then cp "$glslc" "$PACKAGE_STAGE/"; fi
  for asset in ${assets[@]+"${assets[@]}"}; do
    mkdir -p "$PACKAGE_STAGE/$(dirname "$asset")"
    cp -R "$ROOT/$asset" "$PACKAGE_STAGE/$(dirname "$asset")/"
  done
  mv "$PACKAGE_STAGE" "$out"
  trap - EXIT

  echo "Packaged $EXAMPLE_NAME in $out ($(du -sh "$out" | cut -f1))"
  for asset in ${assets[@]+"${assets[@]}"}; do echo "  asset $asset"; done
  if [[ -z "$glslc" ]]; then echo "  no glslc.exe on PATH: a film with custom shaders needs it in the folder"; fi
  if [[ "$(cat "$share/ffmpeg-flavor.txt" 2>/dev/null)" == *gpl* && "$(cat "$share/ffmpeg-flavor.txt")" != *lgpl* ]]; then
    echo "  FFmpeg is the GPL build: its terms apply if you share this folder (setup's -FfmpegLicense lgpl avoids that)"
  fi
}
