#!/usr/bin/env python3
"""A3#12 regression for P8's literal group branches in rec_primitive_vertex.

Compiles the real function from kj_g3_vertex_internal.h at -O2 and checks:

* the group-boundary decision for every primitive and vertex count 0..299
  matches the exact % 3u / % 4u boundary and closes/reopens a batch once;
* no hardware `div` instruction survives in rec_primitive_vertex (ARM11 has
  no hardware divide, so this proxy rejects the runtime `% group` divide).
"""

from __future__ import annotations

from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = "gcc"


def function(source: str, signature: str) -> str:
    start = source.index(signature)
    body = source.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        if source[end] == "{":
            depth += 1
        elif source[end] == "}":
            depth -= 1
        end += 1
    return source[start:end]


CODE = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct { bool active; unsigned palette_need; } rec_state;
static rec_state s_rec = {true, 1u};
static unsigned s_primitive, s_prim_count;
static void *s_batch = (void *)1;
static bool s_batch_ok = true;
static unsigned s_rooms, s_closes, s_batch_closes, s_opens;

static bool rec_palette_room(void) { return s_rooms != 0u; }
__attribute__((noinline)) static void rec_close_block(void) { ++s_closes; }
__attribute__((noinline)) static void close_batch(void) { ++s_batch_closes; }
__attribute__((noinline)) static void rec_open_block(void) { ++s_opens; }
$BODY

int main(void) {
    for (unsigned p = 0; p < 4u; ++p) {
        const unsigned group = p == 0u ? 3u : p == 1u ? 4u : 0u;
        for (unsigned k = 0; k < 300u; ++k) {
            s_primitive = p;
            s_prim_count = k;
            s_rooms = 0u;
            s_closes = s_batch_closes = s_opens = 0u;
            rec_primitive_vertex();
            const unsigned want = group != 0u && k % group == 0u ? 1u : 0u;
            const unsigned got = s_closes != 0u ? 1u : 0u;
            if (want != got || (want && (s_batch_closes != 1u || s_opens != 1u))) {
                printf("FAIL group: primitive %u vertex %u want %u got %u\n",
                       p, k, want, got);
                return 1;
            }
        }
    }
    puts("PASS group sweep: 1200 primitive/vertex cases");
    return 0;
}
"""


def main() -> int:
    vertex = (ROOT / "src/runtime/kj_g3_vertex_internal.h").read_text(encoding="utf-8")
    body = function(vertex, "static void rec_primitive_vertex(void)").replace(
        "static void rec_primitive_vertex(void)", "void rec_primitive_vertex(void)", 1
    )
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="p8-group-", dir=str(Path.home() / "scratch")) as td:
        tmp = Path(td)
        src = tmp / "group.c"
        exe = tmp / "group.exe"
        obj = tmp / "group.o"
        src.write_text(CODE.replace("$BODY", body), encoding="utf-8")
        for args in (["-o", str(exe), str(src)], ["-c", "-o", str(obj), str(src)]):
            result = subprocess.run([CC, "-std=gnu11", "-O2"] + args,
                                    capture_output=True, text=True, check=False)
            if result.returncode != 0:
                sys.stderr.write(result.stdout + result.stderr)
                return 1
        result = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        sys.stdout.write(result.stdout)
        if result.returncode != 0:
            return result.returncode
        dis = subprocess.run(["objdump", "-d", "--disassemble=rec_primitive_vertex", str(obj)],
                             capture_output=True, text=True, check=True).stdout
        divs = len(re.findall(r"\b(?:idiv|div)[lbqw]?\b", dis))
        if divs != 0:
            print(f"FAIL divide: {divs} div instruction(s) in rec_primitive_vertex")
            return 1
        print("PASS divide: 0 div instructions in rec_primitive_vertex at -O2")
    return 0


if __name__ == "__main__":
    sys.exit(main())
