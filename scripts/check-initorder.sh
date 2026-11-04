#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Start-up gate for the CPU check (ruling R14). Jolt's static initialisers run
# SSE4.1 instructions before main(), so on a CPU without SSE4.2 the program would
# die of SIGILL, with no explanation, before main() could say what is missing.
# That is why src/cpucheck/CpuCheck.cpp has a file-local constructor with priority
# 101: the linker puts such an entry ahead of every initialiser without a priority,
# that is, first in .init_array. For each of kartrush, kartrush-server and
# kr_tests in the ci build (build/ci) this script fails unless
#   1. the first entry of .init_array is that constructor, and
#   2. every function the constructor can reach, in the linked binary, uses only
#      instructions that exist on baseline x86-64. The constructor is the one
#      piece of code that must run on a CPU without SSE3 to SSE4.2 and POPCNT, so
#      this guards what the first check cannot see: a template function that the
#      linker took from an object compiled with -msse4.2 (Jolt's flags), in place of
#      the copy from CpuCheck.cpp's own object, would run before the check and
#      could be the one that dies.
#
# Reading .init_array: the binaries are unstripped 64-bit little-endian
# executables, so the section holds 8-byte little-endian addresses (GNU ld writes
# the link-time address there even in a PIE, where the loader then relocates it)
# and nm names the symbol at each. The constructor is a local symbol: nm must see
# all of them, so no -g, no --extern-only, and no stripped binary. A binary that
# cannot be read this way fails the check rather than passing it unread.
#
# Reachability: a walk over the direct calls and jumps in objdump's disassembly of
# .text. Calls through the PLT leave the executable for the system's libc and
# libstdc++, which are built for baseline x86-64 anyway. An indirect call, and an
# indirect jump (a tail call through a pointer, or a switch table), cannot be
# followed, so each fails the check: nothing before the check may be a surprise.
# (A function whose address is only stored, such as an atexit callback, is not
# followed either; the CPU check registers none.) Older binutils print callq and
# jmpq for call and jmp, and both spellings are read. If the disassembly of .text
# shows no call at all, its format is not understood and the check stops, so that
# the walk can never shrink to the constructor alone without anyone noticing.
#
# The ci build is brought up to date first (a no-op when it is), so that the
# binaries inspected are never older than the sources.
#
# Exit status: 0 clean, 1 violations, 2 the check could not run.
set -euo pipefail
export LC_ALL=C

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build=build/ci
binaries=(kartrush kartrush-server kr_tests)
# As nm -C prints it. Renaming the function in CpuCheck.cpp means renaming it here.
expected='kr::cpucheck::(anonymous namespace)::requireSupportedCpuBeforeStaticInit()'

# Instructions that are not baseline x86-64 (which is SSE2, CMOV, CX8, FXSR and the x87
# set), by the instruction set that added them. The lists for SSE3 up to SSE4.2 and
# POPCNT are complete, as those are what Jolt's flags, -msse4.2 -mpopcnt, can produce;
# the later ones are a best effort, so that a change to those flags is noticed too.
# tzcnt is missing on purpose: GCC writes "rep bsf" for generic tuning, which objdump
# shows as tzcnt and which every CPU executes. "(bad)" is how objdump shows bytes it
# cannot decode.
non_baseline_families=(
    'v[a-z0-9]+' # AVX, AVX2, FMA, F16C and AVX-512: everything that is VEX or EVEX encoded
    'addsub(pd|ps)|hadd(pd|ps)|hsub(pd|ps)|lddqu|movddup|movshdup|movsldup|fisttp[a-z]*|monitor|mwait' # SSE3
    'pabs[bwd]|palignr|phadd(w|d|sw)|phsub(w|d|sw)|pmaddubsw|pmulhrsw|pshufb|psign[bwd]'               # SSSE3
    'blendp[sd]|blendvp[sd]|pblendvb|pblendw|dpp[sd]|extractps|insertps|movntdqa|mpsadbw|packusdw'     # SSE4.1
    'pcmpeqq|pextr[bdq]|phminposuw|pinsr[bdq]|pmax(sb|sd|ud|uw)|pmin(sb|sd|ud|uw)|pmuldq|pmulld|ptest'
    'pmov[sz]x(bw|bd|bq|wd|wq|dq)|round(p|s)(s|d)'
    'crc32[bwlq]?|pcmp[ei]str[im]|pcmpgtq'                                                             # SSE4.2
    'popcnt[wlq]?|lzcnt[wlq]?'                                                                         # POPCNT, LZCNT
    'andn[lq]?|bextr|blsi|blsmsk|blsr|bzhi|mulx|pdep|pext|rorx|sarx|shlx|shrx'                         # BMI1, BMI2
    'movbe[wlq]?|adcx|adox|rdrand|rdseed|cmpxchg16b|prefetchw[a-z]*|clflushopt|clwb'
    'aes(enc|dec)(last)?|aesimc|aeskeygenassist|pclmul[a-z]*|sha(1|256)[a-z0-9]*'
    'xsave[a-z0-9]*|xrstor[a-z0-9]*|xgetbv|xsetbv|\(bad\)'
)
non_baseline=$(
    IFS='|'
    printf '%s' "${non_baseline_families[*]}"
)
# What objdump prints in front of the mnemonic of the instruction it belongs to.
prefixes='rep|repz|repnz|repe|repne|lock|bnd|notrack|data16|addr32|cs|ds|es|fs|gs|ss|rex(\.[A-Z]+)?|xacquire|xrelease'

die() {
    printf 'check-initorder: error: %s\n' "$*" >&2
    exit 2
}

cd "$root"
cmake="$root/.tools/venv/bin/cmake"
[[ -x "$cmake" ]] || die "$cmake is missing; run scripts/bootstrap-tools.sh"
for tool in nm readelf objdump c++filt; do
    command -v "$tool" >/dev/null || die "$tool (binutils) was not found"
done

[[ -f "$build/build.ninja" ]] || "$cmake" --preset ci || die "cannot configure the ci preset"
"$cmake" --build --preset ci || die "the ci build failed"

scratch=$(mktemp -d "${TMPDIR:-/tmp}/kartrush-initorder.XXXXXX") || die "cannot create a temporary directory"
trap 'rm -rf -- "$scratch"' EXIT

failures=0
fail() {
    printf 'check-initorder: FAIL: %s\n' "$*" >&2
    failures=$((failures + 1))
}

# init_entries BINARY: one "INDEX ADDRESS" line per entry of .init_array, the address as
# 16 lower-case hex digits, the way nm prints it. Returns 3 if there is no .init_array.
init_entries() {
    local size
    size=$(readelf -SW "$1" | awk '
        { sub(/^[[:space:]]*\[[[:space:]]*[0-9]+\][[:space:]]*/, "") }
        $1 == ".init_array" { print $5 }
    ') || die "readelf failed on $1"
    [[ -n "$size" ]] || return 3
    # The dump is lines of "  0xADDRESS WORD WORD WORD WORD ASCII", each word four bytes in
    # file (here little-endian) order. Take exactly size/4 words, as the ASCII column could
    # look like one.
    readelf -x .init_array "$1" | awk -v size=$((16#$size)) '
        function swap(word) {
            return substr(word, 7, 2) substr(word, 5, 2) substr(word, 3, 2) substr(word, 1, 2)
        }
        /^[[:space:]]+0x[0-9a-f]+[[:space:]]/ {
            for (i = 2; i <= 5 && nwords < size / 4; i++) word[nwords++] = $i
        }
        END {
            if (nwords != size / 4 || size % 8 != 0) {
                print "init_array dump is incomplete" > "/dev/stderr"
                exit 1
            }
            for (e = 0; e < size / 8; e++) print e, swap(word[2 * e + 1]) swap(word[2 * e])
        }
    ' || die "cannot read the .init_array of $1"
}

# symbols_at ENTRIES NMOUT: "INDEX ADDRESS NAME" for every symbol at an entry's address,
# or "INDEX ADDRESS (no symbol)".
symbols_at() {
    awk '
        FNR == NR { address[$1] = $2; entries = $1 + 1; next }   # the first file: ENTRIES
        {                                                         # the second: nm --defined-only
            for (e = 0; e < entries; e++) {
                if (address[e] == $1) {
                    name = $0
                    sub(/^[0-9a-f]+ . /, "", name)
                    n[e]++
                    symbol[e, n[e]] = name
                }
            }
        }
        END {
            for (e = 0; e < entries; e++) {
                if (n[e] == 0) print e, address[e], "(no symbol)"
                for (k = 1; k <= n[e]; k++) print e, address[e], symbol[e, k]
            }
        }
    ' "$1" "$2"
}

# reachable BINARY ADDRESS: walks the calls and jumps from the function at ADDRESS in
# objdump's disassembly of .text (no demangling: "<" and ">" occur in C++ names).
# Prints "FUNCTIONS n", then "BAD function mnemonic..." for each reachable function that
# uses a non-baseline instruction and "INDIRECT function", "INDIRECTJMP function" or
# "UNRESOLVED function" for each call or jump it cannot follow.
reachable() {
    objdump -d -j .text --no-show-raw-insn -w "$1" |
        NON_BASELINE="^($non_baseline)\$" PREFIXES="^($prefixes)\$" awk -v root="$2" '
        BEGIN {
            bad = ENVIRON["NON_BASELINE"]
            prefix = ENVIRON["PREFIXES"]
            sub(/^0+/, "", root)
        }
        function edge(to) {
            if (to != cur && !((cur, to) in seen)) {
                seen[cur, to] = 1
                calls[cur] = calls[cur] " " to
            }
        }
        # A function starts: "0000000000001390 <_ZN2kr...>:".
        /^[0-9a-f]+ <.*>:$/ {
            address = $1
            sub(/^0+/, "", address)
            cur = $2
            sub(/^</, "", cur)
            sub(/>:$/, "", cur)
            start[address] = cur
            next
        }
        # An instruction: "    1390:<TAB>endbr64".
        cur != "" && /^[[:space:]]+[0-9a-f]+:\t/ {
            text = $0
            sub(/^[^\t]*\t/, "", text)
            instructions[cur]++
            n = split(text, token, /[[:space:]]+/)
            k = 1   # skip the prefixes in front of the mnemonic
            while (k < n && token[k] ~ prefix) k++
            mnemonic = token[k]
            if (mnemonic ~ bad) uses[cur] = uses[cur] " " mnemonic
            if (mnemonic == "callq") mnemonic = "call"   # older binutils
            if (mnemonic == "jmpq") mnemonic = "jmp"
            if (mnemonic == "call") total_calls++
            if (mnemonic == "call" || mnemonic ~ /^j[a-z]+$/) {
                operand = text
                sub(/[[:space:]]*#.*$/, "", operand)   # objdump adds "# address <symbol>" to some operands
                if (operand ~ /\*/) {
                    if (mnemonic == "call") indirect[cur] = 1
                    else if (mnemonic == "jmp") indirect_jump[cur] = 1
                } else if (match(operand, /<[^>]+>/)) {
                    target = substr(operand, RSTART + 1, RLENGTH - 2)
                    sub(/\+0x[0-9a-f]+$/, "", target)   # a jump into the middle of a function
                    if (target !~ /@plt$/) edge(target)
                } else if (mnemonic == "call") {
                    unresolved[cur] = 1
                }
            }
        }
        END {
            if (total_calls == 0) {
                print "no call instruction was recognised in .text (objdump output changed?)" > "/dev/stderr"
                exit 1
            }
            if (!(root in start)) {
                print "no function starts at address " root > "/dev/stderr"
                exit 1
            }
            if (instructions[start[root]] == 0) {
                print "no instructions were read for the function at address " root " (objdump output changed?)" > "/dev/stderr"
                exit 1
            }
            count = 0
            queue[count++] = start[root]
            visited[start[root]] = 1
            for (i = 0; i < count; i++) {
                m = split(calls[queue[i]], callee, " ")
                for (j = 1; j <= m; j++) {
                    if (!(callee[j] in visited)) {
                        visited[callee[j]] = 1
                        queue[count++] = callee[j]
                    }
                }
            }
            print "FUNCTIONS", count
            for (i = 0; i < count; i++) {
                f = queue[i]
                if (f in uses) print "BAD", f, uses[f]
                if (f in indirect) print "INDIRECT", f
                if (f in indirect_jump) print "INDIRECTJMP", f
                if (f in unresolved) print "UNRESOLVED", f
            }
        }
    '
}

for binary in "${binaries[@]}"; do
    path="$build/bin/$binary"
    [[ -x "$path" ]] || die "$root/$path was not built"
    header=$(readelf -hW "$path") || die "readelf failed on $path"
    [[ "$header" == *ELF64* && "$header" == *"little endian"* && "$header" == *X86-64* ]] ||
        die "$path is not a 64-bit little-endian x86-64 ELF file, which is all this check can read"

    rc=0
    init_entries "$path" >"$scratch/entries.txt" || rc=$?
    if ((rc == 3)); then
        fail "$binary has no .init_array section, so the CPU check's constructor is not linked in"
        continue
    fi
    nm -C --defined-only "$path" >"$scratch/symbols.txt" || die "nm failed on $path"
    symbols_at "$scratch/entries.txt" "$scratch/symbols.txt" >"$scratch/resolved.txt"
    entries=$(wc -l <"$scratch/entries.txt")

    # 1. Is the first entry the CPU check?
    first=$(awk '$1 == 0 { $1 = ""; $2 = ""; sub(/^ +/, ""); print }' "$scratch/resolved.txt")
    if [[ $'\n'"$first"$'\n' != *$'\n'"$expected"$'\n'* ]]; then
        fail "$binary: the first entry of .init_array is not the CPU check. It is: ${first//$'\n'/, }"
        if [[ "$first" == "(no symbol)" ]]; then
            echo "    (no symbol at that address: the binary may be stripped, or its linker may keep .init_array" >&2
            echo "    addresses in relocations only, where this check, which reads GNU ld's output, does not look)" >&2
        fi
        echo "    the entries in order (of $entries), with their symbols:" >&2
        awk '$1 < 6 {
            position = $1; address = $2
            $1 = ""; $2 = ""; sub(/^ +/, "")
            printf "      [%d] 0x%s %s\n", position, address, $0
        }' "$scratch/resolved.txt" >&2
        echo "    $expected must come first," >&2
        echo "    so that it runs before Jolt's static initialisers (see src/cpucheck/CpuCheck.cpp)." >&2
        continue
    fi

    # 2. Does everything it can reach run on baseline x86-64?
    address=$(awk '$1 == 0 { print $2; exit }' "$scratch/resolved.txt")
    reachable "$path" "$address" >"$scratch/reach.txt" ||
        die "cannot walk the code reachable from the CPU check in $path"
    functions=$(awk '$1 == "FUNCTIONS" { print $2 }' "$scratch/reach.txt")
    problems=$(awk '$1 != "FUNCTIONS"' "$scratch/reach.txt")
    if [[ -n "$problems" ]]; then
        fail "$binary: code that runs before the CPU check has passed cannot be shown to run on baseline x86-64:"
        while read -r kind symbol mnemonics; do
            demangled=$(c++filt <<<"$symbol")
            case "$kind" in
            BAD) echo "    $demangled uses ${mnemonics# }" >&2 ;;
            INDIRECT) echo "    $demangled makes an indirect call, which this check cannot follow" >&2 ;;
            INDIRECTJMP)
                echo "    $demangled makes an indirect jump (a tail call through a pointer, or a switch table)," \
                    "which this check cannot follow" >&2
                ;;
            UNRESOLVED) echo "    $demangled makes a call to an address without a symbol" >&2 ;;
            esac
        done <<<"$problems"
        continue
    fi
    echo "check-initorder: $binary: the CPU check is first of $entries .init_array entries;" \
        "the $functions functions it reaches use only baseline x86-64"
done

if ((failures > 0)); then
    echo "check-initorder: FAIL ($failures binaries)" >&2
    exit 1
fi
echo "check-initorder: PASS"
