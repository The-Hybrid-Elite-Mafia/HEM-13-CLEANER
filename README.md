# HEM-13-CLEANER — 13-Stem Multi-Analysis Rack
**The Hybrid Elite Mafia** · v0.2.0 · C++23 · zero JUCE · 100 % offline (no network, no telemetry)

13 stereo stems in, each with 8 cleaning engines (DC Block, HPF/LPF, MCRA Noise Tracker,
Gate/Expander, De-Clicker, Dynamic Notch EQ, De-Esser, Brick-Wall Limiter), 5 sensors with
Green/Amber/Red lights, a plain-English advisor, and a master mix. Ships as:

| Target | What |
|---|---|
| `HEM13Cleaner.exe` | Windows standalone: faceplate UI, plays up to 13 WAV stems live (WASAPI shared/exclusive, ASIO when built with the SDK), exports cleaned stems + master |
| `HEM13Cleaner.vst3` | VST3 effect: 13 stereo inputs, master + 13 cleaned-stem outputs, 505 automatable parameters, faceplate editor (Windows) |
| `hem13_cli` | Offline processing, faceplate PNG render, manifest emit/check (all OSes) |

DSP building blocks are vendored, unmodified, from Steven's **Hybrid Core 2.0** (`vendor/hybridcore`, see `VENDORED.md`).

## Build (Windows x64, MSVC — the shipping toolchain)
```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```
* The VST3 SDK (`steinbergmedia/vst3sdk` @ `v3.8.1_build_84`) and stb are fetched by CMake on first configure.
  To use a local SDK checkout: `-DHEM13_VST3_SDK_DIR=C:/path/to/vst3sdk`.
* ASIO (for the Aveek F-5A and other ASIO interfaces): run `vendor/hybridcore/tools/fetch-asio-sdk.ps1`, then add `-DHC_WITH_ASIO=ON`.
  Without it the standalone uses WASAPI (shared or exclusive).
* Plug-in bundle: `build/VST3/Release/HEM13Cleaner.vst3` → copy to `C:\Program Files\Common Files\VST3`.
* Options: `ENABLE_AI_WORKER` (OFF), `HEM13_BUILD_VST3` (ON), `HEM13_BUILD_TESTS` (ON).

Linux (CI / sandbox): same commands with Ninja. Builds core, CLI, VST3 (`.so` bundle), validator and all tests.

## Using it
* **Standalone:** `HEM13Cleaner.exe stem1.wav stem2.wav ...` or *File → Load Stems* (up to 13, name order = strip order).
  Space = play/stop, Home = rewind, **F5 / Ctrl+0 = RESET_ALL_ZERO**, Ctrl+E = export (float32 WAV, latency removed).
  *Audio* menu picks WASAPI shared / exclusive / any installed ASIO driver.
* **Faceplate mouse:** drag a knob up/down (Shift = fine), wheel works too; click switches; double-click or right-click a
  control = back to its zero value; click a stem name to make it the active strip (the centre bay edits the active strip);
  click a preset badge to cycle VOCAL_CLEAN → DRUMS_TIGHT → PAD_DEBLEED → off (Shift-click = Heavy mode, right-click = off).
* **Set files:** `presets/vocal_clean.preset`, `drums_tight.preset`, `pad_debleed.preset` (INI, `[safe]` / `[heavy]`). They are
  embedded at build time from these files, so editing them and rebuilding changes the defaults. User set files load via
  *Rack → Load Set File*. Role clamps keep e.g. the HPF under a kick's fundamental.
* **Plug-in:** route stems to inputs 1–13 (sidechain/aux buses), take the master from output 1 or each cleaned stem from aux outs.
  Host bypass = latency-aligned dry (true bypass). Latency is reported to the host (48 kHz: 707 samples).

## Design notes
* `include/hem13/Manifest.hpp` is the single source of truth (505 params, 150 faceplate slots, 25 sprites);
  `manifest/hem_13_cleaner_manifest.json` is generated from it and checked by ctest.
* Audio thread: no allocation, no locks, no file I/O, no AI calls (verified by the RT-guard test). State moves
  through a cache-line-aligned triple buffer (`RackStateBridge`) plus SPSC rings.
* Fixed PDC: every latency engine is replaced by an equal delay when bypassed, so latency never changes at runtime.
* Zero state = every control at its neutral value; output equals input (nulls at −143 dB).

## Honest limits / interpretations
* **`master.mix` zero = 100 % wet.** With every engine bypassed the wet path *is* the dry signal, so 100 % gives a
  bit-transparent pass. (0 % would also be transparent; 100 % was chosen so engaging an engine is heard immediately.)
* **Host-only parameters:** the faceplate has no sockets for `preset_mode`, `mcra.bypass`, `gate.bypass`, `master.mix`,
  `master.active_stem` as knobs. Mode is set from the preset badge, active stem from the stem names; the rest are host /
  automation parameters. No controls were invented on the panel.
* **Renderer:** a CPU instanced-quad renderer (premultiplied alpha, mip atlas, rotation, meter-fill, text quads) drawn
  into a Win32 window — not a GPU shader. Measured 5.6 ms per frame at 1280×720 on the build machine (30 fps UI).
* The advisor and sensors suggest; they cannot guarantee 100 % removal of noise/bleed (this is said on-screen).
