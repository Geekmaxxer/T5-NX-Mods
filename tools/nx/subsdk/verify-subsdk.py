#!/usr/bin/env python3
"""Verify an Atmosphere subsdk0..9 ELF + NSO against its target main ELF + NSO.

Checks:
  1. Exact 20-byte Build ID match between subsdk T5NxModHeader and main.nso (offset 0x40..0x54).
  2. T5NxModHeader magic ("T5NXMOD1"), ABI version (1), targetMode (1=SP, 2=MP), non-zero offsets.
  3. Every relocation in .rela.dyn / .rela.plt is in {RELATIVE, GLOB_DAT, JUMP_SLOT, ABS64}
     (zero COPY, zero TLS relocations!).
  4. Every relocation target offset falls inside the RW PT_LOAD segment (never RO/RX!).
  5. Every non-weak undefined symbol in subsdk's .dynsym exists and is defined in main.elf's .dynsym!
"""
import argparse
import pathlib
import struct
import sys

PT_LOAD = 1
PT_DYNAMIC = 2
PF_W = 2

SHT_DYNSYM = 11
SHT_RELA = 4
SHT_REL = 9

STB_WEAK = 2

R_AARCH64_ABS64 = 257
R_AARCH64_GLOB_DAT = 1025
R_AARCH64_JUMP_SLOT = 1026
R_AARCH64_RELATIVE = 1027
ALLOWED_RELOCS = {R_AARCH64_ABS64, R_AARCH64_GLOB_DAT, R_AARCH64_JUMP_SLOT, R_AARCH64_RELATIVE}


def parse_elf64(path: pathlib.Path):
    data = path.read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        raise ValueError(f"{path}: not a little-endian ELF64")
    e_phoff, e_shoff = struct.unpack_from("<QQ", data, 32)
    e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHHHH", data, 54)

    phdrs = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = struct.unpack_from(
            "<IIQQQQQQ", data, off
        )
        phdrs.append(
            {
                "type": p_type,
                "flags": p_flags,
                "offset": p_offset,
                "vaddr": p_vaddr,
                "filesz": p_filesz,
                "memsz": p_memsz,
            }
        )

    shdrs = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        (
            sh_name,
            sh_type,
            sh_flags,
            sh_addr,
            sh_offset,
            sh_size,
            sh_link,
            sh_info,
            sh_addralign,
            sh_entsize,
        ) = struct.unpack_from("<IIQQQQIIQQ", data, off)
        shdrs.append(
            {
                "name_off": sh_name,
                "type": sh_type,
                "flags": sh_flags,
                "addr": sh_addr,
                "offset": sh_offset,
                "size": sh_size,
                "link": sh_link,
                "info": sh_info,
                "entsize": sh_entsize,
            }
        )

    shstr = shdrs[e_shstrndx]
    shstr_bytes = data[shstr["offset"] : shstr["offset"] + shstr["size"]]
    for s in shdrs:
        end = shstr_bytes.find(b"\x00", s["name_off"])
        s["name"] = shstr_bytes[s["name_off"] : end].decode("utf-8", errors="replace")

    return data, phdrs, shdrs


def get_dynsyms(data, shdrs):
    syms = []
    for s in shdrs:
        if s["type"] == SHT_DYNSYM:
            strsec = shdrs[s["link"]]
            strtab = data[strsec["offset"] : strsec["offset"] + strsec["size"]]
            entsize = s["entsize"] or 24
            count = s["size"] // entsize
            for i in range(count):
                off = s["offset"] + i * entsize
                st_name, st_info, st_other, st_shndx, st_value, st_size = struct.unpack_from("<IBBHQQ", data, off)
                end = strtab.find(b"\x00", st_name)
                name = strtab[st_name:end].decode("utf-8", errors="replace")
                syms.append(
                    {
                        "index": i,
                        "name": name,
                        "bind": st_info >> 4,
                        "type": st_info & 0xF,
                        "shndx": st_shndx,
                        "value": st_value,
                        "size": st_size,
                    }
                )
            break
    return syms


def read_nso_build_id(nso_path: pathlib.Path) -> bytes:
    d = nso_path.read_bytes()
    if len(d) < 0x100 or d[:4] != b"NSO0":
        raise ValueError(f"{nso_path}: invalid NSO0 header")
    return d[0x40:0x54]


def main():
    ap = argparse.ArgumentParser(description="Verify OpenBLOPS-NX Atmosphere subsdk NSO/ELF.")
    ap.add_argument("--main-elf", required=True, type=pathlib.Path)
    ap.add_argument("--main-nso", required=True, type=pathlib.Path)
    ap.add_argument("--subsdk-elf", required=True, type=pathlib.Path)
    ap.add_argument("--subsdk-nso", required=True, type=pathlib.Path)
    ap.add_argument("--mode", required=True, choices=["sp", "mp"])
    args = ap.parse_args()

    expected_mode = 1 if args.mode == "sp" else 2
    main_bid = read_nso_build_id(args.main_nso)
    if not any(main_bid):
        sys.exit(f"FAIL: {args.main_nso} has all-zero Build ID")

    # Verify subsdk NSO header
    sub_nso_bytes = args.subsdk_nso.read_bytes()
    if len(sub_nso_bytes) < 0x100 or sub_nso_bytes[:4] != b"NSO0":
        sys.exit(f"FAIL: {args.subsdk_nso} is not a valid NSO0 binary")

    # Parse both ELFs
    main_data, _, main_shdrs = parse_elf64(args.main_elf)
    main_syms = get_dynsyms(main_data, main_shdrs)
    main_defined = {s["name"] for s in main_syms if s["shndx"] != 0 and s["name"]}
    if not main_defined:
        sys.exit(f"FAIL: {args.main_elf} has no exported dynamic symbols (missing -Wl,--export-dynamic?)")

    sub_data, sub_phdrs, sub_shdrs = parse_elf64(args.subsdk_elf)
    sub_syms = get_dynsyms(sub_data, sub_shdrs)

    # Validate PT_LOAD segments
    loads = [p for p in sub_phdrs if p["type"] == PT_LOAD]
    if len(loads) != 3:
        sys.exit(f"FAIL: expected 3 PT_LOAD segments in subsdk ELF, found {len(loads)}")
    rw_seg = loads[2]
    if not (rw_seg["flags"] & PF_W):
        sys.exit("FAIL: 3rd PT_LOAD segment in subsdk ELF is not writable")
    rw_start = rw_seg["vaddr"]
    rw_end = rw_seg["vaddr"] + rw_seg["memsz"]

    # Validate T5NxModHeader at offset 0x40 of text segment
    text_off = loads[0]["offset"]
    hdr_off = text_off + 0x40
    magic = sub_data[hdr_off : hdr_off + 8]
    if magic != b"T5NXMOD1":
        sys.exit(f"FAIL: missing T5NXMOD1 magic at text+0x40 (got {magic!r})")
    abi_ver, target_mode = struct.unpack_from("<II", sub_data, hdr_off + 8)
    target_bid = sub_data[hdr_off + 16 : hdr_off + 36]
    mod_name_raw = sub_data[hdr_off + 36 : hdr_off + 68]
    mod_name = mod_name_raw.split(b"\x00", 1)[0].decode("utf-8", errors="replace")
    dyn_off, init_start, init_end, reg_off = struct.unpack_from("<QQQQ", sub_data, hdr_off + 0x48)

    if abi_ver != 1:
        sys.exit(f"FAIL: ABI version mismatch (expected 1, got {abi_ver})")
    if target_mode != expected_mode:
        sys.exit(f"FAIL: targetMode mismatch (expected {expected_mode}, got {target_mode})")
    if target_bid != main_bid:
        sys.exit(
            f"FAIL: Build ID mismatch! subsdk targets {target_bid.hex()}, main.nso is {main_bid.hex()}"
        )
    if dyn_off == 0 or reg_off == 0:
        sys.exit(f"FAIL: zero dynamicOffset (0x{dyn_off:x}) or registerFnOffset (0x{reg_off:x})")

    # Validate all relocations
    reloc_count = 0
    bad_relocs = []
    ro_relocs = []
    unresolved = []

    for s in sub_shdrs:
        if s["type"] == SHT_RELA:
            entsize = s["entsize"] or 24
            count = s["size"] // entsize
            for i in range(count):
                off = s["offset"] + i * entsize
                r_offset, r_info, r_addend = struct.unpack_from("<QQq", sub_data, off)
                r_type = r_info & 0xFFFFFFFF
                r_sym = r_info >> 32
                reloc_count += 1
                if r_type not in ALLOWED_RELOCS:
                    bad_relocs.append((s["name"], r_offset, r_type))
                if not (rw_start <= r_offset < rw_end):
                    ro_relocs.append((s["name"], r_offset, r_type))
                if r_type != R_AARCH64_RELATIVE and r_sym < len(sub_syms):
                    sym = sub_syms[r_sym]
                    if sym["shndx"] == 0 and sym["name"] and sym["bind"] != STB_WEAK:
                        if sym["name"] not in main_defined:
                            unresolved.append(sym["name"])

    unresolved = sorted(set(unresolved))
    if bad_relocs:
        sys.exit(f"FAIL: unsupported relocation types in {args.subsdk_elf}: {bad_relocs[:10]}")
    if ro_relocs:
        sys.exit(f"FAIL: relocations targeting non-RW segment in {args.subsdk_elf}: {ro_relocs[:10]}")
    if unresolved:
        print(f"FAIL: {len(unresolved)} unresolved non-weak symbol(s) in {args.subsdk_elf}:", file=sys.stderr)
        for u in unresolved[:40]:
            print(f"  UND {u}", file=sys.stderr)
        sys.exit(1)

    print(
        f"PASS: subsdk '{mod_name}' ({args.mode.upper()}) verified!\n"
        f"  NSO: {args.subsdk_nso} ({len(sub_nso_bytes):,} bytes)\n"
        f"  Build ID match: {target_bid.hex()}\n"
        f"  Header: dyn=0x{dyn_off:x} init=[0x{init_start:x}..0x{init_end:x}) reg=0x{reg_off:x}\n"
        f"  Relocations: {reloc_count} valid RW relocs, 0 unsupported, 0 unresolved (main exports {len(main_defined):,} syms)"
    )


if __name__ == "__main__":
    main()
