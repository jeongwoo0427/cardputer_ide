/* CardputerIDE SDK - IR remote control.
 * Sending uses the Cardputer's IR LED (G44) with a 38 kHz carrier: point the top of the
 * Cardputer at the TV. Receiving needs an IR receiver module (VS1838B, TSOP38238, M5Stack IR
 * Unit...) with OUT on a free pin (G1-G6, G13, G15), VCC on 3.3V or 5V and GND.
 *
 * NEC is the protocol of most cheap remotes: an address (which device) and a command (which
 * key). Raw timings cover everything else: alternating mark (LED on) / space (off) lengths in
 * microseconds, starting with a mark.
 *
 *     ir_send_nec(0x00, 0x45);                     // address 0, command 0x45
 *
 *     ir_receiver_start(1);                        // receiver OUT on G1
 *     uint16_t addr; uint8_t cmd;
 *     if (ir_receive_nec(&addr, &cmd, 1000) == 1) printf("%04x %02x\n", addr, cmd);
 */
#pragma once
#include <stdint.h>
#include "esp_err.h"

/** Send one NEC frame. addr 0-0xFF (sent with its inverse) or 0x100-0xFFFF (extended NEC,
 *  16 bits); cmd 0-0xFF. */
esp_err_t ir_send_nec(uint16_t addr, uint8_t cmd);
/** Send marks and spaces (us), starting with a mark; up to 255 of them. carrier_hz 0 = 38 kHz. */
esp_err_t ir_send_raw(const uint16_t *timings_us, int count, uint32_t carrier_hz);

/** Start the receiver on a pin (one at a time). */
esp_err_t ir_receiver_start(int gpio);
/** Wait up to timeout_ms (-1: no limit) for a frame. 1 = a NEC frame (*addr, *cmd set; addr is
 *  8 bits, or 16 for extended NEC), 2 = NEC repeat code (a key held down), 0 = timeout or a
 *  frame that isn't NEC. */
int ir_receive_nec(uint16_t *addr, uint8_t *cmd, int timeout_ms);
/** Wait for any frame; fills timings_us with marks / spaces (us, starting with a mark) and
 *  returns how many, 0 on timeout. */
int ir_receive_raw(uint16_t *timings_us, int max, int timeout_ms);
/** Stop the receiver (done for you when the app ends). */
void ir_receiver_stop(void);
