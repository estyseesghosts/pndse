"""A port's pinned copy of this engine: verifying it and replacing it."""

from __future__ import annotations

from collections.abc import Iterator
import hashlib
import io
import os
import pathlib
import shutil
import subprocess
import tarfile
import tempfile
import tomllib

from xtask import config as config_lib
from xtask import files
from xtask import report

ENGINE_DIR = "engine"
LOCK_NAME = "engine.lock"
_IGNORED_DIRS = frozenset({"build", "__pycache__"})
# Top-level entries of the engine that a port does not carry.
_NOT_COPIED = ("tests", ".github", ".gitignore", "xtask.toml")


def _entries(directory: pathlib.Path) -> Iterator[tuple[str, bytes]]:
    for parent, subdirs, names in os.walk(directory):
        links = [d for d in subdirs if os.path.islink(os.path.join(parent, d))]
        subdirs[:] = [d for d in subdirs if d not in _IGNORED_DIRS]
        for name in names + links:
            path = pathlib.Path(parent, name)
            relative = path.relative_to(directory).as_posix()
            if path.is_symlink():
                yield relative, b"link:" + os.fsencode(os.readlink(path))
            else:
                yield relative, b"file:" + path.read_bytes()


def tree_hash(directory: pathlib.Path) -> str:
    """Hashes the sorted relative paths and contents below a directory."""
    digest = hashlib.sha256()
    for relative, content in sorted(_entries(directory)):
        digest.update(f"{relative}\0{len(content)}\0".encode())
        digest.update(content)
    return f"sha256:{digest.hexdigest()}"


def _read_lock(path: pathlib.Path) -> dict[str, str]:
    try:
        with open(path, "rb") as f:
            lock = tomllib.load(f)
    except (OSError, tomllib.TOMLDecodeError) as e:
        raise config_lib.ConfigError(f"cannot load {path}: {e}") from e
    if not all(isinstance(lock.get(k), str) for k in ("commit", "tree")):
        raise config_lib.ConfigError(f"{path} needs commit and tree strings")
    return lock


def check_engine_pin(context: files.Context) -> report.Result:
    """A port's engine/ is exactly what engine.lock records."""
    name = "engine-pin"
    directory = context.root / ENGINE_DIR
    lock_path = context.root / LOCK_NAME
    if not lock_path.is_file():
        return report.Result(name,
                             report.NOT_APPLICABLE,
                             notes=[f"no {LOCK_NAME}"])
    lock = _read_lock(lock_path)
    if not directory.is_dir():
        message = f"{LOCK_NAME} exists but {ENGINE_DIR}/ does not"
    elif tree_hash(directory) != lock["tree"]:
        message = (f"differs from commit {lock['commit']}; change pndse, "
                   "then run engine-sync")
    else:
        return report.from_findings(name, [])
    return report.from_findings(name, [report.Finding(ENGINE_DIR, message)])


def _run(args: list[str]) -> bytes:
    try:
        return subprocess.run(args, check=True, capture_output=True).stdout
    except (OSError, subprocess.CalledProcessError) as e:
        detail = (getattr(e, "stderr", None) or b"").decode(errors="replace")
        raise config_lib.ConfigError(
            f"{' '.join(args)} failed: {detail.strip() or e}") from e


def _resolve(source: pathlib.Path,
             revision: str | None) -> tuple[list[str], str]:
    """Returns the git command for a checkout and the commit to copy."""
    if (source / ".jj").is_dir():
        jj = ["jj", "--no-pager", "-R", str(source)]
        git_dir = _run([*jj, "git", "root"]).decode().strip()
        commits = _run([
            *jj, "log", "--no-graph", "-r", revision or "@-", "-T",
            'commit_id ++ "\\n"'
        ]).decode().split()
        if len(commits) != 1:
            raise config_lib.ConfigError(
                f"revision {revision or '@-'} names {len(commits)} commits")
        return ["git", f"--git-dir={git_dir}"], commits[0]
    git = ["git", "-C", str(source)]
    commit = _run(
        [*git, "rev-parse", "--verify", f"{revision or 'HEAD'}^{{commit}}"])
    return git, commit.decode().strip()


def _extract(archive: bytes, destination: pathlib.Path) -> None:
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        members = [
            m for m in tar.getmembers()
            if m.name.split("/", 1)[0] not in _NOT_COPIED
        ]
        # Older 3.11 releases have no extraction filters.
        if hasattr(tarfile, "data_filter"):
            tar.extractall(destination, members=members, filter="data")
        else:
            tar.extractall(destination, members=members)


def sync(root: pathlib.Path,
         source: pathlib.Path,
         revision: str | None = None,
         url: str | None = None,
         force: bool = False) -> report.Result:
    """Replaces root/engine with a commit of the engine and pins it.

    Args:
        root: The port's repository root.
        source: A jj or git checkout of the engine.
        revision: What to copy; the default is @- under jj, else HEAD.
        url: The repository to record; the default is the origin remote.
        force: Discard local edits to a pinned engine/.

    Returns:
        A passing result describing what was copied.

    Raises:
        config_lib.ConfigError: The source cannot be read, or copying would
          discard local edits.
    """
    source = source.resolve()
    if not source.is_dir() or source == root.resolve():
        raise config_lib.ConfigError(f"not an engine checkout: {source}")
    directory = root / ENGINE_DIR
    lock_path = root / LOCK_NAME
    if directory.is_dir() and lock_path.is_file() and not force:
        if tree_hash(directory) != _read_lock(lock_path)["tree"]:
            raise config_lib.ConfigError(
                f"{ENGINE_DIR}/ has edits that are not in {LOCK_NAME}; move "
                "them to the engine first, or pass --force to discard them")
    git, commit = _resolve(source, revision)
    if url is None:
        try:
            url = _run([*git, "remote", "get-url",
                        "origin"]).decode().strip()
        except config_lib.ConfigError as e:
            raise config_lib.ConfigError(
                f"{source} has no origin remote; pass --url") from e
    archive = _run([*git, "archive", "--format=tar", commit])
    with tempfile.TemporaryDirectory(prefix=".engine-sync-", dir=root) as tmp:
        staged = pathlib.Path(tmp, ENGINE_DIR)
        staged.mkdir()
        _extract(archive, staged)
        digest = tree_hash(staged)
        if directory.exists():
            shutil.rmtree(directory)
        staged.rename(directory)
    escaped = url.replace("\\", "\\\\").replace('"', '\\"')
    lock_path.write_text(
        "# Written by `xtask engine-sync`; do not edit.\n"
        f'repository = "{escaped}"\n'
        f'commit = "{commit}"\n'
        f'tree = "{digest}"\n',
        encoding="utf-8")
    return report.Result("engine-sync",
                         report.PASS,
                         notes=[f"{ENGINE_DIR}/ is now {commit}"])
