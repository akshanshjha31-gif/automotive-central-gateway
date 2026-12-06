#!/usr/bin/env python3
# Copyright (c) 2026 Akshansh Jha
# SPDX-License-Identifier: Apache-2.0
"""Validate gateway routing configuration (YAML) and generate the C table.

The checks mirror gw_route_table_validate() in src/core/gw_route.c, so an
invalid configuration fails the firmware build instead of reaching the ECU.
The firmware re-validates the compiled table at start-up.

Usage:
    configuration_validator.py validate FILE [FILE ...]
    configuration_validator.py generate FILE -o OUT.c [--symbol NAME]
                                        [--max-routes N]

Exit status: 0 = valid, 1 = invalid configuration, 2 = usage / I/O error.
"""

from __future__ import annotations

import argparse
import hashlib
import re
import sys
from dataclasses import dataclass
from pathlib import Path

import yaml

INTERFACES = {"can0": 0, "can1": 1, "eth": 2}
FRAME_TYPES = {"data": 0, "rtr": 1, "any": 2}
ACTIONS = {"forward": 0, "drop": 1}
STD_ID_MAX = 0x7FF
EXT_ID_MAX = 0x1FFFFFFF
MAX_LEN = 8
DEFAULT_MAX_ROUTES = 64

TOP_KEYS = {"version", "routes"}
ROUTE_KEYS = {"name", "src", "id", "mask", "ext", "frame_type", "action", "dst", "len"}
NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]{0,47}$")


class ConfigError(Exception):
    """Raised for any invalid configuration. Message names the rule."""


@dataclass(frozen=True)
class Rule:
    name: str
    src: int
    id: int
    mask: int
    ext: bool
    frame_type: int
    action: int
    dst_mask: int
    min_len: int
    max_len: int


def _where(index: int, raw: dict) -> str:
    name = raw.get("name") if isinstance(raw, dict) else None
    return f"route[{index}]" + (f" '{name}'" if name else "")


def _int(value, what: str) -> int:
    # bool is a subclass of int in Python: reject it explicitly
    if isinstance(value, bool) or not isinstance(value, int):
        raise ConfigError(f"{what} must be an integer, got {value!r}")
    if value < 0:
        raise ConfigError(f"{what} must be non-negative, got {value}")
    return value


def parse_rule(index: int, raw) -> Rule:
    if not isinstance(raw, dict):
        raise ConfigError(f"route[{index}]: must be a mapping")
    where = _where(index, raw)
    unknown = set(raw) - ROUTE_KEYS
    if unknown:
        raise ConfigError(f"{where}: unknown key(s) {sorted(unknown)}")
    for key in ("name", "src", "id"):
        if key not in raw:
            raise ConfigError(f"{where}: missing required key '{key}'")

    name = raw["name"]
    if not isinstance(name, str) or not NAME_RE.match(name):
        raise ConfigError(f"{where}: name must match {NAME_RE.pattern}")

    src = raw["src"]
    if src not in INTERFACES:
        raise ConfigError(f"{where}: src must be one of {sorted(INTERFACES)}")

    ext = raw.get("ext", False)
    if not isinstance(ext, bool):
        raise ConfigError(f"{where}: ext must be true or false")
    id_max = EXT_ID_MAX if ext else STD_ID_MAX

    ident = _int(raw["id"], f"{where}: id")
    mask = _int(raw.get("mask", id_max), f"{where}: mask")
    if ident > id_max or mask > id_max:
        raise ConfigError(f"{where}: id/mask exceed the {'29' if ext else '11'}-bit range (max {id_max:#x})")
    if ident & ~mask:
        raise ConfigError(f"{where}: id {ident:#x} has bits outside mask {mask:#x}")

    frame_type = raw.get("frame_type", "data")
    if frame_type not in FRAME_TYPES:
        raise ConfigError(f"{where}: frame_type must be one of {sorted(FRAME_TYPES)}")

    action = raw.get("action", "forward")
    if action not in ACTIONS:
        raise ConfigError(f"{where}: action must be one of {sorted(ACTIONS)}")

    length = raw.get("len", [0, MAX_LEN])
    if isinstance(length, int) and not isinstance(length, bool):
        length = [length, length]
    if not (isinstance(length, list) and len(length) == 2):
        raise ConfigError(f"{where}: len must be an integer or [min, max]")
    min_len = _int(length[0], f"{where}: len min")
    max_len = _int(length[1], f"{where}: len max")
    if min_len > max_len or max_len > MAX_LEN:
        raise ConfigError(f"{where}: len range [{min_len}, {max_len}] invalid (0..8)")

    dst = raw.get("dst", [])
    if not isinstance(dst, list):
        raise ConfigError(f"{where}: dst must be a list")
    dst_mask = 0
    for d in dst:
        if d not in INTERFACES:
            raise ConfigError(f"{where}: unknown destination {d!r}")
        bit = 1 << INTERFACES[d]
        if dst_mask & bit:
            raise ConfigError(f"{where}: destination {d!r} listed twice")
        dst_mask |= bit

    if action == "forward":
        if dst_mask == 0:
            raise ConfigError(f"{where}: forward rule needs at least one destination")
        if dst_mask & (1 << INTERFACES[src]):
            raise ConfigError(f"{where}: destination equals source '{src}' (loop)")
    elif dst_mask:
        raise ConfigError(f"{where}: drop rule must not list destinations")

    return Rule(
        name=name,
        src=INTERFACES[src],
        id=ident,
        mask=mask,
        ext=ext,
        frame_type=FRAME_TYPES[frame_type],
        action=ACTIONS[action],
        dst_mask=dst_mask,
        min_len=min_len,
        max_len=max_len,
    )


def _covers(a: Rule, b: Rule) -> bool:
    """True if every frame matched by b is matched by a (b is shadowed)."""
    if a.src != b.src or a.ext != b.ext:
        return False
    if a.mask & ~b.mask or (a.id ^ b.id) & a.mask:
        return False
    if a.frame_type != FRAME_TYPES["any"] and a.frame_type != b.frame_type:
        return False
    return a.min_len <= b.min_len and a.max_len >= b.max_len


def _loop(a: Rule, b: Rule) -> bool:
    """True if a and b forward overlapping identifiers in opposite directions."""
    fwd = ACTIONS["forward"]
    any_t = FRAME_TYPES["any"]
    return (
        a.action == fwd
        and b.action == fwd
        and a.src != b.src
        and a.ext == b.ext
        and bool(a.dst_mask & (1 << b.src))
        and bool(b.dst_mask & (1 << a.src))
        and ((a.id ^ b.id) & a.mask & b.mask) == 0
        and (a.frame_type in (any_t, b.frame_type) or b.frame_type == any_t)
        and a.min_len <= b.max_len
        and b.min_len <= a.max_len
    )


def load(path: Path, max_routes: int = DEFAULT_MAX_ROUTES) -> list[Rule]:
    try:
        doc = yaml.safe_load(path.read_text(encoding="utf-8"))
    except yaml.YAMLError as exc:
        raise ConfigError(f"YAML syntax error: {exc}") from exc
    if not isinstance(doc, dict):
        raise ConfigError("top level must be a mapping")
    unknown = set(doc) - TOP_KEYS
    if unknown:
        raise ConfigError(f"unknown top-level key(s) {sorted(unknown)}")
    if doc.get("version") != 1:
        raise ConfigError("version must be 1")
    routes = doc.get("routes")
    if not isinstance(routes, list) or not routes:
        raise ConfigError("routes must be a non-empty list")
    if len(routes) > max_routes:
        raise ConfigError(f"{len(routes)} routes exceed the maximum of {max_routes}")

    rules = [parse_rule(i, r) for i, r in enumerate(routes)]

    names: dict[str, int] = {}
    for i, r in enumerate(rules):
        if r.name in names:
            raise ConfigError(f"route[{i}]: duplicate name '{r.name}' (first at route[{names[r.name]}])")
        names[r.name] = i

    for j, b in enumerate(rules):
        for i in range(j):
            a = rules[i]
            if _covers(a, b):
                raise ConfigError(f"route[{j}] '{b.name}' is unreachable: shadowed by route[{i}] '{a.name}'")
            if _loop(a, b):
                raise ConfigError(
                    f"route[{j}] '{b.name}' and route[{i}] '{a.name}' forward overlapping "
                    "identifiers in opposite directions (forwarding loop risk)"
                )
    return rules


def _c_name(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def generate(rules: list[Rule], symbol: str, source: Path) -> str:
    digest = hashlib.sha256(source.read_bytes()).hexdigest()
    rev_if = {v: k for k, v in INTERFACES.items()}
    lines = [
        "/*",
        " * GENERATED FILE - DO NOT EDIT.",
        f" * Source: {source.name} (sha256 {digest})",
        " * Generator: tools/configuration_validator.py",
        " */",
        "",
        "#include <zephyr/sys/util.h>",
        "#include <gw/gw_route.h>",
        "",
        f"static const struct gw_route_rule {symbol}_rules[] = {{",
    ]
    for i, r in enumerate(rules):
        dst = (
            " | ".join(
                f"GW_IF_BIT(GW_IF_{rev_if[b].upper()})"
                for b in range(len(INTERFACES))
                if r.dst_mask & (1 << b)
            )
            or "0"
        )
        lines += [
            f"\t[{i}] = {{",
            f"\t\t.name = {_c_name(r.name)},",
            f"\t\t.id = {r.id:#x}U,",
            f"\t\t.mask = {r.mask:#x}U,",
            f"\t\t.src_if = GW_IF_{rev_if[r.src].upper()},",
            f"\t\t.ext = {1 if r.ext else 0}U,",
            f"\t\t.frame_type = {['GW_MATCH_DATA', 'GW_MATCH_RTR', 'GW_MATCH_ANY'][r.frame_type]},",
            f"\t\t.action = {['GW_ROUTE_FORWARD', 'GW_ROUTE_DROP'][r.action]},",
            f"\t\t.dst_mask = {dst},",
            f"\t\t.min_len = {r.min_len}U,",
            f"\t\t.max_len = {r.max_len}U,",
            "\t},",
        ]
    lines += [
        "};",
        "",
        f"const struct gw_route_table {symbol} = {{",
        f"\t.rules = {symbol}_rules,",
        f"\t.count = ARRAY_SIZE({symbol}_rules),",
        "};",
        "",
    ]
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    v = sub.add_parser("validate", help="validate one or more YAML files")
    v.add_argument("files", nargs="+", type=Path)
    v.add_argument("--max-routes", type=int, default=DEFAULT_MAX_ROUTES)
    g = sub.add_parser("generate", help="validate and generate C source")
    g.add_argument("file", type=Path)
    g.add_argument("-o", "--output", type=Path, required=True)
    g.add_argument("--symbol", default="gw_routes_default")
    g.add_argument("--max-routes", type=int, default=DEFAULT_MAX_ROUTES)
    args = ap.parse_args(argv)

    if args.cmd == "validate":
        failed = 0
        for f in args.files:
            try:
                rules = load(f, args.max_routes)
                print(f"OK      {f}: {len(rules)} routes")
            except ConfigError as exc:
                print(f"INVALID {f}: {exc}")
                failed += 1
            except OSError as exc:
                print(f"ERROR   {f}: {exc}", file=sys.stderr)
                return 2
        return 1 if failed else 0

    if not re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", args.symbol):
        print(f"error: invalid C symbol {args.symbol!r}", file=sys.stderr)
        return 2
    try:
        rules = load(args.file, args.max_routes)
    except ConfigError as exc:
        print(f"error: {args.file}: {exc}", file=sys.stderr)
        return 1
    except OSError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    args.output.parent.mkdir(parents=True, exist_ok=True)
    text = generate(rules, args.symbol, args.file)
    # Only rewrite when content changes, to avoid needless rebuilds
    if not args.output.exists() or args.output.read_text(encoding="utf-8") != text:
        args.output.write_text(text, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
