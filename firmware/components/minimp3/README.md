# minimp3

`include/minimp3.h` is [minimp3](https://github.com/lieff/minimp3) by lieff (commit 0dd168c), unchanged (CC0 1.0, see `LICENSE`). `minimp3.c` builds the decoder with MP3 only and no SIMD, and adds `mp3_probe()` (`include/minimp3_probe.h`): the first frame's header without decoding, which would need ~16 KB of stack. Used by the Music app (`firmware/main/music_dec.c`).
