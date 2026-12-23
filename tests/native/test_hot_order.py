#!/usr/bin/env python3
"""Checks tools/layout on a small program whose best order is known.

Run from the repository root: python tests/native/test_hot_order.py
Five functions of one cache way each run in turn, 4 KiB apart: in a 4-way
cache they evict each other on every pass until they are placed so that only
the sets they need collide.
"""

import pathlib
import struct
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "layout"))
import hot_order  # noqa: E402  pylint: disable=wrong-import-position

BASE = 0x100000
STARTUP_BYTES = 0x40
HOT_BYTES = 0x200
STRIDE = 0x1000
HOT = 12
PASSES = 50


def write_map(path):
    """Writes a link map: startup code, then hot code between cold code."""
    lines = [
        "Linker script and memory map",
        "",
        f".text           0x{BASE:08x}   0x{STRIDE * (HOT + 1):x}",
        " *(.crt0)",
        f" .crt0          0x{BASE:08x}       0x{STARTUP_BYTES:x} /x/crt0.o",
        f"                0x{BASE:08x}                _start",
    ]
    lines.append(
        f" .text.cold_0   0x{BASE + STARTUP_BYTES:08x}"
        f"      0x{STRIDE - STARTUP_BYTES:x} /b/app/cold.o"
    )
    for i in range(HOT):
        address = BASE + STRIDE * (i + 1)
        # Every other name is as long as the names ld puts on their own line.
        name = f".text.hot_{i}" + ("_with_a_long_name" if i % 2 else "")
        name = ".text.same" if i in (4, 6) else name
        place = f"0x{address:08x}      0x{HOT_BYTES:x} "
        place += f"/b/lib.a(m{i}.o)" if i == 4 else f"/b/app/f{i}.o"
        if len(name) > 14:
            lines += [f" {name}", f"                {place}"]
        else:
            lines.append(f" {name:14} {place}")
        lines.append(
            f" .text.cold_{i + 1}  0x{address + HOT_BYTES:08x}"
            f"      0x{STRIDE - HOT_BYTES:x} /b/app/cold.o"
        )
    lines += ["", ".rodata         0x00200000      0x100"]
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def write_trace(path):
    """Writes PASSES rounds through the hot functions."""
    with path.open("wb") as trace:
        for _ in range(PASSES):
            for i in range(HOT):
                address = BASE + STRIDE * (i + 1)
                trace.write(struct.pack("<II", address, HOT_BYTES // 4))


def main():
    with tempfile.TemporaryDirectory() as folder_name:
        folder = pathlib.Path(folder_name)
        link_map, trace = folder / "a.map", folder / "a.trace"
        output = folder / "order.ld"
        write_map(link_map)
        write_trace(trace)

        sections = hot_order.read_map(link_map)
        assert len(sections) == 2 + 2 * HOT
        assert sections[3].name == ".text.cold_1"
        # pylint: disable-next=protected-access
        tool = hot_order._LayoutSearch(folder, sections)
        lines = HOT * HOT_BYTES // 32
        linked = tool.score([trace])[0]
        assert linked > 0.6 * PASSES * lines, linked
        executed, steps = tool.counts([trace])
        assert set(executed.values()) == {PASSES * HOT_BYTES // 4}
        assert sum(steps.values()) == PASSES * HOT - 1
        # All of it fits in the cache: each line misses once, and the first
        # line is shared with the startup code's end or not.
        order = hot_order.cluster_order(sections, executed, steps)
        assert sorted(order) == sorted(executed)
        assert tool.score([trace], order)[0] <= lines + 1

        arguments = ["search", "--map", str(link_map), "--train", str(trace)]
        arguments += ["--check", str(trace), "--seconds", "1", "--jobs", "2"]
        assert hot_order.main([*arguments, "--output", str(output)]) == 0
        text = output.read_text(encoding="utf-8").splitlines()
        placed = text[text.index(".text : {") + 1 : -1]
        assert placed[0] == "  *(.crt0)"
        assert len(placed) == 1 + HOT and not any("cold" in p for p in placed)
        assert "  *lib.a:m4.o(.text.same)" in placed
        assert "  */f6.o(.text.same)" in placed

    print(f"PASS hot order: {linked:.0f} misses as linked, {lines} ordered")


if __name__ == "__main__":
    main()
