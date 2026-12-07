#!/bin/sh
# fbflash.sh <image> [partition]: flash a raw image straight from lk2nd fastboot (no LOS recovery),
# then verify by reading it back in 448 MiB chunks (fastboot oem read-partition) and comparing md5.
# Needs the lk2nd with the long eMMC busy timeouts (2026-12-06). Default partition: system (= SYSTEM, p18).
IMG=$1; P=${2:-system}
[ -f "$IMG" ] || { echo "usage: $0 <image> [partition]"; exit 1; }
fastboot flash "$P" "$IMG" 2>&1 | tr '\r' '\n' | grep -E "Sending|Writing|FAIL|error|Finished" || exit 1
SZ=$(stat -c %s "$IMG"); CH=$((0x1C000000)); off=0; T=$(mktemp); bad=0
while [ $off -lt $SZ ]; do
  n=$CH; [ $((off + n)) -gt $SZ ] && n=$((SZ - off))
  fastboot oem read-partition "$P:$(printf 0x%x $off):$(printf 0x%x $n)" >/dev/null 2>&1 && fastboot get_staged "$T" >/dev/null 2>&1 || { echo "readback failed at $off"; bad=1; break; }
  a=$(md5sum < "$T" | cut -c1-32); b=$(tail -c +$((off + 1)) "$IMG" | head -c $n | md5sum | cut -c1-32)
  [ "$a" = "$b" ] || { echo "MISMATCH at $(printf 0x%x $off)"; bad=1; }
  off=$((off + n))
done
rm -f "$T"; [ $bad = 0 ] && echo "VERIFY OK" || { echo "VERIFY FAILED"; exit 2; }
