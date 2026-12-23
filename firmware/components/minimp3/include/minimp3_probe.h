/* CardputerIDE's addition to minimp3 (minimp3.c): read the first frame's header only. */
#pragma once
#include <stdint.h>

/** Offset of the first MP3 frame in buf (checked against the frames after it), its sample
 *  rate, channels and bitrate; -1 if there is none. Uses almost no stack. */
int mp3_probe(const uint8_t *buf, int len, int *hz, int *channels, int *kbps);
