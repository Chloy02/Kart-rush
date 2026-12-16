#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Prints the third-party licence manifest, THIRD-PARTY-LICENSES.txt, that every
# release package ships beside COPYING and LICENSES/ (scripts/build-release.sh):
#   scripts/make-licence-manifest.sh >THIRD-PARTY-LICENSES.txt
# It lists each library compiled into kartrush and kartrush-server and each
# third-party asset, with its SPDX licence expression and copyright holders, as
# `reuse lint` (the pinned reuse in .tools/venv, as scripts/check-reuse.sh) reads
# them from each file's header and from REUSE.toml. So it is exactly as current as
# those are, and scripts/check-reuse.sh keeps them complete.
#
# What counts: the C and C++ sources under third_party/ (their build scripts and
# documents are not in the programs, nor is raylib's tools/; doctest is in the
# tests only) and the files in assets/ that are not ours. Library names are
# below; versions come from third_party/README.md.
#
# Exit status: 0 printed, 1 the manifest cannot be made (the message says why).
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
venv="$root/.tools/venv/bin"

die() {
    printf 'make-licence-manifest: error: %s\n' "$*" >&2
    exit 1
}

[[ -x "$venv/reuse" ]] || die "$venv/reuse is missing; run scripts/bootstrap-tools.sh"

# reuse lints a copy, for the reason scripts/check-reuse.sh gives: with a .git in
# or above the tree it would ask git which files to skip.
scratch=$(mktemp -d "${TMPDIR:-/tmp}/kartrush-manifest.XXXXXX") || die "cannot create a temporary directory"
trap 'rm -rf -- "$scratch"' EXIT
dir="$scratch"
while [[ "$dir" != / ]]; do
    [[ ! -e "$dir/.git" ]] || die "$dir/.git exists, so reuse would take the copy for part of a git repository; set TMPDIR to a directory outside it"
    dir="$(dirname "$dir")"
done
mkdir "$scratch/project"
cp -r "$root/REUSE.toml" "$root/LICENSES" "$root/assets" "$root/third_party" "$scratch/project/"

# 1 is expected: licences that only files outside the copy use count as unused.
status=0
"$venv/reuse" --root "$scratch/project" lint --json >"$scratch/lint.json" || status=$?
((status <= 1)) || die "reuse lint failed to run (exit status $status)"

"$venv/python3" -I - "$scratch/lint.json" "$root/third_party/README.md" <<'EOF'
import collections, json, re, sys

lint, readme = sys.argv[1:3]
ext = "third_party/raylib/src/external/"
# Each directory in third_party/ by its name in third_party/README.md; None: not in the programs.
names = {"raylib": "raylib", "jolt": "Jolt Physics", "enet": "ENet", "recastnavigation": "Recast/Detour",
         "doctest": None}
sources = (".c", ".h", ".cpp", ".hpp", ".inl")


def fail(message):
    sys.exit(f"make-licence-manifest: error: {message}")


def version(name):  # The "Version or commit" cell of NAME's row in third_party/README.md.
    for line in open(readme, encoding="utf-8"):
        cells = [c.strip() for c in line.split("|")]
        if len(cells) > 2 and cells[1] == name:
            return re.sub(r"\s*\(.*\)", "", cells[2]).replace("`", "")
    fail(f"third_party/README.md has no row for {name}")


def holder(value):  # A copyright line without its "Copyright (C)", or "" if it is code, not a notice.
    value = re.sub(r"^(SPDX-FileCopyrightText:|Copyright)\s*(\(C\)|©)?\s*", "", value, flags=re.I)
    # raylib's sources print copyright lines too: cut their string's tail ("   //\n");").
    value = re.split(r"\\n|\s//|\s{2,}", value)[0].strip()
    return value if re.search("[A-Za-z]", value) else ""


def merged(lines):  # One line per holder: "2021 X" and "2024 X" become "2021-2024 X".
    years, verbatim = collections.defaultdict(list), {}
    for line in lines:
        m = re.match(r"([0-9][0-9 ,-]*[0-9])\s+(.+)", line)
        who = m.group(2) if m else line
        years[who] += re.findall(r"[0-9]{4}", m.group(1)) if m else []
        verbatim.setdefault(who, set()).add(line)
    out = []
    for who, ys in years.items():
        if len(verbatim[who]) == 1:
            out.append(next(iter(verbatim[who])))
        else:
            lo, hi = min(ys), max(ys)
            out.append(f"{lo}-{hi} {who}" if lo != hi else f"{lo} {who}")
    return sorted(out, key=str.lower)


assert holder('Copyright (C) 2018-2026 A B (@ab)        //\\n");') == "2018-2026 A B (@ab)"
assert holder('Copyright (C) ", ")",') == ""
assert merged(["2021 A B", "2024 A B", "1997, 2003 C"]) == ["1997, 2003 C", "2021-2024 A B"]

licences, copyrights = collections.defaultdict(set), collections.defaultdict(set)
for f in json.load(open(lint, encoding="utf-8"))["files"]:
    path = f["path"]
    parts = path.split("/")
    if parts[0] == "third_party" and len(parts) > 2:
        if parts[1] not in names:
            fail(f"third_party/{parts[1]}/ is new: give it a name in scripts/make-licence-manifest.sh")
        if names[parts[1]] is None or not path.endswith(sources) or path.startswith("third_party/raylib/tools/"):
            continue
        key = ext + parts[4] if path.startswith(ext) else "third_party/" + parts[1]
    elif parts[0] == "assets":
        if all("Kart Rush contributors" in c["value"] for c in f["copyrights"]):
            continue
        key = path
    else:
        continue
    if not f["spdx_expressions"] or not f["copyrights"]:
        fail(f"{path} has no licence or no copyright; scripts/check-reuse.sh says more")
    licences[key].update(e["value"] for e in f["spdx_expressions"])
    copyrights[key].update(filter(None, map(holder, (c["value"] for c in f["copyrights"]))))
if not licences:
    fail("reuse found no third-party files")


def entry(key, title):
    exprs = sorted(licences[key])
    expr = exprs[0] if len(exprs) == 1 else " AND ".join(f"({e})" if " " in e else e for e in exprs)
    lines = merged(copyrights[key])
    print(f"{title}\n    Licence:   {expr}\n    Copyright: {lines[0]}")
    for line in lines[1:]:
        print(f"               {line}")
    print()


print("""Kart Rush: third-party licences
===============================

Kart Rush is free software under the GNU General Public License, version 3 or
later (GPL-3.0-or-later; COPYING). Its programs, kartrush and kartrush-server,
also contain the third-party code and assets below, each under its own licence.
Licences are SPDX identifiers (https://spdx.org/licenses/); the full text of
each one named under Libraries and Assets is in LICENSES/, as
LICENSES/<identifier>.txt.

This list is made by scripts/make-licence-manifest.sh from REUSE.toml and the
headers of the files in the source; third_party/README.md there says where each
library came from.

Libraries
---------
""")
libs = sorted(k for k in licences if k.startswith("third_party/") and not k.startswith(ext))
for key in libs:
    name = names[key.split("/")[1]]
    entry(key, f"{name} {version(name)} ({key})")
print("raylib carries the libraries below in its source (third_party/raylib/src/external).\n"
      "The game's build compiles in only those its raylib configuration uses; all are listed.\n")
for key in sorted((k for k in licences if k.startswith(ext)), key=str.lower):
    entry(key, f"{key[len(ext):]} ({key})")

print("Assets\n------\n")
for key in sorted(k for k in licences if k.startswith("assets/")):
    entry(key, key)

print("""Compiler runtimes
-----------------

GCC runtime libraries (libstdc++ and libgcc), linked into every program
    Licence:   GPL-3.0-or-later WITH GCC-exception-3.1
    Copyright: Free Software Foundation, Inc.
    The exception: https://www.gnu.org/licenses/gcc-exception-3.1.html

MinGW-w64 runtime (C runtime start-up code, libmingwex and winpthreads),
linked into the Windows programs only
    Licence:   ZPL-2.1, MIT, BSD-3-Clause and others, file by file
    Copyright: the mingw-w64 project and others
    The Windows package carries its full copyright and licence notices as
    mingw-w64-runtime-copyright.txt.""")
EOF
