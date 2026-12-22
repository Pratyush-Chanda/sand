#!/bin/bash
# check-syscall-nrs - statically verify that the Linux syscall dispatch
# numbers in user/linuxsrv.c match the canonical x86-64 ABI numbers from
# /usr/include/asm/unistd_64.h, cross-checked against each handle() case's
# inline comment (the syscall name). Exits non-zero on any mismatch.
# Run from src/.
#
# Each dispatch line that carries a single /* name */ comment is checked:
# the case number must equal __NR_name from the header.  Removed numbers
# (54, 118, 119, 127) must not be dispatched at all.
set -u
cd "$(dirname "$0")/.."
SRC=user/linuxsrv.c
HDR1=/usr/include/x86_64-linux-gnu/asm/unistd_64.h
HDR2=/usr/include/asm/unistd_64.h
if [ -r "$HDR1" ]; then HDR="$HDR1"; elif [ -r "$HDR2" ]; then HDR="$HDR2"; else echo "SKIP: no unistd_64.h"; exit 0; fi
fail=0

# --- canonical name -> number map from the host x86-64 ABI header --------
declare -A nr
while read -r name num; do
  nr["$name"]=$num
done < <(awk '/^#define __NR_/ { sub(/^#define __NR_/, ""); print $1, $2 }' "$HDR")

# check_one case_num comment_name
#   (empty name => no comment on the case line, nothing to verify)
check_one() {
  local c=$1 name=$2
  [ -z "$name" ] && return 0
  if [ -z "${nr[$name]+set}" ]; then
    echo "NOTE: $SRC: comment '$name' not found in $HDR (not checked)"; return 0;
  fi
  if [ "${nr[$name]}" != "$c" ]; then
    echo "FAIL: $SRC: case $c comments '$name' but $HDR defines __NR_${name}=${nr[$name]}"; fail=1;
  fi
}

# --- every handle() case line with a single /* name */ comment ----------
while IFS= read -r line; do
  cnum=$(printf '%s' "$line" | sed -n 's/.*case \([0-9][0-9]*\):.*/\1/p')
  [ -z "$cnum" ] && continue
  ncase=$(printf '%s' "$line" | grep -o 'case [0-9][0-9]*:' | wc -l)
  [ "$ncase" -gt 1 ] && continue      # ambiguous which number the comment names
  name=$(printf '%s' "$line" | sed -n 's|.*/\* \([A-Za-z_][A-Za-z0-9_]*\) \*/.*|\1|p')
  check_one "$cnum" "$name"
done < <(grep -n 'case [0-9][0-9]*:' "$SRC")

# --- removed numbers must not be dispatched at all -----------------------
for nr_ in 54 118 119 127; do
  if grep -Eq "^    case $nr_:" "$SRC"; then
    echo "FAIL: $SRC: 'case $nr_:' must be removed (no longer a valid dispatch number)"; fail=1;
  fi
done

if [ $fail -ne 0 ]; then
  echo "check-syscall-nrs: FAILED"
  exit 1
fi
echo "check-syscall-nrs: all dispatch numbers match the x86-64 ABI header"
exit 0
