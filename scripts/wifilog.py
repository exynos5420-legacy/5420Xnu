#!/usr/bin/env python3
"""wifilog.py <var mount> [on|off]: wifid logging (com.apple.wifi.plist) to /dev/console = kernel RAM log."""
import plistlib, sys, os
p = os.path.join(sys.argv[1], 'preferences/SystemConfiguration/com.apple.wifi.plist')
d = plistlib.load(open(p, 'rb')) if os.path.exists(p) else {}
on = len(sys.argv) < 3 or sys.argv[2] == 'on'
d.update({'LoggingEnabled': on, 'LoggingFileEnabled': on, 'LoggingFile': '/dev/console'})
os.makedirs(os.path.dirname(p), exist_ok=True)
plistlib.dump(d, open(p, 'wb'))
print(p, d)
