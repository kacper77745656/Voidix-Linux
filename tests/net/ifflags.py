#!/usr/bin/env python3
# Set a network interface up or down (SIOCSIFFLAGS), for the tests (the workspace has no `ip`). Usage: ifflags.py IFNAME up|down
import fcntl, socket, struct, sys
SIOCGIFFLAGS, SIOCSIFFLAGS, IFF_UP = 0x8913, 0x8914, 0x1
name, how = sys.argv[1].encode(), sys.argv[2]
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
flags = struct.unpack('16sH', fcntl.ioctl(s, SIOCGIFFLAGS, struct.pack('16sH', name, 0))[:18])[1]
flags = flags | IFF_UP if how == 'up' else flags & ~IFF_UP
fcntl.ioctl(s, SIOCSIFFLAGS, struct.pack('16sH', name, flags))
