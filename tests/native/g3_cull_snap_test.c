/* dl_cull_snap_mask must not read a parameter word for zero-param opcodes.
 *
 * The final event is a zero-parameter END whose recorded offset is one past
 * the last word of the display list. Its words[] slot lies in a PROT_NONE
 * guard page: without the param_count(op) != 0 guard the scanner faults.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include SOURCE

unsigned char NitroPort_IoReg[0x1000];
#ifndef HGSS_PROFILE_OFF
static uint64_t mock_tick;
uint64_t svcGetSystemTick(void) {
    return ++mock_tick;
}
#endif
void NitroPort_Log(const char *fmt, ...) {
    (void)fmt;
}

int main(void) {
    const long page = sysconf(_SC_PAGESIZE);
    assert(page > 0);
    uint8_t *map = mmap(NULL, (size_t)page * 2, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(map != MAP_FAILED);
    assert(mprotect(map + page, (size_t)page, PROT_NONE) == 0);
    uint32_t *words = (uint32_t *)(map + page - sizeof(uint32_t));
    words[0] = 0x41u; /* the list's last word is a zero-parameter END op */

    uint32_t events[3];
    dl_entry e;
    memset(&e, 0, sizeof(e));
    e.events = events;
    e.nevents = 1;
    /* END is a state event at offset 1: one word past the display list. */
    events[0] = (0x41u << 20) | 1u;
    uint32_t mask = 0, commands = 0;
    assert(dl_cull_snap_mask(&e, words, &mask, &commands));
    assert(mask == PS_BEGIN && commands == 1u);

    /* Parameter-bearing ops must still read their parameter word. */
    const uint32_t params[] = {0x30u, 0x80009234u, 0x33u, 0x80000000u, 0x41u};
    memset(&e, 0, sizeof(e));
    e.events = events;
    e.nevents = 3;
    events[0] = (0x30u << 20) | 1u;
    events[1] = (0x33u << 20) | 3u;
    events[2] = (0x41u << 20) | 5u; /* one past params[] */
    assert(dl_cull_snap_mask(&e, params, &mask, &commands));
    assert(commands == 3u && (mask & PS_COLOR) != 0u && (mask & (PS_LCOL << 2)) != 0u);

    assert(munmap(map, (size_t)page * 2) == 0);
    printf("PASS cull snap: zero-param opcode does not read past the list\n");
    return 0;
}
