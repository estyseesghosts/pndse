"""Save-file import and damage cases, for every port.

The port code (port_save_import.c, port_card.c) is the truth here:
containers are recognised by content, converted once to a raw
image, and the original is kept byte for byte as `.orig`.
Malformed or truncated inputs are rejected and the original is
retained; they are never read as blank saves. A rejected import
fails card startup, so no menu is reached and nothing is written.
"""

from __future__ import annotations

import struct

import case
import steps


def _newer_half(data: bytes) -> int:
    """Returns 0 or 1, the half holding the newer save copy.

    Each 256 KiB half's footer carries a u32 counter at +0x28.
    The half with the larger counter is the one the game loads:
    damage there fails its block checksums and the other copy
    is used. In the source saves pt-lucky-6's counters are 1
    and 17, so the second half is newer; hg-master-2's are 50
    and 46, so the first half is. Neither pair is near a wrap.
    """
    first = struct.unpack_from("<I", data, 0x28)[0]
    second = struct.unpack_from("<I", data, 0x40000 + 0x28)[0]
    return 0 if first >= second else 1


def _damage_newer(data: bytes) -> bytes:
    """Flips bytes inside the newer copy only."""
    out = bytearray(data)
    base = _newer_half(data) * 0x40000
    for at in range(base + 0x100, base + 0x110):
        out[at] ^= 0xFF
    return bytes(out)


def _truncate(data: bytes) -> bytes:
    """Cuts the save to 100000 bytes."""
    return data[:100000]


case.add("hg/import-nocash",
         case.Start("hg-master-2"), steps.imported, verbatim=True)
case.add("hg/import-dsv",
         case.Start("hg-lyra-enigma"), steps.imported, verbatim=True)
# "Pokemon Platinum (U).SAV" is a DeSmuME file (512 KiB + footer),
# not No$GBA packed, and its party has two illegal Pokemon
# (Luxray, Mewtwo) that an untouched file cannot shed. Skipped.
case.add("hg/damaged-newer-copy",
         case.Start("hg-master-2"), steps.backup_copy,
         damage=_damage_newer)
case.add("pt/damaged-newer-copy",
         case.Start("pt-lucky-6"), steps.backup_copy,
         damage=_damage_newer)
# A truncated file is not a container the importer accepts: it
# rejects it, fails startup and leaves the file untouched. See
# steps.unreadable for why that is what these cases check.
case.add("hg/truncated",
         case.Start("hg-master-2"), steps.unreadable,
         damage=_truncate)
case.add("pt/truncated",
         case.Start("pt-lucky-6"), steps.unreadable, damage=_truncate)
case.add("hg/garbage",
         case.Start("hg-master-2"), steps.unreadable,
         damage=lambda data: b"\xa5" * len(data))
