/* Messenger packets over ESP-NOW and the voice codec (msg_proto.c, plain C). */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MSG_RATE        8000        /* voice: 8 kHz */
#define MSG_VOICE_N     400         /* samples a packet: 50 ms */
#define MSG_NAME_MAX    12
#define MSG_TEXT_MAX    200

enum { MSG_HELLO = 1, MSG_TEXT, MSG_VOICE, MSG_VOICE_END };

/* on the air: "CM", version, type, room hash, sender name, message id, sequence, payload */
typedef struct __attribute__((packed)) {
    char magic[2];
    uint8_t version;
    uint8_t type;
    uint16_t room;
    char name[MSG_NAME_MAX];
    uint32_t id;
    uint16_t seq;
} msg_head_t;

typedef struct __attribute__((packed)) {
    int16_t pred;               /* ADPCM state at the start of the packet: each one stands alone */
    uint8_t index;
    uint8_t pad;
    uint8_t data[MSG_VOICE_N / 2];
} msg_voice_t;

#define MSG_MAX_PACKET (sizeof(msg_head_t) + sizeof(msg_voice_t))   /* fits ESP-NOW's 250 */

uint16_t msg_room_hash(const char *room);
/** Build a packet; returns its length. */
size_t msg_build(uint8_t *out, int type, const char *room, const char *name, uint32_t id, uint16_t seq,
                 const void *payload, size_t len);
/** Check a received packet: false if it isn't a Messenger packet (or not this version). */
bool msg_parse(const uint8_t *in, size_t len, msg_head_t *head, const uint8_t **payload, size_t *plen);

typedef struct {
    int16_t pred;
    int8_t index;
} adpcm_state_t;

/** n samples -> n/2 bytes (IMA ADPCM, low nibble first); the state carries on. */
void adpcm_encode(adpcm_state_t *st, const int16_t *in, int n, uint8_t *out);
void adpcm_decode(adpcm_state_t *st, const uint8_t *in, int n, int16_t *out);
