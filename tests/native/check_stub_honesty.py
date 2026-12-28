#!/usr/bin/env python3
"""A3#6 class audit for P7 compatibility-honesty stubs.

Run from the repository root: python3 tests/native/check_stub_honesty.py

The static audit fails when a new silent-success stub appears in
src/compat/stubs/**, or when one of the P7 service fixes (PXI ack reply,
DMA timing completion, PM/RTC/card documented failures, overlay failure
propagation, GXFIFO refresh guard) is removed. --self-test plants a
synthetic silent-success stub in a scratch copy and asserts the audit
rejects it.
"""

import argparse
from pathlib import Path
import re
import shutil
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
STUBS = ROOT / "src/compat/stubs"
COMPAT = ROOT / "src/compat/nitro/src"

LOG_CALLS = ("NitroPort_Unimplemented(", "NitroPort_Log(")
SUCCESS_RETURN = re.compile(
    r"\breturn\s+(?:TRUE|FALSE|1|0|NULL|[A-Z0-9_]*(?:SUCCESS|DISABLE|OK)[A-Z0-9_]*)\s*;"
)
FUNCTION_HEAD = re.compile(r"^(?:static\s+)?(?:inline\s+)?([A-Za-z_][A-Za-z0-9_ *]*?)\s+([A-Za-z_][A-Za-z0-9_]*)$")


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def functions(text):
    """Yield (return_type, name, body) for top-level C function definitions."""
    lines = strip_comments(text).splitlines()
    depth = 0
    start = None
    ret_type = ""
    name = ""
    for i, line in enumerate(lines):
        if depth == 0 and "{" in line and not line.lstrip().startswith("#"):
            head = line.split("(", 1)[0]
            m = FUNCTION_HEAD.match(head.strip())
            if m and "return" not in m.group(1):
                ret_type = m.group(1).strip()
                name = m.group(2)
                start = i
        depth += line.count("{") - line.count("}")
        if depth == 0 and start is not None:
            yield ret_type, name, "\n".join(lines[start:i + 1])
            start = None
            ret_type = ""
            name = ""


def local_log_helpers(text):
    """Names of file-local helpers that log once."""
    names = {name for _, name, body in functions(text)
             if any(call in body for call in LOG_CALLS)}
    changed = True
    while changed:
        changed = False
        for _, name, body in functions(text):
            if name in names:
                continue
            if any(re.search(r"\b" + re.escape(h) + r"\s*\(", body) for h in names):
                names.add(name)
                changed = True
    return names


def logged(body, helpers):
    if any(call in body for call in LOG_CALLS):
        return True
    return any(re.search(r"\b" + re.escape(h) + r"\s*\(", body) for h in helpers)


def audit_stubs(root: Path):
    failures = []
    sites = 0
    stub_dir = root / "src/compat/stubs"
    files = sorted(stub_dir.glob("*.c"))
    if not files:
        return ["no stub files in src/compat/stubs; audit is stale"], 0
    for path in files:
        text = path.read_text(encoding="utf-8")
        helpers = local_log_helpers(text)
        for ret_type, name, body in functions(text):
            sites += 1
            rel = path.relative_to(root)
            # Drop the signature line so a function's own name is not mistaken
            # for a call in its body.
            call_body = "\n".join(body.splitlines()[1:])
            if logged(call_body, helpers):
                continue
            if SUCCESS_RETURN.search(call_body):
                failures.append(f"{rel}:{name}: silent-success stub returns a constant without "
                                "a once-log")
            elif ret_type == "void" and not re.search(r"\b(malloc|free|abort|fputs|memcpy|"
                                                    r"Lobby\w*|Nitro\w*|OS_\w*|FS_\w*|PM_\w*|"
                                                    r"WM_\w*|MB_\w*|DSProt_\w*)\s*\(", call_body):
                # A void stub that neither logs nor calls anything else is a no-op.
                failures.append(f"{rel}:{name}: silent no-op stub without a once-log")
    if sites == 0:
        failures.append("no stub functions found; audit is stale")
    return failures, sites


def read(root: Path, rel):
    path = root / rel
    if not path.is_file():
        raise SystemExit(f"FAIL audit: missing {rel}")
    return path.read_text(encoding="utf-8")


def audit_services(root: Path):
    failures = []
    checks = 0

    def require(rel, pattern, label):
        nonlocal checks
        checks += 1
        if not re.search(pattern, read(root, rel), re.M):
            failures.append(f"{rel}: {label}")

    def forbid(rel, pattern, label):
        nonlocal checks
        checks += 1
        if re.search(pattern, read(root, rel), re.M):
            failures.append(f"{rel}: {label}")

    require("src/compat/nitro/src/pxi.c", r"NitroPort_Arm7Reply\(fifotag,\s*data,\s*TRUE\)",
            "unhandled PXI tags must send the SDK's err=TRUE echo")
    require("src/compat/nitro/src/pxi.c", r"sTagNames\[PXI_MAX_FIFO_TAG\]",
            "PXI tag-name table must be sized to PXI_MAX_FIFO_TAG")
    dma = read(root, "src/compat/nitro/src/port_dma.c")
    timing_sites = [i for i, line in enumerate(dma.splitlines())
                    if 'NitroPort_Unimplemented("DMA timing:' in line]
    checks += 1
    if not timing_sites:
        failures.append("port_dma.c: no unsupported DMA timing sites found; audit is stale")
    for i in timing_sites:
        if "Finish(dmaNo, cnt, FALSE)" not in "\n".join(dma.splitlines()[i:i + 4]):
            failures.append(f"port_dma.c:{i + 1}: unsupported DMA timing does not clear busy "
                            "and raise completion")
    require("src/compat/nitro/src/port_pm.c", r"return PM_RESULT_ERROR;",
            "unsupported PM utility must return PM_RESULT_ERROR")
    require("src/compat/nitro/src/port_pm.c", r'NitroPort_Unimplemented\("PM ',
            "unsupported PM services must log once")
    forbid("src/compat/nitro/src/port_pm.c", r"intentionally acknowledged",
           "PM must not silently acknowledge unsupported requests")
    require("src/compat/nitro/src/port_rtc.c", r'NitroPort_Unimplemented\("RTC reset"\)',
            "RTC reset no-op must log once")
    require("src/compat/nitro/src/port_rtc.c",
            r'NitroPort_Unimplemented\("RTC set hour format"\)',
            "RTC hour-format no-op must log once")
    require("src/compat/nitro/src/port_card.c", r"card_unsupported\(",
            "unsupported CARD commands must log once")
    forbid("src/compat/nitro/src/port_overlay.c", r"\babort\(\)",
           "overlay setup must not abort on allocation failure")
    require("src/compat/nitro/src/port_overlay.c", r"clear_overlays\(",
            "overlay setup must release partial allocations on failure")
    require("src/compat/nitro/src/port_os.c", r"raise_irq\(OS_IE_H_BLANK,\s*0\)",
            "H-blank walk must not re-raise the GXFIFO interrupt per line")
    return failures, checks


def check(root: Path, quiet=False):
    stub_failures, sites = audit_stubs(root)
    service_failures, checks = audit_services(root)
    failures = stub_failures + service_failures
    for failure in failures:
        print("FAIL " + failure)
    if not quiet:
        if failures:
            print(f"FAIL stub honesty: {len(failures)} finding(s) in {sites} stub functions "
                  f"and {checks} service assertions")
        else:
            print(f"PASS stub honesty: {sites} stub functions and {checks} service assertions")
    return 1 if failures else 0


def self_test():
    scratch = Path.home() / "scratch"
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="p7-stub-audit-", dir=str(scratch)) as tmp:
        root = Path(tmp)
        shutil.copytree(STUBS, root / "src/compat/stubs")
        (root / "src/compat/nitro/src").mkdir(parents=True)
        for name in ["pxi.c", "port_pm.c", "port_dma.c", "port_rtc.c",
                     "port_card.c", "port_overlay.c", "port_os.c"]:
            shutil.copy2(COMPAT / name, root / "src/compat/nitro/src" / name)
        if check(root, quiet=True) != 0:
            raise SystemExit("FAIL self-test: clean copy was rejected")
        print("PASS self-test: clean copy accepted")

        planted = root / "src/compat/stubs/p7_planted_stub.c"
        planted.write_text("int WM_PlantedSilentSuccess(void) {\n"
                           "    return WM_ERRCODE_SUCCESS;\n"
                           "}\n", encoding="utf-8")
        out = []
        import contextlib
        import io
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = check(root, quiet=True)
        out = buf.getvalue()
        if rc == 0 or "p7_planted_stub.c:WM_PlantedSilentSuccess" not in out:
            raise SystemExit(f"FAIL self-test: planted silent-success stub was not caught\n{out}")
        print("PASS self-test: planted silent-success stub rejected "
              "(p7_planted_stub.c:WM_PlantedSilentSuccess)")
        planted.unlink()

        dma = root / "src/compat/nitro/src/port_dma.c"
        dma.write_text(dma.read_text(encoding="utf-8").replace(
            "        NitroPort_Unimplemented(\"DMA timing: display start\");\n"
            "        Finish(dmaNo, cnt, FALSE);",
            "        NitroPort_Unimplemented(\"DMA timing: display start\");\n"
            "        /* planted: no completion */", 1), encoding="utf-8")
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = check(root, quiet=True)
        out = buf.getvalue()
        if rc == 0 or "unsupported DMA timing does not clear busy" not in out:
            raise SystemExit(f"FAIL self-test: removed DMA completion was not caught\n{out}")
        print("PASS self-test: removed DMA completion rejected")
    return 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        rc = self_test()
        if rc != 0:
            return rc
    return check(args.root)


if __name__ == "__main__":
    sys.exit(main())
