# Quality checks

One tool, `tools/xtask`, runs every check here and in the ports. Run it from the
repository root with `python tools/xtask check`, or from a port with
`python engine/tools/xtask check`. It needs Python 3.11 or newer and nothing
from PyPI. Its settings are in the nearest `xtask.toml`.

The commands are what they sound like. `lint` reads the code, `test` runs the
suites (`test host`, `test sanitizers` and `test tools` pick one), `check` does
both, `fmt` rewrites with clang-format, `build` runs the configured build, `ci`
is `check` plus the build when you add `--full`, and `doctor` lists the tools on
this machine. `--changed` narrows the checks to files you touched, `--json` is
for scripts, and `--jobs` caps how much runs at once.

A check that could not run says NOT RUN and the tool exits 75. It never counts
as a pass. Findings exit 1, and a broken command line or configuration exits 2.
Formatting wants clang-format 18.1.8 exactly, header checks want devkitARM and
libctru, and the sanitizers want a gcc that ships their runtime. The
`devkitpro/devkitarm` container has the last two.

The static checks are few. No source file passes 1500 lines. C is formatted,
braces every control body, includes its own header first, and has headers that
are guarded and compile on their own. Projects can ban patterns by path.

Old violations are listed in `xtask.toml`, per file, and the lists only shrink.
Going over a number fails. So does keeping an entry for a file that is now
clean, so delete it when you finish one.

A port never edits its `engine` folder. Change pndse, commit there, then run
`python engine/tools/xtask engine-sync ../pndse` from the port. That copies the
commit, leaves out tests, CI files and `xtask.toml`, and writes `engine.lock`. The
`engine-pin` check fails when the folder and the lock disagree.
