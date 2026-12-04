"""A small XBDM client (the console's debug monitor, port 730), for when FTP
isn't there or the input bridge needs setting up.

    python tools/xbdm.py --host 192.168.68.64 getfile "Usb0:\\Plugins\\Omni360InputBridge.ini" out.ini
    python tools/xbdm.py --host 192.168.68.64 sendfile local.ini "Usb0:\\Plugins\\Omni360InputBridge.ini"
    python tools/xbdm.py --host 192.168.68.64 cmd "xbeinfo running"
    python tools/xbdm.py --host 192.168.68.64 relaunch     # Omni360 again, from Hdd1:\\Development
    python tools/xbdm.py --host 192.168.68.64 bridge-ip    # point the input bridge at this PC

The input bridge plugin reads its ini again every few seconds while it can't
reach the PC, so bridge-ip takes effect without restarting the console (from
the plugin built 2026-12-04 on; older ones read it only at boot).

Never "magicboot COLD" from here without asking: twice it landed on the stock
dashboard with no plugins, and only a power cycle brought them back.
"""

import argparse
import socket
import struct
import sys

DEV = r'\Device\Harddisk0\Partition1\Development'


def connect(host):
    s = socket.create_connection((host, 730), timeout=10)
    f = s.makefile('rb')
    banner = f.readline()
    if not banner.startswith(b'201'):
        raise SystemExit('not XBDM: %r' % banner)
    return s, f


def command(s, f, line):
    s.sendall(line.encode('latin-1') + b'\r\n')
    return f.readline().decode('latin-1').rstrip()


def multiline(f):
    out = []
    while True:
        line = f.readline().decode('latin-1').rstrip()
        if line == '.':
            return out
        out.append(line)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--host', required=True)
    ap.add_argument('action', choices=['getfile', 'sendfile', 'cmd', 'relaunch', 'bridge-ip'])
    ap.add_argument('args', nargs='*')
    a = ap.parse_args()
    s, f = connect(a.host)
    if a.action == 'getfile':
        reply = command(s, f, 'getfile name="%s"' % a.args[0])
        if not reply.startswith('203'):
            raise SystemExit(reply)
        size = struct.unpack('<I', f.read(4))[0]
        data = f.read(size)
        open(a.args[1], 'wb').write(data)
        print('got %d bytes' % len(data))
    elif a.action == 'sendfile':
        data = open(a.args[0], 'rb').read()
        reply = command(s, f, 'sendfile name="%s" length=0x%x' % (a.args[1], len(data)))
        if not reply.startswith('204'):
            raise SystemExit(reply)
        s.sendall(data)
        print(f.readline().decode('latin-1').rstrip())
    elif a.action == 'cmd':
        reply = command(s, f, ' '.join(a.args))
        print(reply)
        if reply.startswith('202'):
            print('\n'.join(multiline(f)))
    elif a.action == 'bridge-ip':
        # This PC's address as the console sees it: the one its socket uses.
        probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        probe.connect((a.host, 730))
        mine = probe.getsockname()[0]
        probe.close()
        path = r'Usb0:\Plugins\Omni360InputBridge.ini'
        reply = command(s, f, 'getfile name="%s"' % path)
        if not reply.startswith('203'):
            raise SystemExit(reply)
        size = struct.unpack('<I', f.read(4))[0]
        old = f.read(size).decode('latin-1')
        s.close()
        lines = [('ip=' + mine) if l.strip().lower().startswith('ip=') else l for l in old.splitlines()]
        new = ('\r\n'.join(lines) + '\r\n').encode('latin-1')
        s, f = connect(a.host)
        reply = command(s, f, 'sendfile name="%s" length=0x%x' % (path, len(new)))
        if not reply.startswith('204'):
            raise SystemExit(reply)
        s.sendall(new)
        print('bridge -> %s: %s' % (mine, f.readline().decode('latin-1').rstrip()))
    elif a.action == 'relaunch':
        print(command(s, f, 'magicboot title="%s\\Omni360.xex" directory="%s"' % (DEV, DEV)))
    s.close()


if __name__ == '__main__':
    sys.exit(main())
