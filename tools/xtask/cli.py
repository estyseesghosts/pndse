"""Parses the command line and runs a command."""

from __future__ import annotations

import argparse
from collections.abc import Sequence
import os
import pathlib

from xtask import check_tools
from xtask import config as config_lib
from xtask import engine
from xtask import files
from xtask import lint
from xtask import report
from xtask import runner
from xtask import tools

_MAX_DEFAULT_JOBS = 8


def _positive(text: str) -> int:
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError("must be at least 1")
    return value


def _parser() -> argparse.ArgumentParser:
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--json", action="store_true", help="print JSON")
    common.add_argument("--changed",
                        action="store_true",
                        help="only look at changed files")
    common.add_argument("--jobs",
                        type=_positive,
                        default=min(os.cpu_count() or 1, _MAX_DEFAULT_JOBS))
    parser = argparse.ArgumentParser(prog="xtask",
                                     description="Code quality commands.")
    commands = parser.add_subparsers(dest="command", required=True)
    for name, text in (
        ("fmt", "format sources with clang-format"),
        ("lint", "run the static checks"),
        ("test", "run the test suites"),
        ("check", "lint and test"),
        ("build", "run the configured build"),
        ("ci", "check, and build with --full"),
        ("doctor", "list the tools and what is missing"),
        ("engine-sync", "replace engine/ with a commit of pndse"),
    ):
        sub = commands.add_parser(name, help=text, parents=[common])
        if name == "test":
            sub.add_argument("suites", nargs="*", help="default: all")
        elif name == "ci":
            sub.add_argument("--full", action="store_true")
        elif name == "engine-sync":
            sub.add_argument("source", type=pathlib.Path)
            sub.add_argument("--rev", help="default: @- (jj) or HEAD (git)")
            sub.add_argument("--url", help="default: the origin remote")
            sub.add_argument("--force",
                             action="store_true",
                             help="discard local edits in engine/")
    return parser


def _context(args: argparse.Namespace,
             root: pathlib.Path) -> files.Context:
    config = config_lib.load(root)
    changed = frozenset(files.changed(root)) if args.changed else None
    return files.Context(root, config, args.jobs,
                         tuple(files.discover(root, config)), changed)


def _dispatch(args: argparse.Namespace) -> list[report.Result]:
    if args.command == "doctor":
        return tools.doctor()
    root = config_lib.find_root(pathlib.Path.cwd())
    if args.command == "engine-sync":
        return [
            engine.sync(root, args.source, args.rev, args.url, args.force)
        ]
    context = _context(args, root)
    if args.command == "fmt":
        return [check_tools.write_fmt(context)]
    if args.command == "lint":
        return lint.run(context)
    if args.command == "test":
        return runner.run_tests(context, args.suites, args.json)
    if args.command == "build":
        if not context.config.build.command:
            raise config_lib.ConfigError("no build command is configured")
        return [runner.run_build(context, args.json)]
    results = lint.run(context)
    results += runner.run_tests(context, [], args.json)
    if args.command == "ci" and args.full:
        if context.config.build.command:
            results.append(runner.run_build(context, args.json))
        else:
            results.append(
                report.Result("build",
                              report.NOT_APPLICABLE,
                              notes=["no build command is configured"]))
    return results


def main(argv: Sequence[str]) -> int:
    """Runs one command and returns the process exit code."""
    args = _parser().parse_args(argv)
    try:
        results = _dispatch(args)
    except config_lib.ConfigError as e:
        print(f"xtask: error: {e}", flush=True)
        return report.EXIT_USAGE
    if args.json:
        print(report.render_json(args.command, results))
    else:
        print(report.render_text(results), flush=True)
    return report.exit_code(results)
