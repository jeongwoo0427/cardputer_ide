/* minimp3 (https://github.com/lieff/minimp3, CC0): the decoder, MP3 only (no MP1/MP2) */
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "minimp3.h"

/*
 * CardputerIDE: find the first frame and read its header, without decoding (decoding needs
 * ~16 KB of stack, see mp3dec_decode_frame; this needs almost none). Returns the frame's
 * offset in buf, or -1.
 */
#include "minimp3_probe.h"

int mp3_probe(const uint8_t *buf, int len, int *hz, int *channels, int *kbps)
{
    int free_format = 0, frame_bytes = 0;
    int at = mp3d_find_frame(buf, len, &free_format, &frame_bytes);
    if (!frame_bytes || at + HDR_SIZE > len) {
        return -1;
    }
    const uint8_t *h = buf + at;
    *hz = (int)hdr_sample_rate_hz(h);
    *channels = HDR_IS_MONO(h) ? 1 : 2;
    *kbps = (int)hdr_bitrate_kbps(h);
    return at;
}
