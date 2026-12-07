#!/bin/sh
# build-image.sh [tag]: XNU + shim + cpu1mon + Wi-Fi firmware -> build/xnu-<tag>-boot.img (fastboot boot image for lk2nd)
# Needs: build/fw/kernelcache.k94.935.macho + DeviceTree.k94ap.bin and the cdhash lists from scripts/mkrootfs.py,
# build/ios-gl/mali_gld.cdhash (gpu/ios-gl/build.sh), build/iosbin/exytouchd.cdhash (iosbin/build.sh),
# cpu1mon/cpu1mon.bin (make -C cpu1mon), build/fw/wifi.pack (scripts/mkrootfs.py --stock-system).
set -e
cd "$(dirname "$0")/.."
T=${1:-dev}
TC=""
for f in build/cdhash/*.cdhash build/ios-gl/mali_gld.cdhash build/iosbin/exytouchd.cdhash; do
  [ -f "$f" ] && TC="$TC --trust-cache $f"
done
MON=""; [ -f cpu1mon/cpu1mon.bin ] && MON="--mon cpu1mon/cpu1mon.bin"
BLOB=""; [ -f build/fw/wifi.pack ] && BLOB="--blob 0x59900000:build/fw/wifi.pack"
python3 tools/mkxnu5420.py --fb --disp --gpu --bootimg --emmc-root --emmc-var --normal-boot $TC \
  --wdt-sec ${WDT_SEC:-120} $MON $BLOB -o build/xnu.bin \
  --args "-v cpus=1 debug=0x8 serial=3 cs_enforcement_disable=1 amfi_get_out_of_my_way=1"
cp build/xnu-boot.img "build/xnu-$T-boot.img"
sh scripts/syms.sh
echo "built build/xnu-$T-boot.img"
