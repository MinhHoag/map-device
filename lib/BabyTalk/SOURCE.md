# BabyTalk source

Recovered from the existing local BabyTalk Git repository at commit `25c9a73b1d54a48b649b781572ac37fdad761d80`. The upstream MIT license is included in `LICENSE`.

This subset contains the STT engine, Citrinet preprocessing and vocabulary tables, CTC decoder, keyword scorer, shared SRAM allocator, MMRT runtime, and optimized ESP32-S3 C/assembly kernels. Source files are unchanged; they are flattened into `src` for PlatformIO. `MMRT_S3` and `MMRT_S3_HEAP_BUFFERS` select the S3 kernels and dynamic staging buffers. The portable FFT is used, without the optional esp-dsp dependency.

The trained `.mmrt` weights remain a separate model file. They are not embedded into this library or the application binary.
