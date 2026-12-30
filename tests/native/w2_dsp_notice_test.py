#!/usr/bin/env python3
"""W2 item 5: reproduce and verify the non-fatal DSP firmware notice.

Uses the shared fatal_screen-pattern console_notice helper on the
!kj_audio_init() branch: a minimal bottom-screen line, no modal wait, and the
game continues silently.
"""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT / "src/app/main.c"


def extract_function(text: str, signature: str) -> str:
    start = text.find(signature)
    if start < 0:
        raise SystemExit(f"FAIL DSP notice: missing {signature!r}")
    brace = text.find("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise SystemExit(f"FAIL DSP notice: unterminated {signature!r}")


HARNESS = r'''
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define GFX_BOTTOM 1
#define GSP_BGR8_OES 0

static const struct { const char *name; } kj_port = { "kohjoh" };
static int s_console_init, s_flush, s_swap, s_format, s_dblbuf, s_vblank, s_exits;
static char s_text[256];

void consoleInit(int screen, void *ctx) { (void)screen; (void)ctx; ++s_console_init; s_text[0] = '\0'; }
int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_text + strlen(s_text), sizeof(s_text) - strlen(s_text), fmt, ap);
    va_end(ap);
    return 0;
}
void gfxFlushBuffers(void) { ++s_flush; }
void gfxSwapBuffers(void) { ++s_swap; }
void gfxSetScreenFormat(int screen, int fmt) { (void)screen; (void)fmt; ++s_format; }
void gfxSetDoubleBuffering(int screen, bool dbl) { (void)screen; (void)dbl; ++s_dblbuf; }
void svcSleepThread(long long ns) { if (ns >= 16666667) ++s_vblank; }

__NOTICE_BODY__

int main(void) {
    console_notice(__NOTICE_TEXT__);
    if (s_console_init != 1 || s_flush != 1 || s_swap != 1 || s_vblank != 1 ||
        s_format != 1 || s_dblbuf != 1 || s_exits != 0) {
        fprintf(stderr, "FAIL notice: non-fatal console pattern not followed\n");
        return 1;
    }
    if (strstr(s_text, "Audio unavailable") == NULL) {
        fprintf(stderr, "FAIL notice text: %s\n", s_text);
        return 1;
    }
    puts("PASS DSP notice: shared non-fatal console pattern, continues silent");
    return 0;
}
'''


def main() -> int:
    text = MAIN.read_text(encoding="utf-8")
    branch = text.find("if (!kj_audio_init()) {")
    if branch < 0:
        raise SystemExit("FAIL DSP notice: !kj_audio_init() branch missing")
    body = text[branch:text.find("\n    }", branch) + 6]
    call = re.search(r'console_notice\("([^"]+)"\);', body)
    if call is None:
        raise SystemExit("FAIL DSP notice: !kj_audio_init() shows nothing on screen")
    if "fatal_screen" in body or "exit(" in body or "while" in body:
        raise SystemExit("FAIL DSP notice: branch is fatal or blocks")

    harness = HARNESS.replace("__NOTICE_BODY__",
                              extract_function(text, "static void console_notice("))
    harness = harness.replace("__NOTICE_TEXT__", '"' + call.group(1) + '"')
    cc = os.environ.get("CC", "gcc")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="w2-dsp-", dir=str(Path.home() / "scratch")) as tmp:
        src = Path(tmp) / "test.c"
        exe = Path(tmp) / "test.exe"
        src.write_text(harness, encoding="utf-8")
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", str(src), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS DSP firmware notice: minimal, pattern-consistent, non-fatal")
    return 0


if __name__ == "__main__":
    sys.exit(main())