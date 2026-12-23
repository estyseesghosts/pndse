#!/usr/bin/env python3
"""Failure-injection tests for the renderer-owned G3 buffers.

The exact renderer_alloc_g3_storage()/renderer_free_g3_storage() functions are
extracted from renderer.c. Only linearAlloc/linearFree are stubbed; the
ownership logic is the production code.
"""

import os
from pathlib import Path
import subprocess
import tempfile
from string import Template

ROOT = Path(__file__).resolve().parents[2]
RENDERER = (ROOT / "src/graphics/renderer.c").read_text(encoding="utf-8")


def function(source, signature):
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


PARTS = {
    "ALLOC": function(RENDERER, "static bool renderer_alloc_g3_storage("),
    "FREE": function(RENDERER, "static void renderer_free_g3_storage(void) {"),
}

TEST_C = Template(r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define KJ_G3_MAX_VERTS 32768u
#define KJ_G3_MAX_INDICES 65536u
typedef struct {
    int16_t x, y, z;
} kj_g3_vertex;

static kj_g3_vertex *s_g3_verts[2];
static uint16_t *s_g3_indices[2];
static unsigned s_alloc_calls, s_free_calls, s_fail_at;

static void renderer_free_g3_storage(void);
void *test_linear_alloc(size_t n) {
    if (s_alloc_calls == s_fail_at) {
        ++s_alloc_calls;
        return NULL;
    }
    ++s_alloc_calls;
    return malloc(n);
}
void test_linear_free(void *p) {
    if (p != NULL) {
        ++s_free_calls;
    }
    free(p);
}
#define linearAlloc test_linear_alloc
#define linearFree test_linear_free

$ALLOC
$FREE

#undef linearAlloc
#undef linearFree

int main(void) {
    /* Fail each of the four allocations in turn: every successful allocation
     * is freed exactly once and no pointer survives the failure. */
    for (unsigned fail = 0u; fail < 4u; ++fail) {
        s_alloc_calls = s_free_calls = 0u;
        s_fail_at = fail;
        assert(!renderer_alloc_g3_storage());
        /* Exactly one call failed; every successful allocation is freed once,
         * even though the loop reaches both pairs in one iteration. */
        assert(s_alloc_calls >= fail + 1u);
        assert(s_free_calls == s_alloc_calls - 1u);
        for (int i = 0; i < 2; ++i) {
            assert(s_g3_verts[i] == NULL && s_g3_indices[i] == NULL);
        }
        /* The caller's cleanup pass sees only NULLs. */
        const unsigned freed = s_free_calls;
        renderer_free_g3_storage();
        assert(s_free_calls == freed);
    }

    /* Full success followed by repeated teardown frees each buffer once. */
    s_alloc_calls = s_free_calls = 0u;
    s_fail_at = 4u;
    assert(renderer_alloc_g3_storage());
    assert(s_alloc_calls == 4u && s_free_calls == 0u);
    assert(s_g3_verts[0] != NULL && s_g3_verts[1] != NULL);
    assert(s_g3_indices[0] != NULL && s_g3_indices[1] != NULL);
    renderer_free_g3_storage();
    assert(s_free_calls == 4u);
    renderer_free_g3_storage();
    assert(s_free_calls == 4u);
    puts("PASS renderer storage: partial allocation cleanup and single free");
    return 0;
}
""").substitute(PARTS)


def main():
    cc = os.environ.get("CC", "gcc")
    with tempfile.TemporaryDirectory(prefix="pndse-renderstore-") as tmp:
        tmp = Path(tmp)
        source = tmp / "renderer_storage_test.c"
        source.write_text(TEST_C, encoding="utf-8")
        exe = tmp / "renderer_storage_test.exe"
        subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra",
                        source.as_posix(), "-o", exe.as_posix()], check=True)
        subprocess.run([exe.as_posix()], check=True)


if __name__ == "__main__":
    main()
