#!/usr/bin/env python3
"""gfxquality.py <var mount> [low|high]: UIDeviceUsesLowQualityGraphics override (UIKit) in the global and
SpringBoard preferences: high = translucent/blurred backdrops (dock, folders, Control Center)."""
import plistlib, sys, os
low = len(sys.argv) > 2 and sys.argv[2] == 'low'
for f in ('.GlobalPreferences.plist', 'com.apple.springboard.plist'):
    p = os.path.join(sys.argv[1], 'mobile/Library/Preferences', f)
    d = plistlib.load(open(p, 'rb')) if os.path.exists(p) else {}
    d['UIDeviceUsesLowQualityGraphics'] = low
    plistlib.dump(d, open(p, 'wb'), fmt=plistlib.FMT_BINARY)
    os.chown(p, 501, 501)
    print(p, 'UIDeviceUsesLowQualityGraphics =', low)
