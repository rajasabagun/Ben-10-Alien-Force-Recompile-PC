"""Generate a WiiCompiled function map from the matching disc's Game.elf."""
import argparse
from pathlib import Path
from struct import unpack_from

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("disc", type=Path, help="extracted data partition")
parser.add_argument("output", type=Path)
args = parser.parse_args()

dol = (args.disc / "sys/main.dol").read_bytes()
elf = (args.disc / "files/Game.elf").read_bytes()
if elf[:7] != b"\x7fELF\x01\x02\x01" or unpack_from(">H", elf, 18)[0] != 20:
    raise SystemExit("Expected a big-endian PowerPC ELF32.")
entry, = unpack_from(">I", dol, 0xE0)
elf_entry, = unpack_from(">I", elf, 24)
if entry != elf_entry:
    raise SystemExit("ELF and DOL entry points differ.")

dol_text = {
    address: dol[offset:offset + size]
    for offset, address, size in zip(
        unpack_from(">7I", dol),
        unpack_from(">7I", dol, 0x48),
        unpack_from(">7I", dol, 0x90),
    )
    if size
}
shoff, = unpack_from(">I", elf, 32)
shentsize, shnum = unpack_from(">HH", elf, 46)
sections = [unpack_from(">10I", elf, shoff + i * shentsize) for i in range(shnum)]
text_indices = set()
for index, (_, kind, flags, address, offset, size, *_) in enumerate(sections):
    if kind == 1 and flags & 4 and size:
        if not dol_text.get(address, b"").startswith(elf[offset:offset + size]):
            raise SystemExit(f"Executable section at {address:08x} differs from the DOL.")
        text_indices.add(index)
if len(text_indices) != len(dol_text):
    raise SystemExit("ELF executable sections do not cover all DOL text sections.")

symbols = {}
for _, kind, _, _, offset, size, link, _, _, stride in sections:
    if kind != 2:
        continue
    strings = sections[link][4]
    for pos in range(offset, offset + size, stride):
        name, address, length, info, _, section = unpack_from(">IIIBBH", elf, pos)
        if info & 15 != 2 or section not in text_indices or not name or not length:
            continue
        start = strings + name
        label = elf[start:elf.index(0, start)].decode("ascii", errors="replace")
        binding = info >> 4
        previous = symbols.get(address)
        if previous is None or binding > previous[0]:
            symbols[address] = (binding, label)
if entry not in symbols:
    raise SystemExit("Missing function symbol for the DOL entry point.")

args.output.parent.mkdir(parents=True, exist_ok=True)
args.output.write_text(
    "".join(f"{address:08x} {label}\n" for address, (_, label) in sorted(symbols.items())),
    encoding="utf-8",
)
print(f"Wrote {len(symbols):,} function starts to {args.output}")
