#!/bin/bash
# check-syscall-nrs - statically verify that the Linux syscall dispatch
# numbers in user/linuxsrv.c match the intended table. Exits non-zero on
# any mismatch. Run from src/.
#
# Intended table (x86-64 Linux ABI):
#   15  rt_sigreturn   16  ioctl
#   82  rename         87  unlink              90  chmod      (-EROFS)
#  258 mkdirat         259 mknodat    (-EROFS) 260 fchownat (-EROFS)
#  263 unlinkat        264 renameat
# Removed: 54 (ioctl used to live here), 118/119 (tcsetpgrp/tcgetpgrp),
#          127 (rt_sigreturn used to live here).
set -u
cd "$(dirname "$0")/.."
SRC=user/linuxsrv.c
fail=0

have() {  # have nr fixed-substring-of-its-case-line
  if ! grep -qF "$2" "$SRC"; then
    echo "FAIL: $SRC: missing case $1 line containing '$2'"; fail=1;
  fi
}

have 16 "    case 16:  ret = do_ioctl("
have 15 "    case 15:  ret = do_rt_sigreturn("
have 82 "    case 82:   ret = do_renameat(tid, p, AT_FDCWD, r.a0, AT_FDCWD, r.a1);"
have 87 "    case 87:   ret = do_unlinkat(tid, p, AT_FDCWD, r.a0, 0);"
have 90 "    case 90:   ret = -EROFS;"               # chmod is read-only -> EROFS
have 258 "    case 258:  ret = do_mkdirat("
have 259 "    case 259:  ret = -EROFS;"             # mknodat is read-only -> EROFS
have 260 "    case 260:  ret = -EROFS;"             # fchownat is read-only -> EROFS
have 263 "    case 263:  ret = do_unlinkat(tid, p, (long)r.a0, r.a1, r.a2);"
have 264 "    case 264:  ret = do_renameat(tid, p, (long)r.a0, r.a1, (long)r.a2, r.a3);"

for nr in 54 118 119 127; do
  if grep -Eq "^    case $nr:" "$SRC"; then
    echo "FAIL: $SRC: 'case $nr:' must be removed (no longer a valid dispatch number)"; fail=1;
  fi
done

if [ $fail -ne 0 ]; then
  echo "check-syscall-nrs: FAILED ($fail mismatch(es))"
  exit 1
fi
echo "check-syscall-nrs: all dispatch numbers match the intended table"
exit 0
