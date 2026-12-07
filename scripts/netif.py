#!/usr/bin/env python3
"""netif.py <var mount>: seed SystemConfiguration NetworkInterfaces.plist with en0 = built-in Wi-Fi."""
import plistlib, sys, os
mac = bytes.fromhex(os.environ.get("WIFI_MAC", "02:00:54:58:45:01").replace(":", ""))
d = {'Interfaces': [{
        'Active': True, 'BSD Name': 'en0', 'IOBuiltin': True, 'IOInterfaceNamePrefix': 'en',
        'IOInterfaceType': 6, 'IOInterfaceUnit': 0, 'IOMACAddress': mac,
        'SCNetworkInterfaceType': 'IEEE80211',
        'SCNetworkInterfaceInfo': {'UserDefinedName': 'Wi-Fi'}}],
     'Model': 'iPad2,2'}
p = os.path.join(sys.argv[1], 'preferences/SystemConfiguration/NetworkInterfaces.plist')
plistlib.dump(d, open(p, 'wb'))
print('wrote', p)
