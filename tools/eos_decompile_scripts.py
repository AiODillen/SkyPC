#!/usr/bin/env python3
"""Developer-only: decompile every SCRIPT/*.ssb of the user's ROM to ExplorerScript (.exps) in OUT (outside the repo).

Needs skytemple-files (GPL-3.0, not shipped): `python3 -m venv /tmp/stvenv && /tmp/stvenv/bin/pip install skytemple-files`,
then `/tmp/stvenv/bin/python tools/eos_decompile_scripts.py ROM OUT`. COMMON/unionall.exps holds the story routines
(`coro EVENT_M05_01_02 { ... }`) that `--acting-at-frame F common/NAME` starts. The output is game data: never commit it.
"""
import os
import sys

from ndspy.rom import NintendoDSRom
from skytemple_files.common.types.file_types import FileType
from skytemple_files.common.util import get_ppmdu_config_for_rom


def walk(folder, prefix):
    for name in folder.files:
        yield prefix + name
    for name, sub in folder.folders:
        yield from walk(sub, prefix + name + "/")


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    rom = NintendoDSRom.fromFile(sys.argv[1])
    config = get_ppmdu_config_for_rom(rom)
    count = 0
    for path in walk(rom.filenames, ""):
        if not (path.startswith("SCRIPT/") and path.endswith(".ssb")):
            continue
        try:
            source, _ = FileType.SSB.deserialize(rom.getFileByName(path), config).to_explorerscript()
        except Exception as error:  # (keep going: one bad script should not stop the rest)
            source = f"// failed: {error}\n"
        target = os.path.join(sys.argv[2], path[len("SCRIPT/"):-len(".ssb")] + ".exps")
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, "w") as out:
            out.write(source)
        count += 1
    print(count, "scripts")


if __name__ == "__main__":
    main()
