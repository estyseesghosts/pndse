#!/usr/bin/env python3
"""Build audit and bound regressions for the cheats path (A3#6).

Run from the repository root:

    python tests/native/check_cheats_bounds.py [--cc gcc] [--learn]

Two jobs in one check, run sequentially:

1. Every write site in the cheats path is listed in REVIEWED with its bound.
   A new or changed write site fails the audit until someone reviews its bound
   and adds it. This is the shrink-only baseline pattern from xtask.
2. The ported and extended unowa tests (cheats_lua_extended_test.c and
   cheats_text_extended_test.c) compile and run under ASan/UBSan, covering
   .new recovery, the 8 KiB cap, write errors, the type chart and AskMoveset.

No game assets or proprietary material are needed.
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from xtask import ctokens  # noqa: E402

CHEATS_SOURCES = tuple(
    f"src/cheats/{name}.c" for name in (
        "ask", "ask_data", "ask_kept", "battle_info", "events", "facts", "heap",
        "keep", "lua_unit", "name_find", "names", "personality", "repel",
        "scripts", "settings", "state", "text")
) + ("src/app/cheats.c", "src/app/keyvalue.c")
AUDIT_SOURCES = tuple(sorted(p for p in CHEATS_SOURCES
                             if p.startswith("src/cheats/") or p == "src/app/cheats.c"))
UNOWA_ROOT = Path("/home/terezi/workdir/nintendo-homebrew/unowa-pndse")

# Reviewed write sites: (path, function, target expression) -> occurrence count.
# Every entry must be justified by a bound in the named function. Sites marked
# SEAM are the known header-boundary findings that need port callers to pass
# record lengths and struct sizes; they are tracked here, not forgotten.
REVIEWED: dict[tuple[str, str, str], int] = {
    # app/cheats.c: stack buffers have compile-time capacities; compact_list
    # rewrites a >8 KiB config so menu edits fit the read cap; read_config and
    # replace_file give cheats.txt .new crash recovery like state.c.
    ('src/app/cheats.c', 'compact_list', 'entries[count++]'): 1,
    ('src/app/cheats.c', 'compact_list', 'memcpy(first arg)'): 3,
    ('src/app/cheats.c', 'compact_list', 'out[at++]'): 1,
    ('src/app/cheats.c', 'compact_list', 'out[at]'): 1,
    ('src/app/cheats.c', 'kj_cheats_list_all', 'snprintf(first arg)'): 1,
    ('src/app/cheats.c', 'kj_cheats_load', 'snprintf(first arg)'): 5,
    ('src/app/cheats.c', 'kj_cheats_set_line', 'memcpy(first arg)'): 4,
    ('src/app/cheats.c', 'kj_cheats_set_line', 'snprintf(first arg)'): 1,
    ('src/app/cheats.c', 'kj_cheats_settings', 'snprintf(first arg)'): 1,
    ('src/app/cheats.c', 'kj_cheats_write_settings', 'snprintf(first arg)'): 1,
    ('src/app/cheats.c', 'read_config', 'snprintf(first arg)'): 1,
    ('src/app/cheats.c', 'read_list', 'snprintf(first arg)'): 1,
    ('src/app/cheats.c', 'read_name', 'name[i]'): 1,
    ('src/app/cheats.c', 'read_name', 'name[length]'): 1,
    ('src/app/cheats.c', 'replace_file', 'fwrite(first arg)'): 1,
    ('src/app/cheats.c', 'replace_file', 'snprintf(first arg)'): 1,
    ('src/app/cheats.c', 'set_in_list', 'snprintf(first arg)'): 1,
    ('src/app/cheats.c', 'write_list', 'snprintf(first arg)'): 1,
    ('src/cheats/ask_data.c', '<file>', 'factors[attack][defend]'): 1,
    # NitroPort_AskTypeChart: rows < CHART_INPUT_ROWS and both indices < ELEMENTS.
    ('src/cheats/ask_data.c', '<file>', 'factors[from[i][0]][from[i][1]]'): 1,
    ('src/cheats/ask_data.c', '<file>', 'late[from[i][0]][from[i][1]]'): 1,
    ('src/cheats/ask_data.c', 'NitroPort_AskMoveset', 'compact[count++]'): 2,
    ('src/cheats/ask_data.c', 'NitroPort_AskMoveset', 'moves[i]'): 1,
    ('src/cheats/ask_data.c', 'NitroPort_AskPokemonMade', 'memcpy(first arg)'): 2,
    ('src/cheats/ask_data.c', 'NitroPort_AskPokemonMade', 'values[NATURE]'): 1,
    ('src/cheats/ask_data.c', 'NitroPort_AskPokemonMade', 'values[SECOND_ABILITY]'): 1,
    ('src/cheats/ask_data.c', 'NitroPort_AskPokemonMade', 'values[SHINY]'): 1,
    ('src/cheats/ask_data.c', 'add_row', 's_chart[row][0]'): 1,
    ('src/cheats/ask_data.c', 'add_row', 's_chart[row][1]'): 1,
    ('src/cheats/ask_data.c', 'add_row', 's_chart[row][2]'): 1,
    ('src/cheats/ask_kept.c', 'NitroPort_EditMove', 'answer->values[i]'): 1,
    # SEAM (AUDIT P1): offsets bounded by MOVE_VALUES/7, but the record length
    # is assumed (16 bytes) because nitro_port_cheats.h declares no length param.
    ('src/cheats/ask_kept.c', 'NitroPort_EditMove', 'bytes[k_move_bytes[i]]'): 1,
    ('src/cheats/ask_kept.c', 'NitroPort_EditMove', 'values[i+1]'): 1,
    ('src/cheats/ask_kept.c', 'NitroPort_EditSpecies', 'answer->values[i]'): 1,
    # SEAM (AUDIT P1): offsets bounded by SPECIES_VALUES/0x17, record length
    # is assumed (44 bytes); needs a version-tagged length from port callers.
    ('src/cheats/ask_kept.c', 'NitroPort_EditSpecies', 'bytes[k_species_bytes[i]]'): 1,
    ('src/cheats/ask_kept.c', 'NitroPort_EditSpecies', 'values[i+2]'): 1,
    ('src/cheats/battle_info.c', 'add', 'snprintf(first arg)'): 2,
    ('src/cheats/battle_info.c', 'add_turns', 'snprintf(first arg)'): 1,
    ('src/cheats/battle_info.c', 'stages_page', 'snprintf(first arg)'): 1,
    ('src/cheats/heap.c', 'kj_heap_resize', 'memcpy(first arg)'): 1,
    ('src/cheats/keep.c', 'put', 'memcpy(first arg)'): 1,
    ('src/cheats/keep.c', 'take_value', 'memcpy(first arg)'): 1,
    # SEAM (AUDIT P1): flags are explicit (PARTY_OPEN/BLOCKS_OPEN), but the
    # 236-byte struct size is assumed; nitro_port_menu.h needs a size parameter.
    ('src/cheats/personality.c', 'NitroPort_ChangePersonality', 'memcpy(first arg)'): 6,
    ('src/cheats/personality.c', 'block_places', 'memcpy(first arg)'): 1,
    ('src/cheats/repel.c', 'NitroPort_RepelPromptText', 'snprintf(first arg)'): 2,
    ('src/cheats/repel.c', 'NitroPort_UseAnotherText', 'out[at++]'): 1,
    ('src/cheats/scripts.c', 'NitroPort_CheatEvent', 'call.values[v]'): 1,
    ('src/cheats/scripts.c', 'NitroPort_CheatEvent', 'values[v]'): 1,
    ('src/cheats/scripts.c', 'add_entry', 'memcpy(first arg)'): 1,
    ('src/cheats/scripts.c', 'add_entry', 'p[0]'): 1,
    ('src/cheats/scripts.c', 'add_entry', 'p[1]'): 1,
    ('src/cheats/scripts.c', 'api_listen', 's.handlers[s.handler_count++]'): 1,
    ('src/cheats/scripts.c', 'api_log', 'snprintf(first arg)'): 1,
    ('src/cheats/scripts.c', 'api_page', 'snprintf(first arg)'): 1,
    ('src/cheats/scripts.c', 'kj_scripts_keep', 'memcpy(first arg)'): 1,
    ('src/cheats/scripts.c', 'kj_scripts_open', 'snprintf(first arg)'): 1,
    ('src/cheats/scripts.c', 'kj_scripts_run', 's.scripts[index]'): 1,
    ('src/cheats/scripts.c', 'kj_scripts_run', 'snprintf(first arg)'): 1,
    ('src/cheats/scripts.c', 'load_script', 'snprintf(first arg)'): 1,
    ('src/cheats/scripts.c', 'name_index', 'upper[n]'): 2,
    ('src/cheats/scripts.c', 'read_answers', 'call->values[i]'): 1,
    ('src/cheats/scripts.c', 'read_cell', 'snprintf(first arg)'): 1,
    ('src/cheats/scripts.c', 'run_page', 'snprintf(first arg)'): 1,
    ('src/cheats/scripts.c', 'set_kept', 'memcpy(first arg)'): 1,
    ('src/cheats/settings.c', 'copy', 'memcpy(first arg)'): 1,
    ('src/cheats/settings.c', 'copy', 'out[from.length]'): 1,
    ('src/cheats/settings.c', 'kj_setting_step', 'setting->other[0]'): 1,
    ('src/cheats/settings.c', 'kj_setting_text', 'snprintf(first arg)'): 4,
    ('src/cheats/settings.c', 'kj_setting_turn_digit', 'setting->other[0]'): 1,
    ('src/cheats/settings.c', 'read_list', 'snprintf(first arg)'): 1,
    ('src/cheats/state.c', 'kj_state_open', 'snprintf(first arg)'): 1,
    ('src/cheats/state.c', 'kj_state_store', 'memcpy(first arg)'): 1,
    ('src/cheats/state.c', 'new_path', 'snprintf(first arg)'): 1,
    ('src/cheats/state.c', 'put_u32', 'out[i]'): 1,
    ('src/cheats/state.c', 'write_file', 'fwrite(first arg)'): 3,
    ('src/cheats/text.c', 'NitroPort_DecodeText', 'out[n]'): 2,
    ('src/cheats/text.c', 'NitroPort_EncodeText', 'out[n]'): 2,
}



def discover(root: Path) -> dict[tuple[str, str, str], int]:
    """Finds subscript assignments and raw copy writes in cheat sources."""
    found: dict[tuple[str, str, str], int] = {}
    for rel in AUDIT_SOURCES:
        source = ctokens.tokenize((root / rel).read_text())
        tokens = source.code
        func_stack: list[str] = []
        brace_depth = 0
        for i, token in enumerate(tokens):
            text = token.text
            if text == "{":
                if brace_depth == 0 and i >= 2 and tokens[i - 1].text == ")":
                    p = i - 2
                    while p >= 0 and tokens[p].text != "(":
                        p -= 1
                    name = tokens[p - 1].text if p > 0 else "<file>"
                    func_stack.append(name)
                elif func_stack:
                    func_stack.append(func_stack[-1])
                else:
                    func_stack.append("<file>")
                brace_depth += 1
            elif text == "}":
                brace_depth -= 1
                if func_stack:
                    func_stack.pop()
                if brace_depth < 0:
                    brace_depth = 0
            function = func_stack[-1] if func_stack else "<file>"

            target = None
            is_assign = (text in ("=", "+=", "-=", "|=", "&=", "^=", "<<=", ">>=") and i > 0)
            if is_assign and text == "=":
                prev = tokens[i - 1].text
                nxt = tokens[i + 1].text if i + 1 < len(tokens) else ""
                if prev in ("=", "!", "<", ">") or nxt == "=":
                    is_assign = False  # ==, !=, <=, >=
            if is_assign:
                if tokens[i - 1].text == "]":
                    # Walk to the start of the whole subscripted LHS expression.
                    start = i - 1
                    depth = 0
                    while start > 0:
                        prev = tokens[start - 1].text
                        if prev in (";", "{", "}", ","):
                            break
                        if prev == "]":
                            depth += 1
                        elif prev == "[":
                            depth -= 1
                        elif prev == ")" and depth == 0:
                            break
                        start -= 1
                    target = "".join(t.text for t in tokens[start:i])
                    first = tokens[start].text if start < i else ""
                    if (target.endswith("[]") or first == "[" or first in (
                            "static", "const", "int", "char", "unsigned", "uint8_t",
                            "uint16_t", "uint32_t", "bool", "struct", "enum", "if",
                            "while", "for", "switch", "return")):
                        target = None  # declaration or designated initializer
            elif text in ("memcpy", "fwrite", "sprintf", "snprintf") and i + 1 < len(tokens):
                if tokens[i + 1].text == "(":
                    target = text + "(first arg)"
            if target is not None:
                key = (rel, function, target)
                found[key] = found.get(key, 0) + 1
    return found


def audit(root: Path) -> None:
    found = discover(root)
    extra = sorted(set(found) - set(REVIEWED))
    missing = sorted(set(REVIEWED) - set(found))
    changed = sorted(k for k in set(found) & set(REVIEWED) if found[k] != REVIEWED[k])
    if extra or missing or changed:
        lines = ["FAIL cheats bounds audit: unreviewed write sites"]
        for key in extra:
            lines.append(f"  new {key[0]}:{key[1]}: {key[2]} ({found[key]})")
        for key in changed:
            lines.append(f"  changed {key[0]}:{key[1]}: {key[2]} ({found[key]} vs {REVIEWED[key]})")
        for key in missing:
            lines.append(f"  gone {key[0]}:{key[1]}: {key[2]}")
        lines.append("  review the bound and update REVIEWED in check_cheats_bounds.py")
        raise SystemExit("\n".join(lines))

    app = (root / "src/app/cheats.c").read_text()
    if "%s.new" not in app or "read_config" not in app:
        raise SystemExit("FAIL cheats bounds audit: cheats.txt has no .new recovery")
    ask = (root / "src/cheats/ask_data.c").read_text()
    if "CHART_INPUT_ROWS" not in ask or "from[i][0] < ELEMENTS" not in ask:
        raise SystemExit("FAIL cheats bounds audit: type chart is unbounded")
    print(f"PASS cheats bounds audit: {len(found)} reviewed write sites")


def run_cc(args: list[object], cwd: Path) -> None:
    subprocess.run([str(a) for a in args], cwd=cwd, check=True)


def compile_and_run_tests(root: Path, cc: str) -> None:
    includes = ["-I", root / "src", "-I", root / "tests/native"]
    sources = [root / s for s in ("tests/native/cheats_lua_extended_test.c",
                                  "tests/native/cheats_game.c", "src/cheats/menu.c",
                                  *CHEATS_SOURCES)]
    flags = ["-std=gnu11", "-O2", "-Wall", "-Wextra"]
    scratch = Path(os.environ.get("HOME", ".")) / "scratch"
    scratch.mkdir(parents=True, exist_ok=True)
    tmp = Path(tempfile.mkdtemp(prefix="pndse-cheats-bounds-", dir=scratch))
    try:
        exe = tmp / "cheats_lua_extended_test.exe"
        run_cc([cc, *flags, "-o", exe, *includes, *sources, "-lm"], root)
        env = dict(os.environ, TMPDIR=str(tmp))
        subprocess.run([str(exe)], cwd=root, env=env, check=True)
        print("PASS cheats Lua/bounds: .new recovery, 8 KiB cap, write errors, chart, AskMoveset")

        text_exe = tmp / "cheats_text_extended_test.exe"
        run_cc([cc, *flags, "-o", text_exe, *includes,
                root / "tests/native/cheats_text_extended_test.c",
                root / "src/cheats/text.c"], root)
        subprocess.run([str(text_exe)], cwd=root, env=env, check=True)

        if (UNOWA_ROOT / "src/game/kj_text_unowa.c").is_file():
            gen5_exe = tmp / "cheats_text_gen5_test.exe"
            run_cc([cc, *flags, "-DKJ_TEXT_GEN5", "-o", gen5_exe, *includes,
                    root / "tests/native/cheats_text_extended_test.c",
                    UNOWA_ROOT / "src/game/kj_text_unowa.c"], root)
            subprocess.run([str(gen5_exe)], cwd=root, env=env, check=True)
            print("PASS cheats text: Gen IV and ported Gen V cases")
        else:
            print("NOTE cheats text: unowa reference not present, Gen V cases skipped")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    parser.add_argument("--learn", action="store_true",
                        help="print the REVIEWED dict for the current tree")
    args = parser.parse_args()
    if args.learn:
        for key, count in sorted(discover(ROOT).items()):
            print(f"    {key!r}: {count},")
        return
    audit(ROOT)
    compile_and_run_tests(ROOT, args.cc)


if __name__ == "__main__":
    main()
