#!/bin/sh
# fps.sh [dir]: display swaps/s during a slow fake swipe (cpu1mon). dir: left (default, page 1 -> 2) | right
M="timeout 30 python3 $(dirname "$0")/../cpu1mon/host/mon.py"
rd() { $M sym exy_disp_log 16 | awk '{print $5}'; }
a=$(rd); t0=$(date +%s.%N)
if [ "$1" = right ]; then $M swipe 400 800 2000 800 40; else $M swipe 2000 800 400 800 40; fi
b=$(rd); t1=$(date +%s.%N)
python3 -c "print('swaps/s during swipe ($1): %.1f' % ((0x$b-0x$a)/($t1-$t0)))"
