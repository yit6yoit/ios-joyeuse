#!/usr/bin/env python3
"""Give the running iOS its Wi-Fi network service (en0, addresses by DHCP).   wifi-service.py

iOS writes its network settings at the first start, before wland has brought up en0, so it never makes the default
"Automatic" set: a network is joined, but no address is ever asked for. This adds what iOS would have made and
restarts configd. Does nothing if there is a service for en0 already. The old file stays as preferences.plist.no-service.
(Same finding as tools/sunfish-netprefs.py in Yofuness/ios-flame.)"""
import plistlib, subprocess
from pathlib import Path

SSH = Path(__file__).resolve().parent / 'ios-ssh.sh'
PREFS = '/var/preferences/SystemConfiguration/preferences.plist'
SVC, SET = '5EE7C0DE-5EE7-4000-8000-00000000E000', '5EE7C0DE-5EE7-4000-8000-00000000A000'


def ssh(command, data=None):
    return subprocess.run([SSH, command], input=data, stdout=subprocess.PIPE, check=True, timeout=60).stdout


p = plistlib.loads(ssh(f'cat {PREFS}'))
if any(s.get('Interface', {}).get('DeviceName') == 'en0' for s in p.get('NetworkServices', {}).values()) and p.get('CurrentSet'):
    raise SystemExit('en0 has its network service already')
p.setdefault('NetworkServices', {})[SVC] = {
    'DNS': {}, 'IPv4': {'ConfigMethod': 'DHCP'}, 'IPv6': {'ConfigMethod': 'Automatic'},
    'Proxies': {'ExceptionsList': ['*.local', '169.254/16'], 'FTPPassive': 1},
    'Interface': {'DeviceName': 'en0', 'Hardware': 'AirPort', 'Type': 'Ethernet', 'UserDefinedName': 'Wi-Fi'},
    'UserDefinedName': 'Wi-Fi'}
p.setdefault('Sets', {})[SET] = {
    'Network': {'Global': {'IPv4': {'ServiceOrder': [SVC]}},
                'Interface': {'en0': {'AirPort': {'JoinModeFallback': ['DoNothing'], 'PowerEnabled': True}}},
                'Service': {SVC: {'__LINK__': f'/NetworkServices/{SVC}'}}},
    'UserDefinedName': 'Automatic'}
p['CurrentSet'] = f'/Sets/{SET}'
new = plistlib.dumps(p, fmt=plistlib.FMT_BINARY)
ssh(f'set -e; [ -e {PREFS}.no-service ] || cp -p {PREFS} {PREFS}.no-service; cat >{PREFS}.new; '
    f'[ $(wc -c <{PREFS}.new) = {len(new)} ]; chown 0:0 {PREFS}.new; chmod 644 {PREFS}.new; mv {PREFS}.new {PREFS}', new)
subprocess.run([SSH.parent / 'usb.py', 'sync'], check=True, timeout=60)
ssh('for p in $(psx configd | cut -c1-6); do kill $p; done')
print('Wi-Fi service added, configd restarted')
