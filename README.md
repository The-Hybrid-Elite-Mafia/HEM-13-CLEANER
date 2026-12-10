# HEM-13-CLEANER Standalone · 0.1.0

An isolated C++23 desktop source project for the Hybrid Elite Mafia. This bundle is **not an installer or a verified Windows binary**. No files in HybridCore or any other existing repository are modified or needed. There are no remotes, paid SDKs, cloud inference, accounts, or network dependencies. The optional manual CI workflow is included as source only. Nothing was pushed or dispatched.

## Build on Windows x64

CMake 3.24+ and a recent C++23 compiler with the Windows SDK are required. If the machine lacks a toolchain, run this from an administrator terminal (free Build Tools, subject to Microsoft's license terms):

```powershell
winget install --exact --id Microsoft.VisualStudio.2022.BuildTools --override "--passive --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
```

See [Microsoft's command-line installation documentation](https://learn.microsoft.com/en-us/visualstudio/install/use-command-line-parameters-to-install-visual-studio?view=vs-2022) and [workload IDs](https://learn.microsoft.com/en-us/visualstudio/install/workload-component-id-vs-build-tools?view=vs-2022). This project does not install anything automatically. After installation reopen the terminal:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DENABLE_AI_WORKER=OFF -DBUILD_TESTING=ON
cmake --build build --config Release --parallel 2
ctest --test-dir build -C Release --output-on-failure
.\build\Release\hem13_cleaner.exe
```

Keep the adjacent assets folder when moving the GUI executable. Windows uses its built-in GDI+ textured transforms to seat PNG sprites, not OpenGL/ImGui or pre-baked controls. Windows compilation, UI interactions and device playback have not been verified on the user's PC. No ASIO/WASAPI-exclusive or VST3 target is provided in this standalone package.

## Operating the GUI

- Click the upper slot in strips 01–13 to choose a WAV. Right-click clears it. Click a strip's meter to select it.
- Knobs update the selected strip or master as marked. Drag vertically, scroll to trim, or right-click a knob to restore neutral. Click lower badges to cycle Neutral / Vocal / Repair for that strip. A selected preset never changes another stem.
- F1 resets all settings and meters but keeps loaded paths. F2 exports a stereo 32-bit float WAV. F3 analyzes on a worker and updates the five sensors, meters and advisor. F4 renders then auditions up to 40 seconds through the Windows default output; Esc cancels/stops. Audition uses a protective peak cap and PCM16; export does not normalize. Controls apply to the next render, not an already-running audition. The GUI refuses to overwrite an existing export.
- Input: standard mono or stereo RIFF WAV PCM 8/16/24/32-bit or float32, all at the same sample rate, 32–192 kHz. Mono duplicates to L/R. Tracks are zero-padded to the longest, aligned to sample zero, and never modified on disk. Limit: 16 million frames per track and 64 million input frames combined. No other file formats or resampler are included.

## Offline CLI and smoke test

```text
hem13_cli render --out mix.wav stem01.wav stem02.wav - stem04.wav
hem13_cli render --out clean.wav --stem-set 1:declick.reduction=0.7 --set master.gain=-3 stem01.wav
bash tools/smoke.sh
```

A dash is an empty positional strip. Do not use it when you mean to renumber the following stems. CLI and GUI share the same WAV and DSP path. Cloud GCC verification checks deterministic synthetic fixtures, not your private stems.

## Deliberate baselines and limits

- Neutral means measured unity and no wet cleanup, not zero Hz or an invalid time constant. Trim/Master 0 dB, Solo/Mute/Bypass/A/B/DSP-only inactive, no gain reduction, no meter readings on silence. Two idle mailboxes initialize all three buffers before threads start. A live reset publishes a single neutral epoch and waits for normal ownership turnover instead of overwriting a buffer another thread is reading.
- Render latency is exactly one sample for every stem and dry/wet path; export compensates it. The limiter is sample-peak, per-stem, with a stereo-linked release. It is not a true-peak master limiter; summed output can exceed 0 dBFS. A/B uses the aligned dry path with trim/mute/solo. True Bypass leaves the mute/solo routing intact but removes processing and trim at steady state. DSP-only hides advisor suggestions but still processes audio.
- Noise suppression uses a four-band minimum-controlled recursive estimator. Echo/tail and shimmer sensors are diagnostic estimates, not source-separation or proof of a defect. The advisor offers audition suggestions; it never engages DSP automatically.
- Graphics used: the corrected 13-strip faceplate, unlit parts reference, and a keyed RGBA atlas. `tools/make_layout.py` is the authoring source for `hem_13_cleaner_manifest.json` and `include/hem/layout.hpp`; build and hit-testing use the generated header. `tools/verify_assets.py` is optional artwork QA and requires Pillow. No Pillow or ImageMagick is required to build the program.

See `docs/VERIFICATION.txt` for executed commands/results and `docs/REFERENCE.md` for provenance.
