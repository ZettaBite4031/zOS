"""Deterministic native boot package construction and build-selected digest."""
from __future__ import annotations

import hashlib
from pathlib import Path
import re
import struct

HEADER = struct.Struct("<8sIIQIIQ")
ENTRY = struct.Struct("<32sIIQQQ")
MAXIMUM_BYTES = 16 * 1024 * 1024
MAXIMUM_MODULES = 64


def PackBootModules(modules):
    modules = tuple(modules)
    if len(modules) > MAXIMUM_MODULES:
        raise ValueError("Too many boot modules.")
    offset = HEADER.size + len(modules) * ENTRY.size
    directory = bytearray()
    payload = bytearray()
    names = set()
    for name, image in modules:
        if not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_.-]{0,30}", name) or name.lower() in names:
            raise ValueError(f"Invalid or duplicate boot module name: {name}")
        names.add(name.lower())
        if not image:
            raise ValueError(f"Empty boot module: {name}")
        aligned = (offset + 15) & ~15
        if aligned + len(image) > MAXIMUM_BYTES:
            raise ValueError("Boot package exceeds byte limit.")
        directory.extend(ENTRY.pack(name.encode("ascii"), 1, 0, aligned, len(image), 0))
        payload.extend(bytes(aligned - offset))
        payload.extend(image)
        offset = aligned + len(image)
    header = HEADER.pack(b"zOSBPKG\0", 1, HEADER.size, offset, len(modules), ENTRY.size, HEADER.size)
    return header + directory + payload


def NodePath(node):
    return Path(getattr(node, "abspath", node))


def WriteBootPackage(target, source, env):
    names = env["BOOT_MODULE_NAMES"]
    if len(names) != len(source):
        raise ValueError("Boot module names and images do not match.")
    modules = []
    for name, node in zip(names, source):
        path = NodePath(node)
        if not 0 < path.stat().st_size <= MAXIMUM_BYTES:
            raise ValueError(f"Invalid module image size: {path}")
        modules.append((name, path.read_bytes()))
    destination = NodePath(target[0])
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(PackBootModules(modules))
    return 0


def WriteBootPackageDigest(target, source, env):
    digest = hashlib.sha256(NodePath(source[0]).read_bytes()).digest()
    values = ", ".join(f"0x{byte:02X}" for byte in digest)
    text = ("#include <Boot/Protocol.hpp>\n\n"
            "namespace Zos::Boot {\n"
            f"    const Uint8* ExpectedBootPackageDigest() noexcept {{\n"
            f"        static constexpr Uint8 digest[]{{ {values} }};\n"
            "        return digest;\n"
            "    }\n"
            "}\n")
    destination = NodePath(target[0])
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(text, encoding="utf-8")
    return 0
