#!/bin/sh
# charge.sh: put the tab back on stock so it charges: stock system via lk2nd fastboot, then
# fastboot oem reboot-edl -> download mode -> heimdall flash --BOOT stock boot.img.
# Never touches userdata (stock stays at the "can't decrypt" screen, low power). Works from
# cpu1mon (iOS running) or lk2nd fastboot.
SF=${STOCK_FW:?set STOCK_FW to the directory with the stock system.img and boot.img}
MON="python3 $(dirname "$0")/../cpu1mon/host/mon.py"
date
if timeout 5 fastboot devices | grep -q cpu1mon; then timeout 15 $MON reboot bootloader; fi
ok=0; for i in $(seq 1 90); do timeout 5 fastboot devices | grep -v cpu1mon | grep -q fastboot && { ok=1; break; }; sleep 2; done
[ $ok = 1 ] || { echo "lk2nd not found"; exit 1; }
timeout 900 fastboot flash system $SF/system.img 2>&1 | tr '\r' '\n' | grep -E "Sending|Writing|FAIL|error|Finished"
timeout 20 fastboot oem reboot-edl
ok=0; for i in $(seq 1 60); do timeout 10 heimdall detect >/dev/null 2>&1 && { ok=1; break; }; sleep 2; done
[ $ok = 1 ] || { echo "download mode not found"; exit 2; }
timeout 300 heimdall flash --BOOT $SF/boot.img 2>&1 | tail -3
date; echo done
