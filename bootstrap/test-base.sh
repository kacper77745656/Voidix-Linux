#!/bin/sh
# Test the assembled base system inside a chroot (only Voidix files).
# Usage: bootstrap/test-base.sh [ROOT]
set -u
WORK=${WORK:-/home/claude/build}
R=${1:-$WORK/base-root}
pass=0 fail=0
for d in proc sys dev; do mount --bind /$d "$R/$d"; done
cp /root/.ccr/ca-bundle.crt "$R/tmp/proxy-ca.crt" 2>/dev/null
trap 'for d in proc sys dev; do umount -l "$R/$d"; done' EXIT
T() {
	out=$(chroot "$R" /usr/bin/env -i PATH=/usr/bin HOME=/tmp TERM=xterm LANG=en_GB.UTF-8 TZ=Europe/London \
		HTTPS_PROXY="${HTTPS_PROXY:-}" /bin/bash -c "$2" 2>&1)
	if [ $? -eq 0 ]; then pass=$((pass + 1)); printf 'PASS  %-46s %s\n' "$1" "$(echo "$out" | head -1 | cut -c1-70)"
	else fail=$((fail + 1)); printf 'FAIL  %-46s %s\n' "$1" "$(echo "$out" | tail -2 | tr '\n' ' ' | cut -c1-120)"; fi
}
T "bash runs" 'echo "bash $BASH_VERSION"'
T "/bin/sh is bash" 'sh -c "echo \$BASH_VERSION" | grep -q . && echo yes'
T "UK locale (en_GB.UTF-8)" 'locale -a | grep -qi en_GB.utf8 && date "+%A %d %B %Y, %H:%M %Z"'
T "UK number/date formats" 'LC_ALL=en_GB.UTF-8 printf "%'"'"'d\n" 1234567'
T "time zone Europe/London" 'TZ=Europe/London date -d "2026-07-01 12:00 UTC" +%Z | grep -q BST && echo "summer time: BST"'
T "coreutils (factor uses gmp)" 'factor 600851475143'
T "gawk MPFR build has no 0-bug" 'gawk "BEGIN{if(e[1]==\"\"){}; e[1]=e[1] \"W\"; print e[1]}" | grep -qx W && gawk --version | head -1'
T "grep, sed" 'echo Voidix | sed s/V/v/ | grep -x voidix'
T "tar + gzip + xz + zstd round trip" 'cd /tmp && echo data > f && tar czf a.tgz f && tar cJf a.txz f && zstd -q f -o f.zst && rm f && tar xzf a.tgz && zstd -dqc f.zst | cmp - f && echo ok'
T "bzip2 library via file (libmagic)" 'file /usr/bin/bash'
T "ext4: mkfs + fsck on an image" 'cd /tmp && truncate -s 64M e.img && mkfs.ext4 -q -F e.img && e2fsck -fn e.img >/dev/null && echo ext4 ok'
T "FAT32: mkfs.fat on an image" 'cd /tmp && truncate -s 64M f.img && mkfs.fat -F 32 f.img >/dev/null && fsck.fat -n f.img | tail -1'
T "util-linux: blkid, lsblk" 'blkid /tmp/e.img && lsblk -d -o NAME,SIZE | head -2 | tail -1'
T "procps: ps, free, top" 'ps -e | wc -l | grep -q . && free -h | head -2 | tail -1 && top -bn1 >/dev/null'
T "nano starts" 'nano --version | head -1'
T "curl: version (Mbed TLS)" 'curl --version | head -1'
T "curl: HTTPS works (via workspace proxy CA)" 'curl -fsS -o /dev/null -w "%{http_code} %{ssl_verify_result}\n" --cacert /tmp/proxy-ca.crt https://example.com'
T "vx inside Voidix: list + verify" 'vx list | wc -l && vx verify >/dev/null'
echo "$pass passed, $fail failed"
[ "$fail" = 0 ]
