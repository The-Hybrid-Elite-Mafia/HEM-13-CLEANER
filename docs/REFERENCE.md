# Reference and provenance

- Read-only reference: [HybridCore 162a09d](https://github.com/The-Hybrid-Elite-Mafia/HybridCore/tree/162a09d6480c9a5a8f1649366981bdba9a62f9cc): 13-stem rig configuration, SPSC cache-safe ownership pattern, limiter design notes, and split chassis/parts approach. The implementation here is standalone; no source file from HybridCore or other repositories is vendored.
- Artwork supplied/approved in the HEM-13-CLEANER exchange: 13-slot 3D cutout and green-screen parts sheet. Source images are unchanged. The RGBA atlas is derived from the same parts artwork at original 1672 × 941, using chroma-key alpha.
- State: UI owns publishing settings; audio owns publication of meters. Triple-buffer indices exchanged in a lock-free 32-bit atomic. The engine performs no explicit I/O, allocations, locks or AI operations in the sample-processing function; the WAV reader, GUI and convenience session layer are not RT APIs.
- The generated manifest is part of this archive. No existing repository, default branch, build scripts, or settings were changed. No CI run or installer was created.
