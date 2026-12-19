/*
 * P3 boot test: this app is SUPPOSED to crash.
 * In native C, writing to a hardware address through a pointer works.
 * In a WebAssembly app it can't: the address is outside the app's memory,
 * so the runtime stops the app ("out of bounds") and the platform keeps
 * running. Use REG_WRITE() instead.
 */
#include <stdio.h>
#include <stdint.h>

int main(int argc, char *argv[])
{
    printf("crash: writing to 0x60004014 through a raw pointer...\n");
    volatile uint32_t *reg = (volatile uint32_t *)0x60004014;
    *reg = 1u << 6;
    printf("crash: you should never see this line\n");
    return 0;
}
