"""Blanks machine-identifying, non-measurement fields in raw benchmark results.

usage: redact_results.py <file-or-dir> ...
Google Benchmark's micro.json records the host name and the binary's absolute path
(which contains the local user name). Neither is a measurement. Both are rewritten in
place by text substitution, so every other byte, every measurement included, stays
exactly as recorded. Safe to run repeatedly.
"""
import pathlib, re, sys

FIELDS = [
    (re.compile(r'("host_name":\s*)"[^"]*"'), r'\1"redacted"'),
    (re.compile(r'("executable":\s*)"[^"]*/([^/"]+)"'), r'\1"<build>/\2"'),
]


def redact(path: pathlib.Path) -> bool:
    with open(path, encoding="utf-8", newline="") as f:  # keep line endings byte-exact
        text = f.read()
    new = text
    for pattern, repl in FIELDS:
        new = pattern.sub(repl, new)
    if new != text:
        path.write_bytes(new.encode("utf-8"))
    return new != text


changed = 0
for arg in sys.argv[1:]:
    p = pathlib.Path(arg)
    for f in (sorted(p.rglob("*.json")) if p.is_dir() else [p]):
        changed += redact(f)
print(f"redacted {changed} file(s)")
