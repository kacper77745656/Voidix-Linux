#!/usr/bin/env python3
"""(2026-11-13) Boot a Voidix boot file in QEMU with an encrypted test disk (make-unlock-disk.sh, same UUID as the boot
file), type the password, and check that vunlock unlocks it and starts /usr/bin/vinit (the stand-in powers the machine off).
Screens go to OUT/*.ppm. usage: unlock-test.py BOOTX64.EFI DISK.img OUT [PASSWORD]"""
import os, shutil, socket, subprocess, sys, time
EFI, LUKS, OUT = sys.argv[1], sys.argv[2], sys.argv[3]
PW = sys.argv[4] if len(sys.argv) > 4 else 'voidix'
os.makedirs(OUT, exist_ok=True)
esp = OUT + '/esp.img'
subprocess.run(['dd', 'if=/dev/zero', 'of=' + esp, 'bs=1M', 'count=64'], check=True, capture_output=True)
subprocess.run(['mformat', '-i', esp, '-F', '::'], check=True)
subprocess.run(['mmd', '-i', esp, '::/EFI', '::/EFI/BOOT'], check=True)
subprocess.run(['mcopy', '-i', esp, EFI, '::/EFI/BOOT/BOOTX64.EFI'], check=True)
disk = OUT + '/luks.img'
shutil.copy(LUKS, disk)
# NVME=1: DISK.img is a whole NVMe disk with its own boot partition (the SSD install): it is booted from directly.
NVME = os.environ.get('NVME') == '1'
shutil.copy('/usr/share/OVMF/OVMF_VARS_4M.fd', OUT + '/vars.fd')
mon = '/tmp/claude-0/bd-%d.sock' % os.getpid()
q = subprocess.Popen(['qemu-system-x86_64', '-machine', 'q35', '-cpu', os.environ.get('QCPU', 'max'), '-smp', '4', '-m', '4096',
                      '-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd',
                      '-drive', 'if=pflash,format=raw,file=' + OUT + '/vars.fd',
                      '-device', 'qemu-xhci,id=xhci',
                      ] + (['-drive', 'if=none,id=sys,format=raw,file=' + disk, '-device', 'nvme,serial=voidixtest,drive=sys,bootindex=1'] if NVME else
                      ['-drive', 'if=none,id=esp,format=raw,file=' + esp, '-device', 'usb-storage,bus=xhci.0,drive=esp,bootindex=1',
                      '-drive', 'if=none,id=sys,format=raw,file=' + disk, '-device', 'usb-storage,bus=xhci.0,drive=sys']) + [
                      '-device', 'usb-kbd,bus=xhci.0',
                      '-vga', 'std', '-display', 'none', '-monitor', 'unix:' + mon + ',server,nowait', '-no-reboot'],
                     stdout=open(OUT + '/qemu.log', 'w'), stderr=subprocess.STDOUT)
for _ in range(100):
    try:
        s = socket.socket(socket.AF_UNIX); s.connect(mon); break
    except OSError:
        time.sleep(0.1)
def cmd(c):
    s.sendall((c + '\n').encode()); time.sleep(0.3)
    try:
        s.settimeout(0.5); return s.recv(65536).decode(errors='replace')
    except OSError:
        return ''
def shot(name):
    cmd('screendump ' + OUT + '/' + name + '.ppm')
t0 = time.time()
time.sleep(int(os.environ.get('BOOTWAIT', '90'))); shot('1-before')
for ch in PW: cmd('sendkey ' + ch)
time.sleep(1); shot('2-typed')
cmd('sendkey ret')
t1 = time.time()
ended = False
for k in range(int(os.environ.get('WAIT', '240'))):
    if q.poll() is not None: ended = True; break
    if k in (5, 30, 90): shot('3-after-%ds' % k)
    time.sleep(1)
print('after Enter: ' + ('the machine powered off after %d s (vinit stand-in reached)' % (time.time() - t1) if ended else 'still running %d s later' % (time.time() - t1)), flush=True)
if not ended:
    shot('4-end'); cmd('quit'); q.wait(timeout=20)
sys.exit(0 if ended else 1)
