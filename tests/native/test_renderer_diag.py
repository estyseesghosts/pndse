#!/usr/bin/env python3
"""Host tests for renderer reporting: bounded [probe] construction and the
captured-snapshot formatter. The real renderer_diag.c is compiled against a
stub kj_log; no renderer state or GPU queue is involved.
"""

import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

HARNESS = r'''
#include "renderer_diag_internal.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define LOG_CAPACITY 65536u
static char s_log[LOG_CAPACITY];
static size_t s_log_len;
void kj_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(s_log + s_log_len, LOG_CAPACITY - s_log_len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        s_log_len += (size_t)n;
        if (s_log_len >= LOG_CAPACITY) {
            s_log_len = LOG_CAPACITY - 1u;
        }
    }
    s_log[s_log_len++] = '\n';
    s_log[s_log_len] = '\0';
}
static unsigned count(const char *tag) {
    unsigned n = 0;
    for (const char *p = s_log; (p = strstr(p, tag)) != NULL; p += strlen(tag)) {
        ++n;
    }
    return n;
}
static void clear_log(void) {
    s_log_len = 0;
    s_log[0] = '\0';
}

static void fill(renderer_diag *d, uint64_t tick, uint32_t call) {
    memset(d, 0, sizeof(*d));
    d->game_frames = 600u;
    d->us = 1e-6;
    d->frame_first = 1u;
    d->frame_last = 600u;
    d->window_first_game = 1u;
    d->game_frame = 600u;
    for (unsigned i = 0; i < KJ_PROBE_SLOTS; ++i) {
        d->probe_ticks[i] = tick;
        d->probe_calls[i] = call;
    }
}

static void test_probe(void) {
    renderer_diag d;
    char line[KJ_RENDERER_PROBE_BYTES];

    fill(&d, 0u, 0u);
    memset(line, 0xA5, sizeof(line));
    int n = renderer_format_probe(line, sizeof(line), &d);
    assert(n > 0 && (size_t)n < sizeof(line));
    assert(strncmp(line, "[probe] per game frame:", 23) == 0);
    assert(strstr(line, " 0: 0/0us") != NULL);
    assert(line[sizeof(line) - 1u] == (char)0xA5); /* out of range bytes untouched */

    fill(&d, 1200u, 2400u);
    n = renderer_format_probe(line, sizeof(line), &d);
    assert(n > 0 && (size_t)n < sizeof(line));
    assert(strstr(line, " 0: 0/4us") != NULL); /* 1200 * 1e-6 -> "%.0f" = 0 */
    assert(strstr(line, " 10: 0/4us") != NULL);

    fill(&d, UINT64_MAX, UINT32_MAX);
    n = renderer_format_probe(line, sizeof(line), &d);
    /* Extreme values truncate the bounded line; it must stay NUL-terminated
     * and marked, never run past the buffer. */
    assert(n >= (int)sizeof(line));
    assert(strlen(line) < sizeof(line));
    assert(strstr(line, "...") != NULL);
    assert(strncmp(line, "[probe] per game frame:", 23) == 0);

    /* Forced truncation: no pointer past the buffer, marker present. */
    fill(&d, 1u, 1u);
    memset(line, 0xA5, sizeof(line));
    n = renderer_format_probe(line, 24u, &d);
    assert(n >= 24);
    assert(line[23] == '\0');
    assert(strstr(line, "...") != NULL);
    assert(line[24] == (char)0xA5);
    assert(renderer_format_probe(line, 0u, &d) == 0);

    /* Zero denominator never divides by zero. */
    fill(&d, 7u, 7u);
    d.game_frames = 0u;
    assert(renderer_format_probe(line, sizeof(line), &d) > 0);
    puts("PASS renderer diag: bounded probe formatting, truncation and extremes");
}

static void test_log(void) {
    renderer_diag d;
    const char *labels[] = {"[scene]", "[gpu]", "[ds]", "[probe]", "[pace]", "[wide]", "[gputime]"};

    for (unsigned variant = 0; variant < 3u; ++variant) {
        clear_log();
        fill(&d, 0u, 0u);
        if (variant == 1u) {
            d.timer_sync_ticks = 1000u;
            d.dl_bytes = 4096u;
            d.palette_bytes_compared = 2048u;
            d.completed_queues = 600u;
            d.draw_ms_sum = 3.0;
            d.draw_ms_max = 0.02;
            d.cmdbuf_use = 42.0;
            d.perflog_valid = true;
        } else if (variant == 2u) {
            fill(&d, UINT64_MAX, UINT32_MAX);
            d.timer_sync_ticks = UINT64_MAX;
            d.dl_bytes = UINT32_MAX;
            d.wide_key_ticks = UINT64_MAX;
            d.palette_bytes_compared = UINT32_MAX;
        }
        renderer_diag_log(&d);
        for (unsigned i = 0; i < sizeof(labels) / sizeof(*labels); ++i) {
            assert(strstr(s_log, labels[i]) != NULL);
        }
        assert(count("[gpu]") == 2u);
        assert(count("[ds]") == 2u);
        assert(strlen(s_log) < LOG_CAPACITY);
    }
    puts("PASS renderer diag: all required labels with zero, ordinary and maximum values");
}

int main(void) {
    test_probe();
    test_log();
    puts("PASS renderer diagnostics: all cases");
    return 0;
}
'''

LIBRARY = "void kj_log(const char *fmt, ...);\n"


def main():
    cc = os.environ.get("CC", "gcc")
    with tempfile.TemporaryDirectory(prefix="pndse-renderdiag-") as tmp:
        tmp = Path(tmp)
        stubdir = tmp / "diagnostics"
        stubdir.mkdir()
        (stubdir / "log.h").write_text(LIBRARY, encoding="utf-8")
        harness = tmp / "renderer_diag_test.c"
        harness.write_text(HARNESS, encoding="utf-8")
        exe = tmp / "renderer_diag_test.exe"
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-I", str(tmp),
                        "-I", str(ROOT / "src"), "-I", str(ROOT / "src/graphics"),
                        harness.as_posix(),
                        (ROOT / "src/graphics/renderer_diag.c").as_posix(),
                        "-o", exe.as_posix()], check=True)
        subprocess.run([exe.as_posix()], check=True)


if __name__ == "__main__":
    main()
