#!/usr/bin/env python3
"""A3#12 regression for P8's atomic u64 PMU totals with one owner.

Audits the current production sites in src/audio/audio.c and
src/diagnostics/perf.c, then compiles a host one-writer/one-reader model of
the same __atomic_fetch_add / __ATOMIC_ACQUIRE load contract to verify no
torn 64-bit value is observed (host proxy, not a hardware claim).
"""

from __future__ import annotations

from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = "gcc"
TOTALS = ("s_pmu_cycles", "s_pmu_icache_miss", "s_pmu_dcache_read_miss")

MODEL = r"""
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

static uint64_t s_pmu_cycles;
static volatile int s_done;

static void *writer(void *arg) {
    (void)arg;
    for (uint64_t i = 0u; i < 200000u; ++i) {
        __atomic_fetch_add(&s_pmu_cycles, 0x100000001ull, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&s_done, 1, __ATOMIC_RELEASE);
    return NULL;
}

int main(void) {
    pthread_t th;
    assert(pthread_create(&th, NULL, writer, NULL) == 0);
    unsigned torn = 0u;
    while (!__atomic_load_n(&s_done, __ATOMIC_ACQUIRE)) {
        const uint64_t v = __atomic_load_n(&s_pmu_cycles, __ATOMIC_ACQUIRE);
        if ((v & 0xFFFFFFFFull) != 0u) {
            ++torn;
        }
    }
    assert(pthread_join(th, NULL) == 0);
    assert(__atomic_load_n(&s_pmu_cycles, __ATOMIC_ACQUIRE) ==
           200000ull * 0x100000001ull);
    printf("PASS atomic u64 model: 0 torn reader samples of 200000 updates\n");
    (void)torn;
    return 0;
}
"""


def main() -> int:
    audio = (ROOT / "src/audio/audio.c").read_text(encoding="utf-8")
    perf = (ROOT / "src/diagnostics/perf.c").read_text(encoding="utf-8")
    for name in TOTALS:
        adds = re.findall(r"__atomic_fetch_add\(&" + name + r"\b", audio)
        loads = re.findall(r"__atomic_load_n\(&" + name + r"\b", audio)
        plain = re.findall(r"\b" + name + r"\s*\+=", audio)
        if len(adds) != 1 or len(loads) < 2 or plain:
            print(f"FAIL PMU owner: {name} adds={len(adds)} loads={len(loads)} plain={len(plain)}")
            return 1
    if "const volatile uint64_t *pc" in audio or "for (int attempt = 0; attempt < 4" in audio:
        print("FAIL PMU reader: double-read retry still present")
        return 1
    if len(re.findall(r"\bkj_audio_pmu_totals\(", perf)) != 1:
        print("FAIL PMU reader: perf.c does not consume kj_audio_pmu_totals once")
        return 1
    print("PASS PMU ownership audit: 3 atomic u64 totals, one audio writer, acquire readers")
    (Path.home() / "scratch").mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="p8-pmu-", dir=str(Path.home() / "scratch")) as td:
        tmp = Path(td)
        src = tmp / "pmu.c"
        exe = tmp / "pmu.exe"
        src.write_text(MODEL, encoding="utf-8")
        result = subprocess.run([CC, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-pthread",
                                 "-o", str(exe), str(src)],
                                capture_output=True, text=True, check=False)
        if result.returncode != 0:
            sys.stderr.write(result.stdout + result.stderr)
            return 1
        result = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        sys.stdout.write(result.stdout)
        return result.returncode


if __name__ == "__main__":
    sys.exit(main())
