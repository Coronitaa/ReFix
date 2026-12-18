#!/usr/bin/env python3
"""Zero-dependency preflight checker for ReFix AI-assisted contributions.

Usage:
  python .agents/skills/refixer/scripts/refix_preflight.py --diff
  python .agents/skills/refixer/scripts/refix_preflight.py --log path/to/ReFix.log
  python .agents/skills/refixer/scripts/refix_preflight.py --diff --base main
"""

from __future__ import annotations

import argparse
import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

SENSITIVE_PATTERNS = (
    re.compile(r"\.priv$", re.IGNORECASE),
    re.compile(r"\.pfx$", re.IGNORECASE),
    re.compile(r"\.p12$", re.IGNORECASE),
    re.compile(r"\.key$", re.IGNORECASE),
    re.compile(r"(^|/)sign_dlls\.ps1$", re.IGNORECASE),
    re.compile(r"(^|/)cloud_keys\.local\.h$", re.IGNORECASE),
    re.compile(r"(^|/)client_secret_.*\.json$", re.IGNORECASE),
)

# Legacy/mod paths exempt from the new core hardcode warning.
CORE_HARDCODE_EXEMPT_PREFIXES = (
    "src/games/",
    "src/mods/game_scope.cpp",
    "src/csgo_",
    "src/overlay/csgo/",
    "src/refix_pa_",
)

HARDCODE_APPID_RE = re.compile(
    r"\b(?:app_?id|AppId|RealAppId|gameId)\s*==\s*(?!0\b|480\b)[0-9]{4,}\b",
    re.IGNORECASE,
)
HARDCODE_EXE_RE = re.compile(
    r"(?:exe_?name|GetModuleFileName|wcsstr|strstr|_wcsicmp|_stricmp).{0,60}\.exe\"",
    re.IGNORECASE,
)

LOG_ALERT_PATTERNS = (
    ("CRASH/EXCEPTION", re.compile(r"\b(CRASH|EXCEPTION|ACCESS_VIOLATION|FATAL|SEH|0xC0000005)\b", re.IGNORECASE)),
    ("MOD_REFUSED", re.compile(r"\[ModHost\].*(refus|reject|invalid|not loaded|untrusted|revoked|fail|error)", re.IGNORECASE)),
    ("OVERLAY_MOD_OFF", re.compile(r"\[OverlayMods\].*turned off", re.IGNORECASE)),
    ("LICENSE_OR_STORE_ERR", re.compile(r"(0x800705b4|No license|license check fail|XStore.*fail|Ecom.*fail)", re.IGNORECASE)),
    ("UNHANDLED_OPCODE", re.compile(r"(unhandled\s+(op|opcode|msg|message)|unknown\s+op)", re.IGNORECASE)),
    ("ERROR_LINE", re.compile(r"\b(ERROR|FAILED|DEADLOCK|TIMEOUT)\b", re.IGNORECASE)),
)


def repo_root() -> Path:
    try:
        out = subprocess.check_output(
            ["git", "rev-parse", "--show-toplevel"],
            stderr=subprocess.DEVNULL,
            text=True,
            encoding="utf-8",
            errors="replace",
        ).strip()
        return Path(out)
    except Exception:
        return Path.cwd()


def run_git(root: Path, args: list[str]) -> str:
    res = subprocess.run(
        ["git", *args],
        cwd=root,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    return res.stdout if res.returncode == 0 else ""


def check_catalog_hashes(root: Path) -> list[str]:
    issues: list[str] = []
    catalog = root / "refix_mods" / "catalog.tsv"
    if not catalog.is_file():
        return issues
    for lineno, raw in enumerate(catalog.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        cols = raw.split("\t")
        if len(cols) < 7:
            issues.append(f"WARN catalog.tsv:{lineno}: expected 7 tab-separated columns, got {len(cols)}")
            continue
        mod_file, expected_sha = cols[5].strip(), cols[6].strip().lower()
        target = root / "refix_mods" / mod_file
        if not target.is_file():
            continue
        actual_sha = hashlib.sha256(target.read_bytes()).hexdigest().lower()
        if expected_sha and actual_sha != expected_sha:
            issues.append(
                f"FAIL catalog.tsv:{lineno}: SHA-256 mismatch for {mod_file} "
                f"(catalog={expected_sha[:12]}..., disk={actual_sha[:12]}...)"
            )
    return issues


def check_graphify(root: Path) -> list[str]:
    graph_file = root / "graphify-out" / "graph.json"
    if not graph_file.is_file():
        return ["INFO graphify: graphify-out/graph.json not found (optional: build with `/graphify .` to cut token use)"]
    return ["OK graphify: graphify-out/graph.json present (run `/graphify . --update` after structural edits)"]


def parse_changed_files(root: Path, base: str | None) -> list[str]:
    files: set[str] = set()
    if base:
        diff_names = run_git(root, ["diff", "--name-only", f"{base}...HEAD"])
        files.update(l.strip().replace("\\", "/") for l in diff_names.splitlines() if l.strip())
    for args in (["diff", "--name-only"], ["diff", "--cached", "--name-only"]):
        out = run_git(root, args)
        files.update(l.strip().replace("\\", "/") for l in out.splitlines() if l.strip())
    untracked = run_git(root, ["ls-files", "--others", "--exclude-standard"])
    files.update(l.strip().replace("\\", "/") for l in untracked.splitlines() if l.strip())
    return sorted(files)


def scan_diff(root: Path, base: str | None) -> int:
    fails: list[str] = []
    warns: list[str] = []
    infos: list[str] = []

    changed = parse_changed_files(root, base)
    for rel in changed:
        for pat in SENSITIVE_PATTERNS:
            if pat.search(rel):
                fails.append(f"FAIL secret/key file in working tree/diff: {rel}")
                break

    diff_chunks: list[str] = []
    if base:
        diff_chunks.append(run_git(root, ["diff", "-U0", f"{base}...HEAD"]))
    diff_chunks.append(run_git(root, ["diff", "-U0"]))
    diff_chunks.append(run_git(root, ["diff", "--cached", "-U0"]))

    current_file = ""
    for chunk in diff_chunks:
        for line in chunk.splitlines():
            if line.startswith("+++ b/"):
                current_file = line[6:].strip().replace("\\", "/")
                continue
            if not line.startswith("+") or line.startswith("+++"):
                continue
            added = line[1:]

            # Check em dashes in overlay UI source files (skip comment-only lines).
            if current_file.startswith("src/overlay/") and "\u2014" in added:
                stripped = added.lstrip()
                if not stripped.startswith("//"):
                    warns.append(f"WARN em-dash in overlay file {current_file}: {added.strip()[:100]}")

            # Check hardcoded game checks added inside ReFix core src/.
            if current_file.startswith("src/") and current_file.endswith((".c", ".cc", ".cpp", ".h", ".hpp")):
                if any(current_file.startswith(p) for p in CORE_HARDCODE_EXEMPT_PREFIXES):
                    continue
                if HARDCODE_APPID_RE.search(added):
                    warns.append(f"WARN possible hardcoded AppID in core {current_file}: {added.strip()[:100]}")
                elif HARDCODE_EXE_RE.search(added):
                    warns.append(f"WARN possible hardcoded exe check in core {current_file}: {added.strip()[:100]}")

    for msg in check_catalog_hashes(root):
        if msg.startswith("FAIL"):
            fails.append(msg)
        else:
            warns.append(msg)

    infos.extend(check_graphify(root))

    print(f"=== ReFix Preflight (--diff) | root: {root} | changed files: {len(changed)} ===")
    for item in fails:
        print(item)
    for item in warns:
        print(item)
    for item in infos:
        print(item)

    if not fails and not warns:
        print("OK diff scan: no secret leaks, core hardcodes, em-dashes, or catalog mismatches found.")
    print(f"Summary: {len(fails)} fail(s), {len(warns)} warning(s).")
    return 1 if fails else 0


def summarize_log(log_path: Path, max_per_bucket: int) -> int:
    if not log_path.is_file():
        print(f"FAIL log not found: {log_path}")
        return 1

    counts: dict[str, int] = {name: 0 for name, _ in LOG_ALERT_PATTERNS}
    samples: dict[str, list[str]] = {name: [] for name, _ in LOG_ALERT_PATTERNS}
    total_lines = 0

    with log_path.open("r", encoding="utf-8", errors="replace") as fh:
        for lineno, raw in enumerate(fh, 1):
            total_lines += 1
            line = raw.rstrip("\r\n")
            for name, pat in LOG_ALERT_PATTERNS:
                if pat.search(line):
                    counts[name] += 1
                    if len(samples[name]) < max_per_bucket:
                        samples[name].append(f"L{lineno}: {line[:220]}")
                    break

    print(f"=== ReFix Log Summary | {log_path} ({total_lines} lines) ===")
    any_hit = False
    for name, _ in LOG_ALERT_PATTERNS:
        if counts[name] == 0:
            continue
        any_hit = True
        print(f"\n[{name}] count={counts[name]} (showing up to {max_per_bucket})")
        for s in samples[name]:
            print(f"  {s}")

    if not any_hit:
        print("OK no matching crash/error/refusal/unhandled lines detected.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="ReFix preflight diff checker and log summarizer.")
    parser.add_argument("--diff", action="store_true", help="Scan git diff / working tree (default if no --log).")
    parser.add_argument("--base", type=str, default=None, help="Optional base git ref (e.g. main) for diff scan.")
    parser.add_argument("--log", type=str, default=None, help="Summarize a ReFix.log file to save context tokens.")
    parser.add_argument("--max-samples", type=int, default=8, help="Max sample lines per log bucket.")
    args = parser.parse_args()

    rc = 0
    if args.log:
        rc = max(rc, summarize_log(Path(args.log), args.max_samples))
    if args.diff or not args.log:
        rc = max(rc, scan_diff(repo_root(), args.base))
    return rc


if __name__ == "__main__":
    sys.exit(main())
