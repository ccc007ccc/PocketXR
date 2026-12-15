#!/usr/bin/env python3
"""Connect the original WiVRn client through its supported URI (run in Ubuntu)."""
import argparse
import ipaddress
import re
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('phone_address')
    parser.add_argument('pairing_pin')
    parser.add_argument('--serial', required=True, help='Quest serial from adb devices')
    parser.add_argument('--port', type=int, default=9757)
    args = parser.parse_args()
    address = ipaddress.ip_address(args.phone_address)
    if not re.fullmatch(r'[0-9]{6}', args.pairing_pin) or not 1 <= args.port <= 65535:
        raise ValueError('Expected a six-digit PIN and a valid port')
    if not re.fullmatch(r'[a-zA-Z0-9_.:\[\]-]+', args.serial):
        raise ValueError('Invalid ADB device serial')
    host = f'[{address}]' if address.version == 6 else str(address)
    uri = f'wivrn://pocketxr:{args.pairing_pin}@{host}:{args.port}'
    subprocess.run(['adb', '-s', args.serial, 'shell', 'am', 'start', '-W',
                    '-a', 'android.intent.action.VIEW', '-n',
                    'org.meumeu.wivrn.github/org.meumeu.wivrn.MainActivity',
                    '-d', uri, '-f', '0x20000000'], check=True, timeout=20)


if __name__ == '__main__':
    main()
