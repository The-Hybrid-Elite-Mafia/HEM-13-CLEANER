# Vendored: Hybrid Core 2.0

Source: `https://github.com/The-Hybrid-Elite-Mafia/hybrid-core` (Steven's own repo)
Commit: `48cef9a819f1645c36c91ffb59a36a84cceb6255`
License: GPLv3 (see `LICENSE`; third-party notices in `THIRD-PARTY-NOTICES.txt`)

Rules (from Steven):
- Files are **copied**, not pulled, linked as a submodule, or fetched at build time.
- The files below are **unmodified** byte-for-byte copies of that commit (SHA-256 list below,
  checked against a fresh clone when vendored). HEM-13 code lives in `include/hem13` and `src/`;
  anything HEM-specific is built on top of these headers, never patched into them.
- The original repository is never modified from this project.

What HEM-13 uses from it:
- `hc/core/lockfree.hpp` - TripleBuffer (pattern for `TripleSlot`), SpscRing (param events, AI taps)
- `hc/core/aligned_buffer.hpp`, `hc/core/config.hpp` - AlignedBuffer, AudioBlock, kCacheLine
- `hc/dsp/fft.hpp`, `hc/dsp/stft.hpp` - RealFFT / StftEngine (MCRA noise tracker)
- `hc/dsp/biquad.hpp` - RBJ biquads (DC/HPF/LPF/notch/de-ess detector + shelf, sensors)
- `hc/dsp/dynamics.hpp` - LookaheadLimiter (true-peak brick-wall)
- `hc/dsp/simd.hpp` - ScopedFlushDenormals, dB helpers
- `hc/platform/*`, `src/platform/*` - WASAPI and ASIO output for the Windows standalone
- `hc/io/wav.hpp` - WAV read/write (CLI, standalone export)
- `cmake/asio.cmake`, `tools/fetch-asio-sdk.ps1` - optional ASIO SDK hookup

## SHA-256 of vendored files
```
3972dc9744f6499f0f9b2dbf76696f2ae7ad8af9b23dde66d6af86c9dfb36986  ./LICENSE
1767e36723d1a91f090101b79eadfcdfe2d42418002f472b6c85228c700c01b8  ./THIRD-PARTY-NOTICES.txt
fe3bf9f692da3a2ac71745ec9d9491723894cf29498d73c723717144b15e0eb0  ./cmake/asio.cmake
96a4707d95de507d8d21b12020c67a0f9e27f43e848c9a536a782783572eed85  ./include/hc/core/aligned_buffer.hpp
d667f58a54d5dac18e03ce7b22cb8de147c728383ccda040a5720b6a688b718b  ./include/hc/core/config.hpp
69e0a24c30d9bb92333208248206c36d6dbf9613fed401aa511670cd9f6418fd  ./include/hc/core/lockfree.hpp
4ecc331ac577cfd1d7aacfe87ddec1c0f55ef64f091779f4862829d5ad956db5  ./include/hc/dsp/biquad.hpp
d7d82448b5deb1983b6b2a99acd4ee16a4e56b7bdb3b3e394a9e61e507779169  ./include/hc/dsp/dynamics.hpp
a161599aa3f78e4e40f85f903d4487db2b1fe0126ded27fef11486a78a4a8795  ./include/hc/dsp/fft.hpp
27079730d64ab79ddbc55472296500965d09377759b17921e8389fc197c6c90e  ./include/hc/dsp/simd.hpp
825e9eb20eaab6755198dc115cc3bd8e03492a69fdd29bfcdd3804e83f22340d  ./include/hc/dsp/stft.hpp
4740d25f5a565210aa80a04b54ef2e635efca9dd2e31a066427c52140f5f8913  ./include/hc/io/wav.hpp
0c8e252013439f7c5108b62cc2f86c4f78b23ae0ed658fda0d8f8288df8edf23  ./include/hc/platform/asio_output.hpp
a3a6f7aeddc3bac545002f65b85e40551d0b5b05f595e32ec661065d5f306b4d  ./include/hc/platform/audio_device.hpp
3d8f8a529d3d88932345db098ad3180552ccbf402f95422d13c6b995059ee2a1  ./include/hc/platform/thread_priority.hpp
cca97ce1c06d5075121e87e828ed0a16ccdc07d0fda73454f99f93a4e048a7ec  ./include/hc/platform/wasapi_output.hpp
f3e67e68ed1ecc5dee880bc4600ca19ff3a7d57a3751028726750507e817e6ac  ./src/platform/asio_output.cpp
faff90aa28c2643f73da6d1c9d4e0dea024e8629ffa3e4dc087b137287191af1  ./src/platform/wasapi_output.cpp
6dab86794bf9289c52acbf4fcef6c01f9c87960cb7e6e05d1e0c907eeccc3a80  ./tools/fetch-asio-sdk.ps1
```
