#!/usr/bin/env python3
"""W2 item 4: reproduce and verify the minimal loading frame before pack open.

Checks the call order in main() and runs the real console_notice/loading_screen
bodies against gfx/console spies. The frame uses the fatal_screen console
pattern, is non-fatal, and restores the gfx mode the renderer expects.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT / "src/app/main.c"


def extract_function(text: str, signature: str) -> str:
    start = text.find(signature)
    if start < 0:
        raise SystemExit(f"FAIL loading screen: missing {signature!r}")
    brace = text.find("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise SystemExit(f"FAIL loading screen: unterminated {signature!r}")


HARNESS = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define GFX_BOTTOM 1
#define GSP_BGR8_OES 0
#define GSP_RGB565_OES 2

static const struct { const char *name; } kj_port = { "kohjoh" };
static int s_console_init, s_flush, s_swap, s_format, s_dblbuf, s_vblank;
static int s_screen, s_fmt, s_double;
static char s_text[256];

void consoleInit(int screen, void *ctx) {
    (void)ctx;
    ++s_console_init;
    s_screen = screen;
    s_text[0] = '\0';
}
int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_text + strlen(s_text), sizeof(s_text) - strlen(s_text), fmt, ap);
    va_end(ap);
    return 0;
}
void gfxFlushBuffers(void) { ++s_flush; }
void gfxSwapBuffers(void) { ++s_swap; }
void gfxSetScreenFormat(int screen, int fmt) { (void)screen; ++s_format; s_fmt = fmt; }
void gfxSetDoubleBuffering(int screen, bool dbl) { (void)screen; ++s_dblbuf; s_double = dbl; }
void svcSleepThread(long long ns) { if (ns >= 16666667) ++s_vblank; }

__BODIES__

int main(void) {
    loading_screen();
    if (s_console_init != 1 || s_screen != GFX_BOTTOM) {
        fprintf(stderr, "FAIL console: init=%d screen=%d\n", s_console_init, s_screen);
        return 1;
    }
    if (strstr(s_text, "Loading") == NULL || strstr(s_text, "kohjoh") == NULL) {
        fprintf(stderr, "FAIL text: %s\n", s_text);
        return 1;
    }
    if (s_flush != 1 || s_swap != 1 || s_vblank != 1) {
        fprintf(stderr, "FAIL present: flush=%d swap=%d vblank=%d\n", s_flush, s_swap, s_vblank);
        return 1;
    }
    if (s_format != 1 || s_fmt != GSP_BGR8_OES || s_dblbuf != 1 || !s_double) {
        fprintf(stderr, "FAIL gfx restore: format=%d fmt=%d dbl=%d double=%d\n",
                s_format, s_fmt, s_dblbuf, s_double);
        return 1;
    }
    puts("PASS loading frame: bottom console, presented once, gfx mode restored");
    return 0;
}
'''


def main() -> int:
    text = MAIN.read_text(encoding="utf-8")
    gfx_init = text.find("gfxInitDefault();", text.find("int main(int argc"))
    pack_open = text.find("kj_ds_open_pack(", text.find("int main(int argc"))
    loading = text.find("loading_screen();", text.find("int main(int argc"))
    if gfx_init < 0 or pack_open < 0 or loading < 0:
        raise SystemExit("FAIL loading screen: missing loading_screen() call in main()")
    if not (gfx_init < loading < pack_open):
        raise SystemExit("FAIL loading screen: frame is not between gfxInitDefault and pack open")

    bodies = "\n\n".join([
        extract_function(text, "static void console_notice("),
        extract_function(text, "static void loading_screen("),
    ])
    body = HARNESS.replace("__BODIES__", bodies).replace("#include <stdbool.h>",
                                                          "#include <stdarg.h>\n#include <stdbool.h>")
    cc = os.environ.get("CC", "gcc")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="w2-loading-", dir=str(Path.home() / "scratch")) as tmp:
        src = Path(tmp) / "test.c"
        exe = Path(tmp) / "test.exe"
        src.write_text(body, encoding="utf-8")
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", str(src), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS loading frame: plan-specified minimal frame before pack open")
    return 0


if __name__ == "__main__":
    sys.exit(main())