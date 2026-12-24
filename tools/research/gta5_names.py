"""Makes src/games/gta5/data/names.txt: names of GTA V's data, of which the game's files hold only hashes.

    python -I gta5_names.py <CodeWalker source folder> <output file>

The names were collected by the makers of CodeWalker (github.com/dexyfex/CodeWalker) over the years. Only
those are taken that really have the hash they are listed with.
"""

import re
import sys
from pathlib import Path

HEADER = """\
# Names of GTA V's data, one per line. The game's files hold only their hashes ("joaat").
# Collected by the CodeWalker project, the tuning kits by us; made with tools/research/gta5_names.py.
"""

# Tuning kits in carcols.ymt, worked out from the hashes there: "<number>_<car>_modkit".
KITS = """\
0_bike 0_default 0_sport 0_suv 1_dubsta 2_futo 3_feltzer2 4_akuma 5_tailgater 6_buffalo 7_bodhi2
8_cavalcade 9_police3 11_ninef2 12_daemon 13_ztype 14_double 15_baller 16_youga 17_asea 18_buccaneer
19_surge 20_ratloader 21_surano 22_jackal 23_dubsta2 24_phoenix 26_ninef 27_dominator 28_felon
29_penumbra 30_blista 31_elegy2 32_voltic 33_gresley 34_issi2 35_bjxl 36_landstalker 37_premier
38_ruiner 39_sultan 40_serrano 42_pcj 43_rebel 44_fusilade 45_sentinel 46_banshee 47_schafter2
48_khamelion 49_primo 50_prairie 51_comet2 52_vigero 53_schwarzer 54_sandking 55_sandking2 56_sentinel2
57_hotknife 58_bagger 59_manana 60_tornado 61_buffalo2 62_peyote 63_entityxf 64_coquette 66_cheetah
67_sabregt 68_oracle2 69_zion 70_zion2 71_intruder 72_carbonizzare 73_rapidgt 74_vacca 75_infernus
76_rapidgt2 77_bati2 78_sanchez 79_stunt 80_shamal 81_rumpo 82_polmav 251_cuban800 312_patriot
507_picador
"""


def joaat(name: str) -> int:
    value = 0
    for byte in name.encode("utf-8"):
        value = (value + byte) & 0xFFFFFFFF
        value = (value + (value << 10)) & 0xFFFFFFFF
        value ^= value >> 6
    value = (value + (value << 3)) & 0xFFFFFFFF
    value ^= value >> 11
    return (value + (value << 15)) & 0xFFFFFFFF


def checked_names(source: str) -> set[str]:
    """The members of C# enums whose value is the hash of their name (as written, or in lower case)."""
    pairs = re.findall(r"^\s*@?([A-Za-z_]\w*)\s*=\s*(0x[0-9A-Fa-f]+|\d+)\s*,", source, re.MULTILINE)
    return {name for name, value in pairs if int(value, 0) in (joaat(name), joaat(name.lower()))}


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    core = Path(sys.argv[1]) / "CodeWalker.Core"
    names: set[str] = set()
    for file in ("GameFiles/MetaTypes/MetaNames.cs", "GameFiles/Resources/ShaderParams.cs"):
        names |= checked_names((core / file).read_text(encoding="utf-8-sig"))
    for line in (core / "strings.txt").read_text(encoding="utf-8-sig", errors="replace").splitlines():
        name = line.strip()
        if name and not name.startswith("//") and " " not in name:
            names.add(name)
    names |= {kit + "_modkit" for kit in KITS.split()}
    output = Path(sys.argv[2])
    output.write_text(HEADER + "\n".join(sorted(names, key=lambda n: (n.lower(), n))) + "\n", encoding="utf-8",
                      newline="\n")
    print(f"{output}: {len(names)} names")


if __name__ == "__main__":
    main()
