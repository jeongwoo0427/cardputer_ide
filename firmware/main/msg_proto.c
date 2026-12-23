/* Messenger packets and IMA ADPCM (see msg_proto.h). */
#include <string.h>
#include "msg_proto.h"

uint16_t msg_room_hash(const char *room)
{
    uint32_t h = 2166136261u;           /* FNV-1a, folded to 16 bits */
    for (; *room; room++) {
        h ^= (uint8_t)*room;
        h *= 16777619u;
    }
    return (uint16_t)(h ^ (h >> 16));
}

size_t msg_build(uint8_t *out, int type, const char *room, const char *name, uint32_t id, uint16_t seq,
                 const void *payload, size_t len)
{
    msg_head_t h = {.magic = {'C', 'M'}, .version = 1, .type = (uint8_t)type, .room = msg_room_hash(room),
                    .id = id, .seq = seq};
    size_t nl = strlen(name);
    memcpy(h.name, name, nl < MSG_NAME_MAX ? nl : MSG_NAME_MAX);   /* not 0-terminated when 12 long */
    memcpy(out, &h, sizeof(h));
    if (len > MSG_MAX_PACKET - sizeof(h)) {
        len = MSG_MAX_PACKET - sizeof(h);
    }
    if (len) {
        memcpy(out + sizeof(h), payload, len);
    }
    return sizeof(h) + len;
}

bool msg_parse(const uint8_t *in, size_t len, msg_head_t *head, const uint8_t **payload, size_t *plen)
{
    if (len < sizeof(msg_head_t)) {
        return false;
    }
    memcpy(head, in, sizeof(*head));
    if (head->magic[0] != 'C' || head->magic[1] != 'M' || head->version != 1 || head->type < MSG_HELLO ||
        head->type > MSG_VOICE_END) {
        return false;
    }
    *payload = in + sizeof(*head);
    *plen = len - sizeof(*head);
    if (head->type == MSG_VOICE && *plen != sizeof(msg_voice_t)) {
        return false;
    }
    return true;
}

static const int16_t STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
    4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
    22385, 24623, 27086, 29794, 32767};
static const int8_t INDEX[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

static int step_one(adpcm_state_t *st, int code)
{
    int step = STEP[st->index];
    int diff = step >> 3;
    if (code & 4) {
        diff += step;
    }
    if (code & 2) {
        diff += step >> 1;
    }
    if (code & 1) {
        diff += step >> 2;
    }
    int p = st->pred + (code & 8 ? -diff : diff);
    st->pred = (int16_t)(p > 32767 ? 32767 : p < -32768 ? -32768 : p);
    int i = st->index + INDEX[code];
    st->index = (int8_t)(i < 0 ? 0 : i > 88 ? 88 : i);
    return st->pred;
}

void adpcm_encode(adpcm_state_t *st, const int16_t *in, int n, uint8_t *out)
{
    for (int i = 0; i < n; i++) {
        int step = STEP[st->index];
        int diff = in[i] - st->pred, code = 0;
        if (diff < 0) {
            code = 8;
            diff = -diff;
        }
        if (diff >= step) {
            code |= 4;
            diff -= step;
        }
        if (diff >= step >> 1) {
            code |= 2;
            diff -= step >> 1;
        }
        if (diff >= step >> 2) {
            code |= 1;
        }
        step_one(st, code);                 /* track what the decoder will have */
        if (i & 1) {
            out[i / 2] |= (uint8_t)(code << 4);
        } else {
            out[i / 2] = (uint8_t)code;
        }
    }
}

void adpcm_decode(adpcm_state_t *st, const uint8_t *in, int n, int16_t *out)
{
    for (int i = 0; i < n; i++) {
        int code = i & 1 ? in[i / 2] >> 4 : in[i / 2] & 15;
        out[i] = (int16_t)step_one(st, code);
    }
}
