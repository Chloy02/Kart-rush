#!/bin/bash
# nm-gate.sh <nm-tool> <label> <files...>: lists libm/CRT transcendental references per object.
nmtool=$1; label=$2; shift 2
T='sin|cos|tan|asin|acos|atan|atan2|sinh|cosh|tanh|asinh|acosh|atanh|exp|exp2|expm1|exp10|log|log2|log10|log1p|logb|pow|cbrt|hypot|fmod|remainder|remquo|sincos|erf|erfc|lgamma|tgamma'
"$nmtool" -A -u "$@" 2>/dev/null | awk -v re="^_*(${T})[fl]?(_finite)?$" -v lbl="$label" '
    { sym=$NF; sub(/@.*/, "", sym); file=$1; sub(/:$/, "", file); n=split(file, p, "/"); file=p[n] }
    sym ~ re { print lbl "\t" sym "\t" file }' | sort -u
