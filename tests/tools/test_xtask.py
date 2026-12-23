"""Runs tools/xtask against small throwaway repositories.

The formatter and the ARM compiler are replaced by stand-ins, so this needs
only Python, git and a host gcc: python tests/tools/test_xtask.py
"""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

XTASK = Path(__file__).resolve().parents[2] / "tools/xtask"

FAKE_CLANG_FORMAT = """\
import sys
if "--version" in sys.argv:
    print("clang-format version VERSION")
    sys.exit(0)
paths = [a for a in sys.argv[1:] if not a.startswith("-")]
status = 0
for path in paths:
    text = open(path).read()
    if "-i" in sys.argv:
        open(path, "w").write(text.replace("BADFMT", "GOOD"))
        continue
    for number, line in enumerate(text.splitlines(), 1):
        if "BADFMT" in line:
            print(f"{path}:{number}:1: error: code should be clang-formatted",
                  file=sys.stderr)
            status = 1
sys.exit(status)
"""

FAKE_ARM_GCC = """\
import os
import sys
skip = ("-march", "-mtune", "-mf")
args = [a for a in sys.argv[1:] if not a.startswith(skip)]
os.execvp("gcc", ["gcc", *args])
"""

GUARDED = "#ifndef A_H\n#define A_H\nint a(void);\n#endif\n"


class FixtureCase(unittest.TestCase):
    """A temporary repository and a way to run xtask in it."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="xtask-test-")
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)
        self.root = self.tmp / "repo"
        self.root.mkdir()
        self.write("libctru/3ds.h", "", base=self.tmp)
        self.env = {
            k: v for k, v in os.environ.items()
            if k not in ("CI", "GITHUB_BASE_SHA", "BASE_SHA")
        }
        self.env.update(
            CLANG_FORMAT=self.program("clang-format", FAKE_CLANG_FORMAT),
            XTASK_ARM_GCC=self.program("arm-gcc", FAKE_ARM_GCC),
            LIBCTRU_INCLUDE=str(self.tmp / "libctru"),
            GIT_AUTHOR_NAME="terezi",
            GIT_AUTHOR_EMAIL="jules@foxtails.me",
            GIT_COMMITTER_NAME="terezi",
            GIT_COMMITTER_EMAIL="jules@foxtails.me")

    def program(self, name, source, version="18.1.8"):
        path = self.tmp / name
        path.write_text(f"#!{sys.executable}\n" +
                        source.replace("VERSION", version))
        path.chmod(0o755)
        return str(path)

    def write(self, path, text, base=None):
        target = (base or self.root) / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text)

    def configure(self, check, extra=""):
        self.write("xtask.toml", f'source_dirs = ["src"]\n'
                   f'include_dirs = ["src"]\nchecks = ["{check}"]\n{extra}')
        self.write(".clang-format", "BasedOnStyle: LLVM\n")
        (self.root / "src").mkdir(exist_ok=True)

    def xtask(self, *args, root=None):
        return subprocess.run([sys.executable, str(XTASK), *args],
                              cwd=root or self.root,
                              env=self.env,
                              check=False,
                              capture_output=True,
                              text=True)

    def lint(self, status, code, *args, root=None):
        """Runs lint, checks its one result, and returns the messages."""
        done = self.xtask("lint", "--json", *args, root=root)
        self.assertEqual(done.returncode, code, done.stdout + done.stderr)
        (result,) = json.loads(done.stdout)["results"]
        self.assertEqual(result["status"], status, result)
        return [f"{f['path']}: {f['message']}" for f in result["findings"]]

    def git(self, root, *args):
        return subprocess.run(["git", "-C", str(root), *args],
                              env=self.env,
                              check=True,
                              capture_output=True,
                              text=True).stdout.strip()


class LineLimitTest(FixtureCase):

    def check(self, lines, extra=""):
        self.configure("line-limit", "line_limit = 3\n" + extra)
        self.write("src/a.py", "x = 1\n" * lines)

    def test_pass_and_fail(self):
        self.check(3)
        self.lint("pass", 0)
        self.check(4)
        self.lint("FAIL", 1)

    def test_exception_only_shrinks(self):
        extra = '[line_limit_exceptions]\n"src/a.py" = 5\n'
        for lines, status, code in ((5, "pass", 0), (4, "pass", 0),
                                    (6, "FAIL", 1), (3, "FAIL", 1)):
            with self.subTest(lines=lines):
                self.check(lines, extra)
                self.lint(status, code)


class FmtTest(FixtureCase):

    def test_pass_fail_and_write(self):
        self.configure("fmt")
        self.write("src/a.c", "int a;\n")
        self.lint("pass", 0)
        self.write("src/a.c", "int BADFMT;\n")
        self.lint("FAIL", 1)
        self.assertEqual(self.xtask("fmt").returncode, 0)
        self.lint("pass", 0)

    def test_baseline(self):
        self.configure("fmt", '[baseline.fmt]\n"src/a.c" = 1\n')
        self.write("src/a.c", "int BADFMT;\n")
        self.lint("pass", 0)
        self.write("src/a.c", "int BADFMT;\nint BADFMT2;\n")
        self.lint("FAIL", 1)
        self.write("src/a.c", "int a;\n")
        self.assertIn("remove", self.lint("FAIL", 1)[0])

    def test_wrong_version_is_not_run(self):
        self.configure("fmt")
        self.env["CLANG_FORMAT"] = self.program("old", FAKE_CLANG_FORMAT,
                                                "19.1.7")
        self.lint("NOT RUN", 75)
        self.assertEqual(self.xtask("fmt").returncode, 75)


class UnbracedTest(FixtureCase):

    def found(self, code):
        self.configure("unbraced")
        self.write("src/a.c", code)
        done = self.xtask("lint", "--json")
        return [f["line"] for f in json.loads(done.stdout)["results"][0]
                ["findings"]]

    def test_braced_code_passes(self):
        self.configure("unbraced")
        self.write(
            "src/a.c", "void f(int x) {\n"
            "    // if (x) return;\n"
            "    /* while (x)\n       x--; */\n"
            '    const char *s = "if (x) y();";\n'
            "    if (x &&\n        (x > 1)) {\n    } else if (x) {\n"
            "    } else {\n    }\n"
            "    do {\n    } while (x);\n"
            "    for (;;) /* why */ {\n    }\n"
            "#if defined(A) && (B)\n#endif\n}\n"
            "#define RUN(x) do { x; } while (0)\n")
        self.lint("pass", 0)

    def test_unbraced_bodies_fail(self):
        for code, line in (
            ("if (x) return;\n", 1),
            ("if (x &&\n    y)\n    z();\n", 1),
            ("if (x) {\n} else\n    z();\n", 2),
            ("do\n    x++;\nwhile (x);\n", 1),
            ("for (i = 0; i < 2; ++i) x[i] = '{';\n", 1),
            ("while (*p++);\n", 1),
            ("#define M(x) if (x) f()\n", 1),
        ):
            with self.subTest(code=code):
                self.assertEqual(self.found(f"{code}"), [line])


class OwnHeaderTest(FixtureCase):

    def test_pass_and_fail(self):
        self.configure("own-header")
        self.write("src/a.h", GUARDED)
        self.write("src/a.c", '/* c */\n#include "a.h"\n#include <stdio.h>\n')
        self.lint("pass", 0)
        self.write("src/a.c", '#include <stdio.h>\n#include "a.h"\n')
        self.lint("FAIL", 1)

    def test_changed_header_checks_its_source(self):
        self.configure("own-header")
        self.write("src/a.c", "#include <stdio.h>\n")
        self.git(self.root, "init", "-q")
        self.git(self.root, "add", "-A")
        self.git(self.root, "commit", "-qm", "base")
        self.lint("pass", 0, "--changed")
        self.write("src/a.h", GUARDED)
        self.lint("FAIL", 1, "--changed")


class HeadersTest(FixtureCase):

    def test_pass_and_fail(self):
        self.configure("headers")
        self.write("src/a.h", "#include <stddef.h>\nsize_t a(void);\n")
        self.lint("pass", 0)
        self.write("src/a.h", "size_t a(void);\n")
        self.assertIn("src/a.h", self.lint("FAIL", 1)[0])

    def test_no_compiler_is_not_run(self):
        self.configure("headers")
        self.env["XTASK_ARM_GCC"] = str(self.tmp / "absent")
        self.lint("NOT RUN", 75)


class GuardsTest(FixtureCase):

    def test_pass_and_fail(self):
        self.configure("guards")
        nested = "#if !defined(A_H)\n#define A_H\n#ifdef B\n#endif\n#endif"
        for text in (GUARDED, "/* c */\n#pragma once\nint a;\n", nested):
            with self.subTest(text=text):
                self.write("src/a.h", text)
                self.lint("pass", 0)
        for text in ("int a;\n", "#ifndef A_H\n#define B_H\n#endif\n",
                     GUARDED + "int b;\n",
                     "#ifndef A\n#define A\n#endif\n#ifdef B\n#endif\n"):
            with self.subTest(text=text):
                self.write("src/a.h", text)
                self.lint("FAIL", 1)


class ForbiddenTest(FixtureCase):

    def test_pass_and_fail(self):
        self.configure(
            "forbidden", "[[forbidden]]\npath = '\\.c$'\n"
            "pattern = 'sprintf\\('\nreason = 'use snprintf'\n")
        self.write("src/a.c", "snprintf(a, 1, b);\n")
        self.write("src/a.h", "sprintf(a, b);\n")
        self.lint("pass", 0)
        self.write("src/a.c", "sprintf(a, b);\n")
        self.assertEqual(self.lint("FAIL", 1), ["src/a.c: use snprintf"])


class EngineTest(FixtureCase):

    def setUp(self):
        super().setUp()
        self.engine = self.tmp / "pndse"
        for path in ("src/a.c", "tests/t.py", ".github/w.yml", ".gitignore",
                     "src/compat/tests/kept.c"):
            self.write(path, f"{path}\n", base=self.engine)
        self.git(self.engine, "init", "-q")
        self.commit()
        self.git(self.engine, "remote", "add", "origin",
                 "https://example.invalid/pndse")
        self.configure("engine-pin")

    def commit(self):
        self.git(self.engine, "add", "-A")
        self.git(self.engine, "commit", "-qm", "engine")

    def sync(self, *args):
        return self.xtask("engine-sync", str(self.engine), *args)

    def test_round_trip(self):
        self.lint("n/a", 0)
        done = self.sync()
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        engine = self.root / "engine"
        copied = sorted(p.relative_to(engine).as_posix()
                        for p in engine.rglob("*") if p.is_file())
        self.assertEqual(copied, ["src/a.c", "src/compat/tests/kept.c"])
        lock = (self.root / "engine.lock").read_text()
        self.assertIn(self.git(self.engine, "rev-parse", "HEAD"), lock)
        self.assertIn("https://example.invalid/pndse", lock)
        self.write("engine/build/out.o", "ignored")
        self.write("engine/tools/__pycache__/a.pyc", "ignored")
        self.lint("pass", 0)

        self.write("engine/src/a.c", "local edit\n")
        self.lint("FAIL", 1)
        self.assertEqual(self.sync().returncode, 2)
        self.assertEqual(self.sync("--force").returncode, 0)
        self.lint("pass", 0)

        self.write("src/a.c", "new\n", base=self.engine)
        self.commit()
        self.assertEqual(self.sync("--rev", "HEAD").returncode, 0)
        self.assertEqual((engine / "src/a.c").read_text(), "new\n")


class CommandTest(FixtureCase):

    def test_bad_config_is_a_usage_error(self):
        self.configure("no-such-check")
        self.assertEqual(self.xtask("lint").returncode, 2)

    def test_suite_exit_statuses(self):
        for status, code in ((0, 0), (1, 1), (75, 75)):
            with self.subTest(status=status):
                self.configure(
                    "guards", "[tests.t]\ncommand = ['python', '-c', "
                    f"'raise SystemExit({status})']\n")
                self.assertEqual(self.xtask("test").returncode, code)

    def test_missing_requirement_is_not_run(self):
        self.configure(
            "guards", "[tests.t]\ncommand = ['python', '-V']\n"
            "requires = ['no-such-program']\n")
        done = self.xtask("check")
        self.assertEqual(done.returncode, 75, done.stdout)
        self.assertIn("NOT RUN  t", done.stdout)


if __name__ == "__main__":
    unittest.main()
