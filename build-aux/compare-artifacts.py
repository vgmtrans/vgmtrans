#!/usr/bin/env python3
"""
Utility script to check that two builds of a package are identical.
If they aren't, reports which files differ and where.
Supports .dmg (only on macOS), .zip and .flatpak.
Symbols are read from a file next to the package, with the same name
but ending in .map (linker map) or .debug (split ELF debug info).
On GitHub Actions, the report is also added to the job summary
"""

from __future__ import annotations

import argparse
import bisect
import difflib
import hashlib
import html
import io
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import zipfile
from collections import Counter
from collections.abc import Iterator
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path

# Lines shown of each diff or list
MAX_LINES = 40
# Differing byte ranges shown for each file, and 16-byte rows for each range
MAX_RANGES = 25
MAX_HEX_ROWS = 8
# Ranges closer than this are shown as one
MERGE_DISTANCE = 8

# Symbols in the maps of Apple's linker: address, size, object file number, name
APPLE_SYMBOL_RE = re.compile(
    r"^0x([0-9A-F]+)\t0x([0-9A-F]+)\t\[ *(\d+)\] (.*)$", re.MULTILINE
)
APPLE_OBJECT_RE = re.compile(r"^\[ *(\d+)\] (.*)$", re.MULTILINE)
# The same in the maps of link.exe and lld-link: name, address, object file
MSVC_SYMBOL_RE = re.compile(
    r"^ [0-9a-f]{4}:[0-9a-f]{8} +(\S+) +([0-9a-f]{16}) (?:[fi ] )*(.*)$", re.MULTILINE
)

# 64-bit little endian
ELF_MAGIC = b"\x7fELF\x02\x01"

STRINGS_RE = re.compile(rb"[\x20-\x7e]{6,}|(?:[\x20-\x7e]\x00){6,}")


@dataclass(slots=True)
class Entry:
    kind: str
    mode: int = 0
    mtime: str = ""
    # For symlinks, the target
    data: bytes = b""


@dataclass(slots=True)
class Package:
    entries: dict[str, Entry] = field(default_factory=dict)
    # Properties of the container itself, as text
    metadata: list[str] = field(default_factory=list)


@dataclass(slots=True)
class Symbols:
    # What the executable is called, or for ELF files its section layout
    executable: str | list[tuple[int, int]]
    addresses: list[int]
    # Name and object file of the symbol at each address
    names: list[tuple[str, str]]
    # File with line numbers, if there are any
    debug_info: Path | None = None


# Of the original and the rebuild
SymbolsPair = tuple[Symbols | None, Symbols | None]


@dataclass(slots=True)
class Finding:
    path: str
    summary: str
    details: list[str] = field(default_factory=list)


def run(*command: str | Path) -> str:
    result = subprocess.run(command, capture_output=True, text=True, errors="replace")
    if result.returncode:
        raise RuntimeError(
            f"{command[0]} failed: {result.stderr.strip() or result.returncode}"
        )
    return result.stdout


def read_directory(root: Path) -> dict[str, Entry]:
    entries = {}

    def unreadable(error: OSError) -> None:
        entries[Path(error.filename).relative_to(root).as_posix()] = Entry(
            "unreadable directory"
        )

    for parent, dirs, files in os.walk(root, onerror=unreadable):
        for name in dirs + files:
            path = Path(parent, name)
            info = path.lstat()
            entry = Entry(
                "file", stat.S_IMODE(info.st_mode), format_time(info.st_mtime)
            )
            if stat.S_ISLNK(info.st_mode):
                entry.kind = "symlink"
                entry.data = os.fsencode(os.readlink(path))
            elif stat.S_ISDIR(info.st_mode):
                entry.kind = "directory"
            elif stat.S_ISREG(info.st_mode):
                try:
                    entry.data = path.read_bytes()
                except OSError:
                    entry.kind = "unreadable file"
            else:
                entry.kind = "special file"
            entries[path.relative_to(root).as_posix()] = entry
    return entries


def read_zip(path: Path) -> Package:
    package = Package()
    with zipfile.ZipFile(path) as archive:
        for info in archive.infolist():
            mode = info.external_attr >> 16
            kind = (
                "directory"
                if info.is_dir()
                else "symlink" if stat.S_ISLNK(mode) else "file"
            )
            mtime = "{}-{:02}-{:02} {:02}:{:02}:{:02}".format(*info.date_time)
            name = info.filename.rstrip("/")
            package.entries[name] = Entry(
                kind, stat.S_IMODE(mode), mtime, archive.read(info)
            )
            package.metadata.append(
                f"{name}: method={info.compress_type} compressed={info.compress_size} "
                f"system={info.create_system} version={info.create_version} "
                f"flags={info.flag_bits:#x} attributes={info.external_attr:#x} "
                f"extra={info.extra.hex()} comment={info.comment!r}"
            )
        package.metadata.append(f"archive comment={archive.comment!r}")
    return package


def read_dmg(path: Path, work: Path) -> Package:
    mountpoint = work / "mount"
    mountpoint.mkdir()
    run("hdiutil", "attach", "-readonly", "-nobrowse", "-mountpoint", mountpoint, path)
    try:
        return Package(read_directory(mountpoint))
    finally:
        subprocess.run(["hdiutil", "detach", "-force", mountpoint], capture_output=True)


def read_flatpak(path: Path, work: Path) -> Package:
    repo = f"--repo={work / 'repo'}"
    run("ostree", "init", repo, "--mode=bare-user-only")
    run("flatpak", "build-import-bundle", work / "repo", path)
    package = Package()
    for ref in run("ostree", repo, "refs").split():
        checkout = work / "files" / ref.replace("/", "_")
        checkout.parent.mkdir(exist_ok=True)
        run("ostree", repo, "checkout", "-U", ref, checkout)
        package.entries |= {
            f"{ref}:{k}": v for k, v in read_directory(checkout).items()
        }
        package.metadata += [
            f"{ref}: {line}" for line in run("ostree", repo, "show", ref).splitlines()
        ]
    return package


def read_package(path: Path) -> Package:
    # Cleaning up must not hide the result, and Windows can keep files locked
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as work:
        match path.suffix:
            case ".zip":
                return read_zip(path)
            case ".dmg":
                return read_dmg(path, Path(work))
            case ".flatpak":
                return read_flatpak(path, Path(work))
    raise RuntimeError(f"don't know how to unpack {path.suffix or 'this'} files")


@dataclass(slots=True)
class Section:
    name: str
    # Range in the file
    start: int
    end: int
    # Where it's loaded, if it is
    address: int | None = None


def make_symbols(
    executable: str | list[tuple[int, int]],
    found: list[tuple[int, str, str]],
    debug_info: Path | None = None,
) -> Symbols:
    found.sort()
    return Symbols(
        executable,
        [address for address, _, _ in found],
        [(name, source) for _, name, source in found],
        debug_info,
    )


def read_linker_map(path: Path) -> Symbols:
    text = path.read_text(encoding="utf-8", errors="replace")
    if text.startswith("# Path: "):
        objects = dict(APPLE_OBJECT_RE.findall(text))
        found = [
            (int(address, 16), name, objects.get(number, "?"))
            for address, size, number, name in APPLE_SYMBOL_RE.findall(text)
            if int(size, 16)
        ]
        return make_symbols(Path(text.splitlines()[0]).stem.casefold(), found)

    found = [
        (int(address, 16), name, source.strip())
        for name, address, source in MSVC_SYMBOL_RE.findall(text)
    ]
    return make_symbols(text.split(maxsplit=1)[0].casefold(), found)


def read_debug_info(path: Path) -> Symbols:
    data = path.read_bytes()
    headers = elf_headers(data)
    found = []
    for header in headers:
        # Symbol table
        if header.kind != 2:
            continue
        strings = headers[header.link].start
        table = data[header.start : header.start + header.size]
        for name, info, _, section, address, _ in struct.iter_unpack("<IBBHQQ", table):
            # Functions and variables that are defined in this file
            if info & 0xF in (1, 2) and section:
                end = data.index(b"\0", strings + name)
                found.append((address, data[strings + name : end].decode(), ""))
    return make_symbols(elf_layout(headers), found, path)


def read_symbols(package: Path) -> Symbols | None:
    if (path := package.with_suffix(".map")).is_file():
        return read_linker_map(path)
    if (path := package.with_suffix(".debug")).is_file():
        return read_debug_info(path)
    return None


def symbols_for(symbols: Symbols | None, path: str, data: bytes) -> Symbols | None:
    # Other executables in the package can use the same addresses
    if not symbols:
        return None
    if isinstance(symbols.executable, str):
        matches = Path(path).stem.casefold() == symbols.executable
        return symbols if matches else None
    if data[:6] != ELF_MAGIC:
        return None
    try:
        matches = elf_layout(elf_headers(data)) == symbols.executable
    except (struct.error, IndexError):
        return None
    return symbols if matches else None


def find_line(debug_info: Path, address: int) -> str:
    for tool in ("eu-addr2line", "addr2line", "llvm-addr2line"):
        if shutil.which(tool):
            command = [tool, "-e", debug_info, hex(address)]
            line = subprocess.run(command, capture_output=True, text=True).stdout
            return "" if line.startswith("??") else line.strip()
    return ""


def find_symbol(symbols: Symbols | None, section: Section, offset: int) -> str:
    if not symbols or section.address is None:
        return ""
    address = section.address + offset
    index = bisect.bisect_right(symbols.addresses, address) - 1
    # The closest symbol may be in an earlier section
    if index < 0 or symbols.addresses[index] < section.address:
        return ""
    name, source = symbols.names[index]
    if symbols.debug_info:
        source = find_line(symbols.debug_info, address)
    place = f"{shorten(name)}+0x{address - symbols.addresses[index]:x}"
    return f"{place}  ({source})" if source else place


def c_string(data: bytes) -> str:
    return data.split(b"\0", 1)[0].decode("ascii", "replace")


def pe_sections(data: bytes) -> Iterator[Section]:
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe : pe + 4] != b"PE\0\0":
        return
    count, optional_size = struct.unpack_from("<H12xH", data, pe + 6)
    optional = pe + 24
    table = optional + optional_size
    is_64_bit = struct.unpack_from("<H", data, optional)[0] == 0x20B
    base = struct.unpack_from(
        "<Q" if is_64_bit else "<I", data, optional + (24 if is_64_bit else 28)
    )[0]
    yield Section("DOS header", 0, pe, base)
    yield Section("COFF header", pe, optional, base + pe)
    yield Section("optional header", optional, table, base + optional)
    yield Section("section table", table, table + count * 40, base + table)
    for offset in range(table, table + count * 40, 40):
        address, size, start = struct.unpack_from("<III", data, offset + 12)
        yield Section(
            c_string(data[offset : offset + 8]), start, start + size, base + address
        )


@dataclass(slots=True)
class ElfHeader:
    name: str
    kind: int
    flags: int
    address: int
    start: int
    size: int
    link: int


def elf_headers(data: bytes) -> list[ElfHeader]:
    table = struct.unpack_from("<Q", data, 0x28)[0]
    size, count, names_index = struct.unpack_from("<HHH", data, 0x3A)
    headers = [
        ElfHeader("", *struct.unpack_from("<4xIQQQQI", data, table + i * size))
        for i in range(count)
    ]
    for i, header in enumerate(headers):
        name = headers[names_index].start
        name += struct.unpack_from("<I", data, table + i * size)[0]
        header.name = c_string(data[name : name + 256])
    return headers


def elf_layout(headers: list[ElfHeader]) -> list[tuple[int, int]]:
    # Of the sections that are loaded. Stripping doesn't change it
    return [(header.address, header.size) for header in headers if header.flags & 2]


def elf_sections(data: bytes) -> Iterator[Section]:
    if data[:6] != ELF_MAGIC:
        return
    segments, table = struct.unpack_from("<QQ", data, 0x20)
    segment_size, segment_count, size, count = struct.unpack_from("<HHHH", data, 0x36)
    yield Section("ELF header", 0, 64)
    yield Section("program headers", segments, segments + segment_size * segment_count)
    yield Section("section headers", table, table + size * count)
    for header in elf_headers(data):
        # Neither unused nor .bss
        if header.kind not in (0, 8):
            address = header.address if header.flags & 2 else None
            yield Section(
                header.name, header.start, header.start + header.size, address
            )


LOAD_COMMANDS = {
    0x2: "LC_SYMTAB",
    0xB: "LC_DYSYMTAB",
    0xC: "LC_LOAD_DYLIB",
    0xD: "LC_ID_DYLIB",
    0x19: "LC_SEGMENT_64",
    0x1B: "LC_UUID",
    0x1D: "LC_CODE_SIGNATURE",
    0x26: "LC_FUNCTION_STARTS",
    0x29: "LC_DATA_IN_CODE",
    0x2A: "LC_SOURCE_VERSION",
    0x32: "LC_BUILD_VERSION",
    0x8000001C: "LC_RPATH",
    0x80000033: "LC_DYLD_EXPORTS_TRIE",
    0x80000034: "LC_DYLD_CHAINED_FIXUPS",
}


def macho_sections(data: bytes, base: int = 0, prefix: str = "") -> Iterator[Section]:
    if data[base : base + 4] == b"\xca\xfe\xba\xbe":
        count = struct.unpack_from(">I", data, 4)[0]
        yield Section("universal header", 0, 8 + count * 20)
        for i in range(count):
            cpu, _, start = struct.unpack_from(">III", data, 8 + i * 20)
            arch = {0x01000007: "x86_64", 0x0100000C: "arm64"}.get(cpu, hex(cpu))
            yield from macho_sections(data, start, f"{arch} ")
        return
    if data[base : base + 4] != b"\xcf\xfa\xed\xfe":
        return

    yield Section(f"{prefix}Mach-O header", base, base + 32)
    offset = base + 32
    for index in range(struct.unpack_from("<I", data, base + 16)[0]):
        command, size = struct.unpack_from("<II", data, offset)
        name = LOAD_COMMANDS.get(command, hex(command))
        yield Section(f"{prefix}load command {index} ({name})", offset, offset + size)
        if command == 0x19:
            for header in range(offset + 72, offset + size, 80):
                section, segment = c_string(data[header : header + 16]), c_string(
                    data[header + 16 : header + 32]
                )
                address, length, start = struct.unpack_from("<QQI", data, header + 32)
                flags = struct.unpack_from("<I", data, header + 64)[0]
                # Zero-filled sections aren't in the file
                if flags & 0xFF not in (1, 12, 18):
                    yield Section(
                        f"{prefix}{segment},{section}",
                        base + start,
                        base + start + length,
                        address,
                    )
        elif command == 0x2:
            symbols, count, strings, length = struct.unpack_from(
                "<IIII", data, offset + 8
            )
            yield Section(
                f"{prefix}symbol table", base + symbols, base + symbols + count * 16
            )
            yield Section(
                f"{prefix}symbol names", base + strings, base + strings + length
            )
        elif command in (0x1D, 0x26, 0x29, 0x80000033, 0x80000034):
            start, length = struct.unpack_from("<II", data, offset + 8)
            yield Section(f"{prefix}{name} data", base + start, base + start + length)
        offset += size


def zip_sections(data: bytes) -> Iterator[Section]:
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        for info in archive.infolist():
            start = info.header_offset
            name_size, extra_size = struct.unpack_from("<HH", data, start + 26)
            contents = start + 30 + name_size + extra_size
            yield Section(f"local header of {info.filename}", start, contents)
            yield Section(
                f"compressed data of {info.filename}",
                contents,
                contents + info.compress_size,
            )
        yield Section("central directory", archive.start_dir, len(data))


def dmg_sections(data: bytes) -> Iterator[Section]:
    trailer = len(data) - 512
    start, size = struct.unpack_from(">QQ", data, trailer + 24)
    plist, plist_size = struct.unpack_from(">QQ", data, trailer + 216)
    yield Section("compressed blocks", start, start + size)
    yield Section("block map (XML)", plist, plist + plist_size)
    yield Section("UDIF trailer", trailer, len(data))


def read_sections(data: bytes) -> list[Section]:
    parsers = {
        b"MZ": pe_sections,
        b"\x7fE": elf_sections,
        b"\xcf\xfa": macho_sections,
        b"\xca\xfe": macho_sections,
        b"PK": zip_sections,
    }
    parser = dmg_sections if data[-512:-508] == b"koly" else parsers.get(data[:2])
    try:
        found = (
            sorted(parser(data), key=lambda section: section.start) if parser else []
        )
    except (struct.error, IndexError, zipfile.BadZipFile):
        # Not what it looked like, treat it as plain data
        found = []

    # Name the bytes between sections too, so that every offset belongs to one
    sections: list[Section] = []
    names: Counter[str] = Counter()
    position, previous = 0, "start of file"
    for section in [*found, Section("end of file", len(data), len(data))]:
        if section.start > position:
            name = f"bytes after {previous}" if found else "file"
            sections.append(Section(name, position, section.start))
        if section.end > section.start:
            names[section.name] += 1
            if names[section.name] > 1:
                section.name += f" #{names[section.name]}"
            sections.append(section)
            previous = section.name
        position = max(position, section.end)
    return sections


def format_time(seconds: float) -> str:
    return datetime.fromtimestamp(seconds, timezone.utc).strftime(
        "%Y-%m-%d %H:%M:%S UTC"
    )


def limit(lines: list[str], count: int = MAX_LINES) -> list[str]:
    if len(lines) <= count:
        return lines
    return [*lines[:count], f"... and {len(lines) - count} more"]


def shorten(line: str) -> str:
    return line if len(line) <= 300 else f"{line[:300]}... ({len(line)} characters)"


def xor(a: bytes, b: bytes) -> bytes:
    size = min(len(a), len(b))
    return (int.from_bytes(a[:size]) ^ int.from_bytes(b[:size])).to_bytes(size)


def find_ranges(a: bytes, b: bytes) -> list[tuple[int, int, int]]:
    # Returns the start of each difference, and its end in both
    if len(a) != len(b):
        # Something was inserted or removed: find what's the same before and after it
        size = min(len(a), len(b))
        same_start = re.match(rb"\0*", xor(a, b)).end()
        same_end = re.match(rb"\0*", xor(a[::-1], b[::-1])).end()
        same_end = min(same_end, size - same_start)
        return [(same_start, len(a) - same_end, len(b) - same_end)]

    ranges: list[tuple[int, int, int]] = []
    for match in re.finditer(rb"[^\0]+", xor(a, b)):
        start, end = match.span()
        if ranges and start - ranges[-1][1] < MERGE_DISTANCE:
            start = ranges.pop()[0]
        ranges.append((start, end, end))
    return ranges


def hex_rows(sign: str, data: bytes, start: int, end: int) -> list[str]:
    # Only the bytes in the range, aligned like in a hex editor
    rows = []
    for offset in range(start & ~15, end, 16):
        if len(rows) == MAX_HEX_ROWS:
            rows.append(f"{sign}   ... {end - offset:,} more bytes")
            break
        row = {i: data[i] for i in range(max(offset, start), min(offset + 16, end))}
        values = " ".join(
            f"{row[i]:02x}" if i in row else "  " for i in range(offset, offset + 16)
        )
        text = "".join(
            chr(row[i]) if 0x20 <= row.get(i, 0) < 0x7F else "." if i in row else " "
            for i in range(offset, offset + 16)
        )
        rows.append(f"{sign}   {offset:08x}  {values}  |{text}|")
    return rows or [f"{sign}   (nothing)"]


def describe_range(
    a: bytes,
    b: bytes,
    x: Section,
    y: Section,
    span: tuple[int, int, int],
    symbols: SymbolsPair,
) -> list[str]:
    start, end_a, end_b = span
    offsets = f"0x{x.start + start:08x}"
    if x.start != y.start:
        offsets += f" / 0x{y.start + start:08x}"
    lengths = (
        f"{end_a - start:,}"
        if end_a == end_b
        else f"{end_a - start:,} / {end_b - start:,}"
    )
    title = f"@@ {offsets}"
    if x.name != "file":
        title += f"  {x.name}+0x{start:x}"
    title += f"  length {lengths}"
    if x.address is not None and y.address is not None:
        title += f"  address 0x{x.address + start:x}"
        if x.address != y.address:
            title += f" / 0x{y.address + start:x}"
    old = find_symbol(symbols[0], x, start)
    new = find_symbol(symbols[1], y, start)
    if old == new:
        places = [f"  in {old}"] if old else []
    else:
        places = [f"- in {old or 'unknown'}", f"+ in {new or 'unknown'}"]
    return [
        f"{title} @@",
        *places,
        *hex_rows("-", a, x.start + start, x.start + end_a),
        *hex_rows("+", b, y.start + start, y.start + end_b),
    ]


def find_strings(data: bytes, sections: list[Section]) -> dict[str, str]:
    # Maps each string to where it first appears
    strings: dict[str, str] = {}
    for section in sections:
        for match in STRINGS_RE.finditer(data, section.start, section.end):
            text = match[0].replace(b"\0", b"").decode("ascii")
            place = f"0x{match.start():08x}"
            if section.name != "file":
                place += f"  {section.name}+0x{match.start() - section.start:x}"
            strings.setdefault(text, place)
    return strings


def diff_lines(a: list[str], b: list[str]) -> list[str]:
    lines = list(difflib.unified_diff(a, b, n=1, lineterm=""))[2:]
    # The prefix also keeps the runner from treating the content as workflow commands
    return [
        shorten(line) if line[:1] in "+-@" else f"  {shorten(line[1:])}"
        for line in lines
    ]


def compare_text(a: bytes, b: bytes) -> list[str]:
    if b"\0" in a or b"\0" in b:
        return []
    try:
        lines_a, lines_b = a.decode().splitlines(), b.decode().splitlines()
    except ValueError:
        return []
    # Empty if only the line endings differ
    return limit(diff_lines(lines_a, lines_b))


def compare_data(
    a: bytes, b: bytes, symbols: SymbolsPair = (None, None)
) -> tuple[str, list[str]]:
    if len(a) == len(b):
        first = re.match(rb"\0*", xor(a, b)).end()
        count = len(a) - xor(a, b).count(0)
        summary = f"{count:,} of {len(a):,} bytes differ, first at 0x{first:08x}"
    else:
        summary = f"size {len(a):,} / {len(b):,} bytes ({len(b) - len(a):+,})"

    if lines := compare_text(a, b):
        return summary, lines

    # The whole file is one section if its format isn't known
    sections_a = {section.name: section for section in read_sections(a)}
    sections_b = {section.name: section for section in read_sections(b)}
    table = []
    ranges = []
    for name in dict.fromkeys([*sections_a, *sections_b]):
        x, y = sections_a.get(name), sections_b.get(name)
        if not x or not y:
            only = x or y
            table.append(
                f"  {name}: only in the {'original' if x else 'rebuild'}, 0x{only.start:08x}-0x{only.end:08x}"
            )
            continue
        old, new = a[x.start : x.end], b[y.start : y.end]
        place = f"0x{x.start:08x}-0x{x.end:08x}"
        if (x.start, x.end) != (y.start, y.end):
            place += f" / 0x{y.start:08x}-0x{y.end:08x}"
        if old == new:
            if x.start != y.start:
                table.append(
                    f"  {name}: {place}, same contents, moved by {y.start - x.start:+,} bytes"
                )
            continue
        found = find_ranges(old, new)
        if len(old) == len(new):
            count = len(old) - xor(old, new).count(0)
            table.append(
                f"  {name}: {place}, {count:,} of {len(old):,} bytes differ, ranges: {len(found):,}"
            )
        else:
            table.append(
                f"  {name}: {place}, size {len(old):,} / {len(new):,} ({len(new) - len(old):+,})"
            )
        ranges += [(x, y, span) for span in found]

    details = []
    if len(sections_a) > 1 or len(sections_b) > 1:
        details += ["Sections that differ:", *limit(table)]
    strings_a = find_strings(a, list(sections_a.values()))
    strings_b = find_strings(b, list(sections_b.values()))
    removed = [
        f"- {place}  {shorten(s)}"
        for s, place in strings_a.items()
        if s not in strings_b
    ]
    added = [
        f"+ {place}  {shorten(s)}"
        for s, place in strings_b.items()
        if s not in strings_a
    ]
    if removed or added:
        details += [
            "Strings that differ:",
            *limit(removed, MAX_LINES // 2),
            *limit(added, MAX_LINES // 2),
        ]
    details.append(f"Bytes that differ, ranges: {len(ranges):,}")
    for x, y, span in ranges[:MAX_RANGES]:
        details += describe_range(a, b, x, y, span, symbols)
    if len(ranges) > MAX_RANGES:
        details.append(f"... and {len(ranges) - MAX_RANGES:,} more ranges")
    return summary, details


def compare_packages(a: Package, b: Package, symbols: SymbolsPair) -> list[Finding]:
    findings = []
    for path in sorted(a.entries.keys() | b.entries.keys()):
        x, y = a.entries.get(path), b.entries.get(path)
        if not x or not y:
            entry = x or y
            size = f", {len(entry.data):,} bytes" if entry.kind == "file" else ""
            findings.append(
                Finding(
                    path,
                    f"only in the {'original' if x else 'rebuild'} ({entry.kind}{size})",
                )
            )
        elif x.kind != y.kind:
            findings.append(Finding(path, f"{x.kind} / {y.kind}"))
        else:
            if x.data != y.data:
                pair = (
                    symbols_for(symbols[0], path, x.data),
                    symbols_for(symbols[1], path, y.data),
                )
                findings.append(Finding(path, *compare_data(x.data, y.data, pair)))
            if x.mode != y.mode:
                findings.append(
                    Finding(path, f"permissions differ: {x.mode:04o} / {y.mode:04o}")
                )

    same_contents = not findings
    times = [
        f"{path}: {x.mtime} / {b.entries[path].mtime}"
        for path, x in a.entries.items()
        if path in b.entries and x.mtime != b.entries[path].mtime
    ]
    if times:
        findings.append(
            Finding("(modification times)", f"{len(times)} differ", limit(times))
        )
    if list(a.entries) != list(b.entries) and a.entries.keys() == b.entries.keys():
        findings.append(
            Finding(
                "(file order)",
                "the same files are stored in another order",
                limit(diff_lines(list(a.entries), list(b.entries))),
            )
        )
    # Changed files also change their metadata, such as the compressed size
    if same_contents and sorted(a.metadata) != sorted(b.metadata):
        changes = diff_lines(sorted(a.metadata), sorted(b.metadata))
        findings.append(Finding("(package metadata)", "differs", limit(changes)))
    return findings


def local_commands(original: Path) -> list[str]:
    # How to repeat a comparison made by GitHub Actions
    repository = os.environ.get("GITHUB_REPOSITORY")
    run_id = os.environ.get("GITHUB_RUN_ID")
    if not repository or not run_id:
        return []
    name = original.name
    files = [name]
    for suffix in (".map", ".debug"):
        if original.with_suffix(suffix).is_file():
            files.append(original.with_suffix(suffix).name)
    artifacts = f"repos/{repository}/actions/runs/{run_id}/artifacts"
    return [
        "mkdir -p original rebuild",
        # `gh run download` only supports zipped artifacts
        *(
            f"gh api \"$(gh api '{artifacts}?name={file}' --jq '.artifacts[0].archive_download_url')\" > original/{file}"
            for file in files
        ),
        f"gh run download {run_id} -R {repository} -n rebuilt-{original.stem} -D rebuild",
        f"python3 build-aux/compare-artifacts.py original/{name} rebuild/{name}",
    ]


def print_report(
    name: str, header: list[str], findings: list[Finding], commands: list[str]
) -> None:
    print(
        f"::error title=Could not be reproduced::{name}: "
        + "; ".join(limit([f"{f.path}: {f.summary}" for f in findings], 5))
    )
    print("\n".join(header))
    for finding in findings:
        if not finding.details:
            print(f"{finding.path}: {finding.summary}")
            continue
        print(f"::group::{finding.path}: {finding.summary}")
        print("\n".join(finding.details))
        print("::endgroup::")
    if commands:
        print("::group::Compare locally")
        print("\n".join(commands))
        print("::endgroup::")


def write_summary(
    path: str,
    name: str,
    header: list[str],
    findings: list[Finding],
    commands: list[str],
) -> None:
    lines = [f"### ❌ `{name}` could not be reproduced", ""]
    lines += [f"- {line}" for line in header]
    for index, finding in enumerate(findings[:100]):
        title = f"<code>{html.escape(finding.path)}</code>: {finding.summary}"
        # The size of the summary is limited
        if not finding.details or index >= 15:
            lines += ["", title]
            continue
        lines += ["", f"<details><summary>{title}</summary>", "", "````diff"]
        lines += [*finding.details, "````", "", "</details>"]
    if len(findings) > 100:
        lines += ["", f"... and {len(findings) - 100} more, see the log"]
    if commands:
        lines += ["", "<details><summary>Compare locally</summary>", "", "```sh"]
        lines += [*commands, "```", "", "</details>"]
    with open(path, "a", encoding="utf-8") as file:
        file.write("\n".join(lines) + "\n\n")


def parse_argv() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Check that two builds of a package are identical."
    )
    parser.add_argument("original", type=Path, help="Package from the original build")
    parser.add_argument("rebuild", type=Path, help="Package from the rebuild")
    return parser.parse_args()


def main() -> int:
    args = parse_argv()

    # Windows defaults to a legacy code page when the output isn't a terminal
    sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")

    a, b = args.original.read_bytes(), args.rebuild.read_bytes()
    name = args.rebuild.name
    header = [
        f"{label}: {len(data):,} bytes, SHA-256 {hashlib.sha256(data).hexdigest()}"
        for label, data in (("Original", a), ("Rebuild", b))
    ]
    summary_path = os.environ.get("GITHUB_STEP_SUMMARY")
    if a == b:
        print(f"{name} was reproduced\n{header[1]}")
        if summary_path:
            with open(summary_path, "a", encoding="utf-8") as file:
                file.write(f"✅ `{name}` was reproduced\n\n")
        return 0

    findings: list[Finding] = []
    contents = "the files inside are identical"
    try:
        findings += compare_packages(
            read_package(args.original),
            read_package(args.rebuild),
            (read_symbols(args.original), read_symbols(args.rebuild)),
        )
    except (OSError, RuntimeError, zipfile.BadZipFile) as exc:
        # The packages are known to differ, so report at least that
        contents = "the files inside couldn't be compared"
        findings.append(Finding("(unpacking)", " ".join(str(exc).split())))

    if all(finding.path.startswith("(") for finding in findings):
        summary, details = compare_data(a, b)
        findings.append(Finding("(package)", f"{contents}, {summary}", details))

    commands = local_commands(args.original)
    print_report(name, header, findings, commands)
    if summary_path:
        write_summary(summary_path, name, header, findings, commands)
    return 1


if __name__ == "__main__":
    sys.exit(main())
