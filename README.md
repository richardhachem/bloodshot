# Bloodshot: unofficial Windows RTX fork

> [!IMPORTANT]
> **This is not the official Bloodshot.** It is a personal fork by [Richard Hachem](https://github.com/richardhachem). It is not made, supported or
> endorsed by Anomaly, who make Bloodshot and deserve the credit for it.
>
> - **Looking for the official version?** Go to [anomalyco/bloodshot](https://github.com/anomalyco/bloodshot).
> - **What is different here?** 3D rendering is faster and more complete on Windows PCs with an NVIDIA RTX card.
> - **Found a problem in this fork?** Report it here, not to the official project.
>
> The name Bloodshot is used here only to say what this is a fork of.

**Why this fork?** I think Bloodshot is an awesome project. I want to see how far it can go on Windows, and give back to
the people who make it: test results, clear bug reports, and code under the same MIT licence that they are free to use.

[What this fork adds](#what-this-fork-adds) · [Install this fork](#install-this-fork) · [About Bloodshot](#about-bloodshot) · [Example films](docs/films.md) · [Docs](docs/)

## What this fork adds

The official version moves fast, and this fork follows it. Compared with the official version of December 31, 2026 (`a4ad832`):

| | Official version on Windows | This fork |
|---|---|---|
| **RTX ray tracing cores** | Still scenes, without volumes, woven cloth, worn surfaces or fur | Also moving parts, motion blur, volumes, woven cloth, worn surfaces and fur |
| **AI cleanup** (Open Image Denoise) | macOS only | Windows and Linux |
| **Transparent 3D pictures with a real shadow** | No | `film_transparent`, `shadow_catcher` |
| **8K pictures with motion blur** | Refused | Yes, if the card's memory allows |
| **Several graphics cards** | No choice | `BLOODSHOT_GPU`, `bloodshot gpus` |
| **What does this effect cost?** | | `bloodshot cost my_film` |
| **Run a film on another PC** | | `bloodshot package my_film` |
| **Shader preparation** | Left to the driver | Kept on disk, or done ahead of time with `--warm` |

Volumes (`Medium3D`), woven cloth, worn surfaces, one picture per lamp, light beams, cut-out leaves and cleanup on the
graphics card were on this list before. The official version now has its own, and this fork uses it for cloth, worn
surfaces and light groups.

**How much faster?** On an RTX A4000, in full HD, timed just before the last merge (official version `78bab21`):

| | Official version | This fork |
|---|---|---|
| [Celadon](src/examples/flagship/celadon.blood), an example film with motion blur | 0.83 s a picture | **0.55 s**, the same picture (80 dB) |
| A glass ball and a glass pane on a table | 2.4 s | **0.73 s** |
| Smoke in a ball, in the open air | 7.4 s | **0.88 s** |
| Room with plain walls | 0.43 s | **0.27 s** |
| Many lamps | 0.58 s | **0.41 s** |
| Fast motion | 0.57 s | **0.37 s** |
| [Fur](skills/bloodshot/examples/fur_detail.blood), 12,288 hairs | 9.9 s | **0.37 s** |
| Fog and mist | 0.66 s | **0.38 s** |
| Thin wires | 0.15 s | 0.11 s |

Celadon is the time of 11 pictures minus the time of one, divided by ten; fur
is the same with four, smoke with two and 64 samples. The others are scenes of the project's own
[trace_benchmark](src/cli/trace_benchmark.blood) with 64 samples, each version on its default settings. Every
number is the middle one of two to four runs.

A card without ray tracing cores still works: Bloodshot then traces with ordinary shaders, and falls back to the
processor for what a card cannot do.

### Known problems

- Tested on Windows 11 with an RTX A4000 and a T1000. **We have not tested Linux, Macs, or AMD and Intel cards.**
- The first picture of a new kind of scene can take up to 40 seconds, while the driver prepares its shaders.
- Fur that bends while the shutter is open is slow: only hair at rest uses the ray tracing cores. Snow is still drawn by
  the processor.
- On Windows 11, titles in the default font now use Segoe UI Variable, because Blood 0.0.30 does. They look slightly
  different from films rendered before.
- Lamps mirrored in moving glass can wobble slightly after AI cleanup.
- 12 of the project's tests fail on Windows with this fork. The one that is new since the last merge fails the same way on
  the official version.

### Install this fork

There are no ready-made downloads yet, and the installers below give you the official version. Follow
[Windows setup](docs/setup.md#windows-x64-headless), and add the ray tracing cores and AI cleanup. This version needs
Blood 0.0.30: if you already have an older copy, run setup once more with `-Force`.

```powershell
git clone https://github.com/richardhachem/bloodshot
cd bloodshot
.\scripts\windows-setup.ps1 -RayQuery -Oidn
. .\target\win\env.ps1    # in every new PowerShell window, so films find their libraries
.\scripts\bloodshot.cmd build celadon
.\target\celadon.exe --still target\cup.png --at f57
```

### Thanks

- The [Bloodshot](https://github.com/anomalyco/bloodshot) authors at Anomaly, for the whole studio.
- [SmartSpatial](https://github.com/SmartSpatial/bloodshot), bitfrost and dekmaster, for the first version of the ray tracing
  core support, the graphics card grading and denoising, and more.
- [tiwaritarush](https://github.com/tiwaritarush), for the large text fixes on Windows.

Their commits keep their names here. Much of this fork's own code was written with AI (Claude) and checked by automated
tests and by comparing pictures. The licence is the same as the original: [MIT](LICENSE).

---


# About Bloodshot

The rest of this page is the official introduction.

> [!WARNING]
> **Bloodshot is early (`0.1.0`) and will change a lot, with no backward compatibility before `1.0`.**
> It targets Blood `0.0.30`.

Write a film in code instead of clicking through five different apps. Bloodshot
combines 3D modeling, path tracing, simulation, 2D motion graphics, compositing,
editing, and sound mixing in one codebase. Each film compiles to a single ~5 MB
native binary (system frameworks only on macOS, with optional OIDN; `wgpu-native`,
FFmpeg, and system media/font libraries on Linux and Windows), and every frame renders
independently with deterministic output — so you can preview, verify, or split
any frame across machines in any order and get the same pixels and audio.

- **3D modeling & textures.** Build meshes in code with lathes, sweeps, lofts, splines,
  subdivision, and parallel sparse SDF sculpting and booleans (up to `1024³`). Bake 16-bit
  procedural PBR textures and HDR environments directly in Blood, or import and export glTF/GLB.
- **Path tracing & shading.** Hardware-accelerated MetalRT on Apple Silicon (plus headless
  Linux CPU/WGSL) with OpenPBR materials, dispersion, subsurface scattering, wetness, hair
  fibers, physical cameras (depth of field and shutter motion blur), AgX/OCIO film-stock
  grading, and optional Open Image Denoise.
- **Simulation & FX.** Fluids, splashes, shallow water and wet films, fire and smoke plumes,
  cloth, soft and rigid bodies, fracture, hair grooming and dynamics, procedural trees and
  foliage, particles, electrical arcs, and character rigging with lip-sync visemes.
- **2D motion & compositing.** Kinetic typography, isolated layers, masks, mattes,
  planar and point tracking, custom GPU shaders, and linear EXR plates.
- **Editing & delivery.** Multi-track timeline and `project` CLI with cuts, speed ramps,
  LUTs, and H.264, HEVC, ProRes, and EXR export.
- **Sound & mastering.** Keep picture and sound on one beat grid. Synthesize foley and music,
  trigger sample kits, duck music under dialogue, and master to a BS.1770-4 loudness target.
- **Built for fast iteration and agents.** Check every frame on the CPU in milliseconds for
  clipping, overlaps, and pops before rendering. Inspect any pixel with `--pick`, search the
  API with `catalog`, measure renders with `measure` and `qa`, and adjust typed parameters
  with `--set` without recompiling.

## Install

> [!IMPORTANT]
> These installers give you the official Bloodshot. For this fork, see [Install this fork](#install-this-fork).

Bloodshot ships standalone CLI builds for **macOS arm64** and **Linux x86_64** from
[Anomaly Releases](https://anoma.ly/release/bloodshot/cli/stable.json). Pick whichever
install method fits your machine.

### Install script

Works on macOS arm64 and Linux x86_64:

```sh
curl -fsSL https://anoma.ly/release/bloodshot/cli/stable/install | sh
```

The installer verifies the macOS code signature or the Linux ed25519 signature, installs
`bloodshot` to `~/.local/bin`, and writes an `install.json` receipt. Use
`BLOODSHOT_INSTALL_CHANNEL=dev` for the dev channel or `BLOODSHOT_INSTALL_DIR` to change
the install directory. `bloodshot update` updates direct installs from the channel they
were installed from.

### Homebrew

macOS (Apple Silicon) and Linux x86_64:

```sh
brew install anomalyco/tap/bloodshot
```

Upgrade with `brew upgrade anomalyco/tap/bloodshot`.

### Arch Linux (AUR)

```sh
yay -S bloodshot-bin
```

Or use any other AUR helper; the package is `bloodshot-bin`.

### Build from source

For development, custom builds, or Windows x64 (experimental):

- **macOS 15+ with Apple Silicon:** install the latest Xcode Command Line Tools.
- **Linux x86_64:** install the packages listed in [Setup](docs/setup.md#linux-headless).
- **Windows x64:** see the experimental [Windows setup](docs/setup.md#windows-x64-headless).

Then run:

```sh
./scripts/bloodshot setup
./scripts/bloodshot build celadon
./target/celadon --still target/cup.png --at f57
```

This builds [Celadon](src/examples/flagship/celadon.blood) — a 193-line 3D path-traced
study of a turned ceramic cup with depth of field, live `--set` parameters, and GLB
export — and renders a single 1080p frame to `target/cup.png`. Run
`./scripts/bloodshot render celadon` for the full 2-second 1080p60 film, or
`./scripts/bloodshot render copper_relay` for a minimal 2.5-second 2D-and-audio starter
([Copper Relay](src/examples/flagship/copper_relay.blood)). See the
[first-film guide](skills/bloodshot/references/first-film.md) to write your own.

[Setup](docs/setup.md) installs the pinned Blood toolchain ([scripts/BLOOD_SHA](scripts/BLOOD_SHA))
locally via [install-toolchain.sh](scripts/install-toolchain.sh) for `macos-arm64`,
`linux-x86_64`, and `linux-arm64`. To build the standalone CLI locally, see the
[standalone CLI section](docs/setup.md#standalone-cli-macos-arm64-and-linux-x86_64).

## Model and light in 3D

From [Celadon](src/examples/flagship/celadon.blood), assign an OpenPBR ceramic glaze
to a revolved cup mesh and place it in the scene:

```blood
let clay = bloodshot.Material3D {
    albedo: v(0.219, 0.415, 0.36), roughness: 0.4, base_ior: 1.46
    clearcoat: 0.36, coat_roughness: table.settings.glaze, coat_ior: 1.49
}
s.instance(table.bowl, bloodshot.Transform3D {}, clay)
```

Change a parameter and re-render a still without recompiling:

```sh
./target/celadon --still target/cup.png --at f57 --set glaze=0.4 --set key_width=4.8
```

## Picture and sound on one clock

In [Copper Relay](skills/bloodshot/examples/copper_relay.blood), the same beat triggers
a sound and fades the lamp on over 64 ms:

```blood
fn brightness(t_ns: u64) -> f32 {
    let grid = bloodshot.BeatGrid.new(120.0)
    let contact = grid.beat_ns(3)
    bloodshot.ramp(t_ns, contact, bloodshot.ms(64))
}
```

[Filmmaking guide](skills/bloodshot/SKILL.md) · [Architecture](ARCHITECTURE.md) · [Glossary](docs/GLOSSARY.md) · [Style](docs/style.md) · [Contributing](AGENTS.md)

Bloodshot is [MIT licensed](LICENSE). [Report security issues privately](.github/SECURITY.md).