#!/usr/bin/env python3
"""Build a binary .rpm package from a staged file tree.

This is a self-contained RPM v3 writer (no rpmbuild required). It produces a
valid lead + signature header + main header + gzip-compressed newc cpio payload.

Usage:
  build_rpm.py --root STAGE_ROOT --version 0.1.0 --release 1 \
               --arch x86_64 --out dist/paipai-ai-assistant-0.1.0-1.x86_64.rpm
"""

import argparse
import gzip
import hashlib
import os
import struct
import sys
import time

# Header entry types
INT16 = 3
INT32 = 4
STRING = 6
BIN = 7
STRING_ARRAY = 8
I18NSTRING = 9

# Tags
TAG_NAME = 1000
TAG_VERSION = 1001
TAG_RELEASE = 1002
TAG_SUMMARY = 1004
TAG_DESCRIPTION = 1005
TAG_BUILDTIME = 1006
TAG_BUILDHOST = 1007
TAG_SIZE = 1009
TAG_LICENSE = 1014
TAG_GROUP = 1016
TAG_OS = 1021
TAG_ARCH = 1022
TAG_OLDFILENAMES = 1027
TAG_FILESIZES = 1028
TAG_FILEMODES = 1030
TAG_FILERDEVS = 1033
TAG_FILEMTIMES = 1034
TAG_FILEDIGESTS = 1035
TAG_FILELINKTOS = 1036
TAG_FILEFLAGS = 1037
TAG_FILEUSERNAME = 1039
TAG_FILEGROUPNAME = 1040
TAG_SOURCERPM = 1044
TAG_PROVIDENAME = 1047
TAG_REQUIREFLAGS = 1048
TAG_REQUIRENAME = 1049
TAG_REQUIREVERSION = 1050
TAG_FILEDEVICES = 1095
TAG_FILEINODES = 1096
TAG_FILELANGS = 1097
TAG_PREFIXES = 1098
TAG_PROVIDEFLAGS = 1112
TAG_PROVIDEVERSION = 1113
TAG_BASENAMES = 1116
TAG_DIRINDEXES = 1117
TAG_DIRNAMES = 1118
TAG_PAYLOADFORMAT = 1124
TAG_PAYLOADCOMPRESSOR = 1125
TAG_PAYLOADFLAGS = 1126
TAG_FILECOLORS = 1140
TAG_FILEDIGESTALGO = 5011
DIGEST_ALGO_SHA256 = 8

# Signature tags
SIGTAG_SHA1 = 269
SIGTAG_SHA256 = 273
SIGTAG_SIZE = 1000
SIGTAG_MD5 = 1004
SIGTAG_PAYLOADSIZE = 1007

REQUIRES = [
    "libc.so.6()(64bit)",
    "libstdc++.so.6()(64bit)",
    "libgcc_s.so.1()(64bit)",
    "libQt6Core.so.6()(64bit)",
    "libQt6Gui.so.6()(64bit)",
    "libQt6Widgets.so.6()(64bit)",
    "libQt6Svg.so.6()(64bit)",
]


def _pad(data: bytes, align: int) -> bytes:
    rem = len(data) % align
    if rem:
        data += b"\x00" * (align - rem)
    return data


def _string_array(values):
    return b"".join(v.encode("utf-8") + b"\x00" for v in values)


def _int32_array(values):
    return b"".join(struct.pack(">I", v & 0xFFFFFFFF) for v in values)


def _int16_array(values):
    return b"".join(struct.pack(">H", v & 0xFFFF) for v in values)


def make_header(entries):
    """entries: list of (tag, type, count, bytes). Returns padded header bytes."""
    entries = sorted(entries, key=lambda e: e[0])
    index = bytearray()
    store = bytearray()
    for tag, typ, count, data in entries:
        align = 4 if typ in (INT32, INT16, BIN) else 1
        if align > 1:
            store = bytearray(_pad(bytes(store), align))
        offset = len(store)
        index += struct.pack(">IIII", tag, typ, offset, count)
        store += data
    hsize = len(store)
    header = b"\x8e\xad\xe8\x01" + b"\x00\x00\x00\x00"
    header += struct.pack(">II", len(entries), hsize) + bytes(index) + bytes(store)
    return _pad(header, 8)


def cpio_newc(files, mtime):
    """files: list of (dest_path_without_leading_slash, mode, data)."""
    out = bytearray()

    def add_entry(name, ino, mode, data, nlink=1):
        name_b = name.encode("utf-8") + b"\x00"
        fields = (
            ino,
            mode,
            0,  # uid
            0,  # gid
            nlink,
            mtime,
            len(data),
            0,  # devmajor
            0,  # devminor
            0,  # rdevmajor
            0,  # rdevminor
            len(name_b),
            0,  # check
        )
        hdr = b"070701" + b"".join(f"{v:08x}".encode("ascii") for v in fields)
        out.extend(hdr)
        out.extend(name_b)
        while len(out) % 4:
            out.append(0)
        out.extend(data)
        while len(out) % 4:
            out.append(0)

    for i, (path, mode, data) in enumerate(files, start=1):
        add_entry("./" + path.lstrip("/"), i, mode, data)
    add_entry("TRAILER!!!", 0, 0, b"", nlink=1)
    return bytes(out)


def collect_files(root):
    result = []
    tops = sorted(os.listdir(root))
    for top in tops:
        if top == "DEBIAN":
            continue
        top_path = os.path.join(root, top)
        if not os.path.isdir(top_path):
            continue
        for dirpath, dirnames, filenames in os.walk(top_path):
            dirnames.sort()
            for fn in sorted(filenames):
                full = os.path.join(dirpath, fn)
                st = os.stat(full)
                if not os.path.isfile(full):
                    continue
                if st.st_mode & 0o111:
                    mode = 0o100755
                else:
                    mode = 0o100644
                with open(full, "rb") as f:
                    data = f.read()
                rel = os.path.relpath(full, root).replace(os.sep, "/")
                result.append((rel, mode, data, int(st.st_mtime)))
    return result


def build_rpm(root, version, release, arch, out_path, summary, description, license_):
    files = collect_files(root)
    if not files:
        raise SystemExit("no files found under %s" % root)

    now = int(os.environ.get("SOURCE_DATE_EPOCH", time.time()))
    cpio_data = cpio_newc([(p, m, d) for p, m, d, _ in files], now)
    payload = gzip.compress(cpio_data, compresslevel=9, mtime=0)

    basenames = []
    dirnames = []
    dirindexes = []
    dir_map = {}
    oldfilenames = []
    filesizes = []
    filemodes = []
    filemtimes = []
    filedigests = []
    filelinktos = []
    fileflags = []
    fileusers = []
    filegroups = []
    filerdevs = []
    filelangs = []
    filedevices = []
    fileinodes = []
    filecolors = []
    total_size = 0

    for ino, (path, mode, data, mtime) in enumerate(files, start=1):
        full = "/" + path
        oldfilenames.append(full)
        base = os.path.basename(path)
        dirname = "/" + os.path.dirname(path) + "/"
        if dirname == "//":
            dirname = "/"
        if dirname not in dir_map:
            dir_map[dirname] = len(dirnames)
            dirnames.append(dirname)
        basenames.append(base)
        dirindexes.append(dir_map[dirname])
        filesizes.append(len(data))
        total_size += len(data)
        filemodes.append(mode)
        filemtimes.append(mtime)
        filedigests.append(hashlib.sha256(data).hexdigest())
        filelinktos.append("")
        fileflags.append(0)
        fileusers.append("root")
        filegroups.append("root")
        filerdevs.append(0)
        filelangs.append("")
        filedevices.append(1)
        fileinodes.append(ino)
        filecolors.append(0)

    n = len(files)
    entries = [
        (TAG_NAME, STRING, 1, b"paipai-ai-assistant\x00"),
        (TAG_VERSION, STRING, 1, version.encode() + b"\x00"),
        (TAG_RELEASE, STRING, 1, release.encode() + b"\x00"),
        (TAG_SUMMARY, I18NSTRING, 1, summary.encode() + b"\x00"),
        (TAG_DESCRIPTION, I18NSTRING, 1, description.encode() + b"\x00"),
        (TAG_BUILDTIME, INT32, 1, struct.pack(">I", now)),
        (TAG_BUILDHOST, STRING, 1, b"localhost\x00"),
        (TAG_SIZE, INT32, 1, struct.pack(">I", total_size)),
        (TAG_LICENSE, STRING, 1, license_.encode() + b"\x00"),
        (TAG_GROUP, I18NSTRING, 1, b"Applications/System\x00"),
        (TAG_OS, STRING, 1, b"linux\x00"),
        (TAG_ARCH, STRING, 1, arch.encode() + b"\x00"),
        (TAG_SOURCERPM, STRING, 1,
         f"paipai-ai-assistant-{version}-{release}.src.rpm".encode() + b"\x00"),
        (TAG_OLDFILENAMES, STRING_ARRAY, n, _string_array(oldfilenames)),
        (TAG_FILESIZES, INT32, n, _int32_array(filesizes)),
        (TAG_FILEMODES, INT16, n, _int16_array(filemodes)),
        (TAG_FILERDEVS, INT16, n, _int16_array(filerdevs)),
        (TAG_FILEMTIMES, INT32, n, _int32_array(filemtimes)),
        (TAG_FILEDIGESTS, STRING_ARRAY, n, _string_array(filedigests)),
        (TAG_FILELINKTOS, STRING_ARRAY, n, _string_array(filelinktos)),
        (TAG_FILEFLAGS, INT32, n, _int32_array(fileflags)),
        (TAG_FILEUSERNAME, STRING_ARRAY, n, _string_array(fileusers)),
        (TAG_FILEGROUPNAME, STRING_ARRAY, n, _string_array(filegroups)),
        (TAG_FILEDEVICES, INT32, n, _int32_array(filedevices)),
        (TAG_FILEINODES, INT32, n, _int32_array(fileinodes)),
        (TAG_FILELANGS, STRING_ARRAY, n, _string_array(filelangs)),
        (TAG_PREFIXES, STRING_ARRAY, 1, _string_array(["/usr"])),
        (TAG_BASENAMES, STRING_ARRAY, n, _string_array(basenames)),
        (TAG_DIRINDEXES, INT32, n, _int32_array(dirindexes)),
        (TAG_DIRNAMES, STRING_ARRAY, len(dirnames), _string_array(dirnames)),
        (TAG_PROVIDENAME, STRING_ARRAY, 1, _string_array(["paipai-ai-assistant"])),
        (TAG_PROVIDEFLAGS, INT32, 1, _int32_array([0])),
        (TAG_PROVIDEVERSION, STRING_ARRAY, 1,
         _string_array([f"{version}-{release}"])),
        (TAG_REQUIRENAME, STRING_ARRAY, len(REQUIRES), _string_array(REQUIRES)),
        (TAG_REQUIREFLAGS, INT32, len(REQUIRES), _int32_array([0] * len(REQUIRES))),
        (TAG_REQUIREVERSION, STRING_ARRAY, len(REQUIRES),
         _string_array([""] * len(REQUIRES))),
        (TAG_PAYLOADFORMAT, STRING, 1, b"cpio\x00"),
        (TAG_PAYLOADCOMPRESSOR, STRING, 1, b"gzip\x00"),
        (TAG_PAYLOADFLAGS, STRING, 1, b"9\x00"),
        (TAG_FILECOLORS, INT32, n, _int32_array(filecolors)),
        (TAG_FILEDIGESTALGO, INT32, 1, struct.pack(">I", DIGEST_ALGO_SHA256)),
    ]
    header = make_header(entries)

    header_payload = header + payload
    md5 = hashlib.md5(header_payload).digest()
    sha1 = hashlib.sha1(header_payload).hexdigest().encode() + b"\x00"
    sha256 = hashlib.sha256(header_payload).hexdigest().encode() + b"\x00"
    sig_entries = [
        (SIGTAG_SHA1, STRING, 1, sha1),
        (SIGTAG_SHA256, STRING, 1, sha256),
        (SIGTAG_SIZE, INT32, 1, struct.pack(">I", len(header_payload))),
        (SIGTAG_MD5, BIN, 16, md5),
        (SIGTAG_PAYLOADSIZE, INT32, 1, struct.pack(">I", len(cpio_data))),
    ]
    sig_header = make_header(sig_entries)

    lead = bytearray()
    lead += b"\xed\xab\xee\xdb"            # magic
    lead += bytes([3, 0])                 # major, minor
    lead += struct.pack(">H", 0)          # type: binary
    lead += struct.pack(">H", 1)          # archnum (legacy)
    name = b"paipai-ai-assistant"
    lead += name + b"\x00" * (66 - len(name))
    lead += struct.pack(">H", 1)          # osnum: Linux
    lead += struct.pack(">H", 5)          # signature type: header
    lead += b"\x00" * 16                  # reserved
    assert len(lead) == 96, len(lead)

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(lead)
        f.write(sig_header)
        f.write(header)
        f.write(payload)
    return out_path, len(files), len(payload), len(header_payload)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", required=True)
    ap.add_argument("--version", required=True)
    ap.add_argument("--release", default="1")
    ap.add_argument("--arch", default="x86_64")
    ap.add_argument("--out", required=True)
    ap.add_argument("--summary", default="Desktop client for the PI coding agent")
    ap.add_argument("--description", default=(
        "Paipai AI Assistant (派派AI助手) is a native Qt6 desktop client that talks to the "
        "PI coding agent over its RPC JSONL protocol. Features streaming chat, "
        "virtualized message list, tool call display, attachments, plugin management, "
        "multi-session tabs and configuration persistence."))
    ap.add_argument("--license", dest="license_", default="AGPL-3.0-or-later")
    args = ap.parse_args()
    path, nfiles, payload_size, total = build_rpm(
        args.root, args.version, args.release, args.arch, args.out,
        args.summary, args.description, args.license_)
    print(f"rpm: {path} files={nfiles} payload={payload_size} bytes "
          f"header+payload={total} bytes")


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        sys.exit(0)
