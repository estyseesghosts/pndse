"""Finds the starting saves, whatever file they are in, by their contents.

Saves are other people's games, so none are committed. saves.toml names each
one by the SHA-256 of its raw 512 KiB, and this finds it in the folders that
the local settings list, unpacking DeSmuME and No$GBA files on the way.
"""

from __future__ import annotations

from collections.abc import Iterable
import hashlib
from pathlib import Path
import struct

RAW_SIZE = 0x80000
_DSV_FOOTER = 0x7A
_NOCASH_MAGIC = b"NocashGbaBackupMediaSavDataFile"
_SUFFIXES = {".sav", ".dsv"}


class SaveError(ValueError):
    """A file that is not a save this can read."""


def _unpack_nocash(data: bytes) -> bytes:
    """Unpacks a No$GBA save: runs and literals after an 0x50 byte header."""
    method, packed, size = struct.unpack_from("<III", data, 0x44)
    if method == 0:
        return data[0x4C:0x4C + packed]
    out = bytearray()
    at = 0x50
    while at < len(data) and data[at] != 0:
        control = data[at]
        if control == 0x80:
            value, count = data[at + 1], data[at + 2] | data[at + 3] << 8
            out += bytes([value]) * count
            at += 4
        elif control > 0x80:
            out += bytes([data[at + 1]]) * (control - 0x80)
            at += 2
        else:
            out += data[at + 1:at + 1 + control]
            at += 1 + control
    if len(out) != size:
        raise SaveError(f"unpacked to {len(out)} bytes, not {size}")
    return bytes(out)


def read_raw(path: Path) -> bytes:
    """Returns a save's 512 KiB, taken out of its container if it has one.

    Raises:
        SaveError: If the file is none of the formats known here.
    """
    data = path.read_bytes()
    if data.startswith(_NOCASH_MAGIC):
        data = _unpack_nocash(data)
    elif len(data) == RAW_SIZE + _DSV_FOOTER:
        data = data[:RAW_SIZE]
    if len(data) != RAW_SIZE:
        raise SaveError(f"{len(data)} bytes is not a save: {path}")
    return data


def find(folders: Iterable[Path], wanted: set[str]) -> dict[str, Path]:
    """Returns the file holding each wanted SHA-256, for those that exist."""
    found: dict[str, Path] = {}
    for folder in folders:
        for path in sorted(folder.expanduser().rglob("*")):
            if path.suffix.lower() not in _SUFFIXES or not path.is_file():
                continue
            try:
                digest = hashlib.sha256(read_raw(path)).hexdigest()
            except (SaveError, struct.error, IndexError):
                continue
            if digest in wanted:
                found.setdefault(digest, path)
    return found
