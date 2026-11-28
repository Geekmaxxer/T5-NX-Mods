"""Exercise top-level fastfile alias slots and standalone menus."""

from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import zlib


INLINE = 0xFFFFFFFF
INSERT = 0xFFFFFFFE
MENU_LIST = 21
MENU = 22
RAWFILE = 36
IMAGE = 8


def u32(*values):
    return struct.pack(f"<{len(values)}I", *values)


def block4(offset):
    return (4 << 29) + offset + 1


def fastfile(headers, data, block_size):
    asset_list = u32(0, 0, len(headers), INLINE)
    entries = b"".join(u32(*entry) for entry in headers)
    body = asset_list + entries + data
    header = u32(len(body), 0, 0, 0, 0, 0, block_size, 0, 0)
    return b"IWffu100\xD9\x01\0\0" + zlib.compress(header + body)


def read_kbz(path):
    data = path.read_bytes()
    assert data[:4] == b"KBZ1"
    version, blocks = struct.unpack_from("<II", data, 4)
    assert version == 3
    sizes = struct.unpack_from(f"<{blocks}I", data, 12)
    count, assets = struct.unpack_from("<II", data, 12 + blocks * 4)
    start = 20 + blocks * 4
    block4_start = start + sum(sizes[:4]) - sizes[1]
    relocations = start + sum(sizes) - sizes[1]
    slots = [struct.unpack_from("<BIBI", data, relocations + i * 10) for i in range(count)]
    asset_table = relocations + count * 10
    entries = [struct.unpack_from("<IBI", data, asset_table + i * 9) for i in range(assets)]
    return data[block4_start:block4_start + sizes[4]], slots, entries


def run(converter, directory, name, data, expected=0):
    source = directory / f"{name}.ff"
    target = directory / f"{name}.kbz"
    source.write_bytes(data)
    result = subprocess.run([converter, source, target], capture_output=True, text=True, check=False)
    assert result.returncode == expected, result.stdout + result.stderr
    assert target.exists() == (expected == 0)
    return target


def main():
    converter = Path(sys.argv[1]).resolve(strict=True)
    with TemporaryDirectory() as scratch:
        directory = Path(scratch)
        raw = u32(INLINE, 0, INLINE) + b"probe\0\0"
        retail = fastfile(((RAWFILE, INLINE), (RAWFILE, block4(4))), raw, 23)
        _, _, assets = read_kbz(run(converter, directory, "retail", retail))
        assert len(assets) == 1 and assets[0][0] == RAWFILE

        # The first asset reserves its alias at x86 offset 16. The menu list
        # references that slot, so there must be one menu shared by both entries.
        menu = u32(INLINE) + bytes(396) + b"probe_menu\0"
        menu_list = u32(INLINE, 1, INLINE) + b"probe_list\0" + u32(block4(16))
        headers = ((MENU, INSERT), (MENU_LIST, INLINE))
        data = fastfile(headers, menu + menu_list, 48)
        block, slots, assets = read_kbz(run(converter, directory, "menu", data))
        assert [kind for kind, _, _ in assets] == [MENU, MENU_LIST]
        _, menu_block, menu_offset = assets[0]
        _, list_block, list_offset = assets[1]
        string = next(offset for b, slot, _, offset in slots if b == menu_block and slot == menu_offset)
        assert block[string:string + 11] == b"probe_menu\0"
        list_array = next(offset for b, slot, _, offset in slots if b == list_block and slot == list_offset + 16)
        assert (list_block, list_array, menu_block, menu_offset) in slots

        run(converter, directory, "bad_size", fastfile(headers, menu + menu_list, 47), expected=5)
        run(converter, directory, "truncated", data[:-2], expected=4)

        header = bytearray(52)
        struct.pack_into("<I", header, 0, INLINE)
        header[4] = 3
        struct.pack_into("<3H", header, 20, 256, 256, 1)
        struct.pack_into("<I", header, 44, INLINE)
        image_name = b"external_image\0"
        data = bytes(header) + image_name + bytes(12)
        image = fastfile(((IMAGE, INSERT),), data, 12 + len(image_name))
        block, _, assets = read_kbz(run(converter, directory, "image", image))
        [(kind, _, offset)] = assets
        assert kind == IMAGE and block[offset + 10] == 3
    print("Verified FF aliases, standalone menus, external image placeholders, and failed-zone output handling.")


if __name__ == "__main__":
    main()
