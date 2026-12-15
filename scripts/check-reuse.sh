#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Licensing gate: `reuse lint` (REUSE specification 3.3, with the pinned reuse in
# .tools/venv) over a copy of the project tree.
#
# Why a copy: REUSE skips ignored files, such as build output, only through git's
# ignore rules and only when it finds a .git directory above them. This gate never
# uses git, so linting the tree itself would also lint build/ and .tools/, tens of
# thousands of generated and third-party files, and fail on all of them, and the
# release packages in dist/. The copy leaves those three directories out. It is made in the system's temporary directory,
# where no .git can be found above it, and it never contains or gains a .git of its
# own: that would switch the ignore rules on after all. Both are checked.
#
# Exit status: 0 compliant, 1 not compliant, 2 the check could not run.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
reuse="$root/.tools/venv/bin/reuse"

die() {
    printf 'check-reuse: error: %s\n' "$*" >&2
    exit 2
}

[[ -x "$reuse" ]] || die "$reuse is missing; run scripts/bootstrap-tools.sh"
command -v rsync >/dev/null || die "rsync is needed to make the copy that reuse lints, and was not found"

scratch=$(mktemp -d "${TMPDIR:-/tmp}/kartrush-reuse.XXXXXX") || die "cannot create a temporary directory"
trap 'rm -rf -- "$scratch"' EXIT
copy="$scratch/project"

# A .git in the temporary directory or above it would make REUSE treat the copy as
# part of that repository.
dir="$scratch"
while [[ "$dir" != / ]]; do
    [[ ! -e "$dir/.git" ]] || die "$dir/.git exists, so REUSE would take the copy for part of a git repository; set TMPDIR to a directory outside it"
    dir="$(dirname "$dir")"
done

# The three exclusions are anchored (a leading /) so that they skip only the top-level
# build/, .tools/ and dist/: a build/ directory deeper down is source like any other
# and must be linted. ".git" is not anchored: none may end up in the copy at any depth.
# --chmod keeps the copy deletable whatever the permissions of the original.
rsync -a --chmod=u+rwX --exclude=/build --exclude=/.tools --exclude=/dist --exclude=.git "$root/" "$copy/" ||
    die "rsync could not copy the project to $copy"
[[ ! -e "$copy/.git" ]] || die "the copy contains a .git"
# An empty copy would lint as compliant.
[[ -n "$(find "$copy" -type f -print -quit)" ]] || die "the copy of $root holds no files"

status=0
"$reuse" --root "$copy" lint >"$scratch/lint.out" 2>&1 || status=$?

# reuse names files by absolute path, here inside the temporary copy; show them as
# project-relative paths, which is what the person fixing them needs.
awk -v prefix="$copy/" '{ while ((i = index($0, prefix)) > 0) $0 = substr($0, 1, i - 1) substr($0, i + length(prefix)); print }' \
    "$scratch/lint.out"

[[ ! -e "$copy/.git" ]] || die "reuse left a .git in the copy"
case "$status" in
0) echo "check-reuse: PASS" ;;
1)
    echo "check-reuse: FAIL: the files listed above lack valid copyright and licence information (every file we write starts with the SPDX header; see CONTRIBUTING.md)" >&2
    exit 1
    ;;
*) die "reuse lint failed to run (exit status $status); see above" ;;
esac
