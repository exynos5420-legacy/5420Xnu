#!/bin/sh
# boot.sh [image]: from lk2nd fastboot, boot the image, wait for cpu1mon (fastboot serial "cpu1mon") and switch
# the boot watchdog off (the trampoline arms it; without cpu1mon nothing would kick it).
cd "$(dirname "$0")/.."
IMG=${1:-build/xnu-dev-boot.img}
MON="python3 cpu1mon/host/mon.py"
for i in $(seq 1 60); do timeout 5 fastboot devices | grep -v cpu1mon | grep -q fastboot && break; sleep 1; done
timeout 60 fastboot boot "$IMG" || { echo "fastboot boot failed"; exit 1; }
for i in $(seq 1 60); do timeout 5 fastboot devices | grep -q cpu1mon && break; sleep 1; done
timeout 5 fastboot devices | grep -q cpu1mon || { echo "cpu1mon did not come up (image without --mon?)"; exit 2; }
timeout 10 $MON wdt off && echo "booting; watchdog off. Home screen after ~2 min. Debug: $MON log | fb out.png | status"
