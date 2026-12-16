#!/bin/sh
# Builds a static Toybox against musl, linked to load at 0x40000000 (where this OS loads programs),
# and drops it into linux-bin/ so `make` puts it in the initrd as /linux/toybox.
# Needs: musl-gcc (apt: musl-tools, dnf: musl-gcc), curl, make, and the Linux kernel headers.
#
# The Toybox revision is pinned, so a build is reproducible: upstream's master branch moves.
# To move the pin on purpose, look up the new commit and change TOYBOX_REV below.
TOYBOX_REV=6a0c0ef5eeb2c43e4feef9781398c1718b8bddcb
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
cd "$work"
curl -sL -o toybox.tgz "https://codeload.github.com/landley/toybox/tar.gz/$TOYBOX_REV"
tar xzf toybox.tgz
# musl does not ship the kernel headers; point it at the system ones
mkdir kinc
ln -s /usr/include/linux kinc/linux
ln -s /usr/include/asm-generic kinc/asm-generic
for d in /usr/include/x86_64-linux-gnu/asm /usr/include/asm; do [ -e "$d" ] && ln -s "$d" kinc/asm && break; done
cd toybox-*
make defconfig >/dev/null
# Toybox's shell (toysh) and its builtins are off in the default config ("pending" commands): turn them on
for c in SH CD EXIT SET UNSET EVAL EXEC EXPORT SHIFT SOURCE WAIT RETURN LOCAL BREAK CONTINUE ALIAS UNALIAS TYPE UMASK TRAP COMMAND; do
  sed -i "s/^# CONFIG_$c is not set\$/CONFIG_$c=y/" .config
done
make CC=musl-gcc CFLAGS="-I$work/kinc" \
     LDFLAGS="-static -Wl,-Ttext-segment=0x40000000 -Wl,-z,max-page-size=4096" -j4 >/dev/null
mkdir -p "$here/linux-bin"
cp toybox "$here/linux-bin/toybox"
echo "built linux-bin/toybox ($(wc -c < toybox) bytes)"
