#!/usr/bin/env python3
"""Host unit test for the renderer present-wait policy (P5).

Compiles the real renderer_wait_shown() body from src/graphics/renderer.c
against libctru-shaped stubs and exercises the bounded wait. Also audits that
kj_ctr_publish_frame skips building/submitting a picture when a present is
still pending, while keeping the game tick (kj_perf_present_skipped).
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
RENDERER = ROOT / "src/graphics/renderer.c"


def extract_function(text: str, signature: str) -> str:
    start = text.find(signature)
    if start < 0:
        raise SystemExit(f"FAIL present wait: missing {signature!r}")
    brace = text.find("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise SystemExit("FAIL present wait: unterminated function")


HARNESS = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { GSPGPU_EVENT_VBlank0, GSPGPU_EVENT_VBlank1 } GSPGPU_Event;

static bool s_pending[2];
static unsigned s_is_calls[2], s_wait_calls[2];
static unsigned s_clear_at[2];
static uint32_t s_held_presents;

bool gspIsPresentPending(unsigned screen) {
    ++s_is_calls[screen];
    return s_pending[screen];
}

void gspWaitForEvent(GSPGPU_Event event, bool next_event) {
    (void)next_event;
    ++s_wait_calls[event];
    /* Simulate the GSP completing the swap after the requested number of
     * waits: s_clear_at[event] == 0xFFFFFFFFu means it never clears. */
    if (s_clear_at[event] != 0u && s_clear_at[event] != 0xFFFFFFFFu &&
        s_wait_calls[event] >= s_clear_at[event]) {
        s_pending[event] = false;
    }
}

__BODY__

static void reset(unsigned clear_top, unsigned clear_bottom) {
    memset(s_pending, 0, sizeof(s_pending));
    memset(s_is_calls, 0, sizeof(s_is_calls));
    memset(s_wait_calls, 0, sizeof(s_wait_calls));
    memset(s_clear_at, 0, sizeof(s_clear_at));
    s_held_presents = 0;
    s_clear_at[0] = clear_top;
    s_clear_at[1] = clear_bottom;
    s_pending[0] = clear_top != 0;
    s_pending[1] = clear_bottom != 0;
}

int main(void) {
    /* Nothing pending: no waits, all clear. */
    reset(0, 0);
    if (!renderer_wait_shown() || s_wait_calls[0] != 0 || s_wait_calls[1] != 0) {
        fprintf(stderr, "FAIL no pending presents waited\n");
        return EXIT_FAILURE;
    }

    /* Both clear within the bound: wait the exact number of V-blanks. */
    reset(2, 1);
    if (!renderer_wait_shown() || s_wait_calls[0] != 2 || s_wait_calls[1] != 1 ||
        s_held_presents != 3u) {
        fprintf(stderr, "FAIL clear within bound: %u/%u waits, held %lu\n", s_wait_calls[0],
                s_wait_calls[1], (unsigned long)s_held_presents);
        return EXIT_FAILURE;
    }

    /* One screen still pending after the 3-V-blank bound: report it so the
     * caller skips the picture, and never wait more than 3 times. */
    reset(0xFFFFFFFFu, 3);
    if (renderer_wait_shown() || s_wait_calls[0] != 3 || s_wait_calls[1] != 3 ||
        s_held_presents != 6u) {
        fprintf(stderr, "FAIL pending after bound: %u/%u waits, held %lu\n", s_wait_calls[0],
                s_wait_calls[1], (unsigned long)s_held_presents);
        return EXIT_FAILURE;
    }

    /* Clearing exactly on the last allowed V-blank is a pass. */
    reset(3, 3);
    if (!renderer_wait_shown() || s_wait_calls[0] != 3 || s_wait_calls[1] != 3) {
        fprintf(stderr, "FAIL clear on final wait\n");
        return EXIT_FAILURE;
    }

    puts("PASS present wait: bounded 3-VBlank wait and still-pending verdict");
    return EXIT_SUCCESS;
}
'''


def audit_publish_path(text: str) -> None:
    start = text.find("void kj_ctr_publish_frame(")
    if start < 0:
        raise SystemExit("FAIL present wait: missing kj_ctr_publish_frame")
    brace = text.find("{", start)
    depth = 0
    end = len(text)
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                end = i + 1
                break
    body = text[start:end]
    wait = body.find("if (!renderer_wait_shown())")
    prepare = body.find("renderer_prepare_frame(")
    draw = body.find("renderer_draw_screens(")
    skipped = body.find("kj_perf_present_skipped(")
    if wait < 0 or prepare < 0 or draw < 0 or skipped < 0:
        raise SystemExit("FAIL present wait: publish frame is missing the pending-present skip")
    if not (wait < prepare < draw):
        raise SystemExit("FAIL present wait: bounded wait must precede drawing the picture")
    if skipped < wait:
        # The earlier capture-skip path legitimately calls present_skipped too;
        # require a second call on the pending-present branch.
        if body.find("kj_perf_present_skipped(", skipped + 1) < wait:
            raise SystemExit("FAIL present wait: pending present does not record a skipped picture")
    if "C3D_FrameEnd(0)" not in body[wait:]:
        raise SystemExit("FAIL present wait: skipped frame never closes C3D_FrameBegin")


def main() -> int:
    text = RENDERER.read_text(encoding="utf-8")
    body = extract_function(text, "static bool renderer_wait_shown(void)")
    audit_publish_path(text)
    cc = os.environ.get("CC", "gcc")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="p5-present-", dir=str(Path.home() / "scratch")) as tmp:
        src = Path(tmp) / "test.c"
        exe = Path(tmp) / "test.exe"
        src.write_text(HARNESS.replace("__BODY__", body), encoding="utf-8")
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", str(src), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
