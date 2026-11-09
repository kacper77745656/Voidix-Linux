#!/bin/sh
# vapp: `user = root` (only for the packages' own apps) and the file argument (`vapp ID FILE`). No compositor needed.
# Needs /work/vapp in the test root (the vapp just built). Uses a temporary apps folder and trusted list, removed at the end.
V=/home/claude/build/vroot
mkdir -p $V/work/apps6 $V/usr/share/voidix/trusted.d $V/etc/voidix
cat > $V/work/probe6.sh <<'P'
#!/bin/sh
echo "uid=$(id -u) gid=$(id -g) home=$HOME user=$USER umask=$(umask) args=$#:$*" > /tmp/probe6-$(basename "$0" .sh)-$$.txt
P
chmod 755 $V/work/probe6.sh
printf 'name = Rootie\ncommand = /work/probe6.sh\nuser = root\n' > $V/work/apps6/rootie.app
printf 'name = Plain\ncommand = /work/probe6.sh\n' > $V/work/apps6/plainie.app
printf 'name = Sneaky\ncommand = /work/probe6.sh\nuser = root\n' > $V/work/apps6/sneaky.app
echo "rootie plainie" > $V/usr/share/voidix/trusted.d/zz-test6        # the packages' list
echo "sneaky" > $V/etc/voidix/trusted                                  # the user's own list (must not give root)
rm -f $V/tmp/probe6-*.txt
unshare -m sh -c "
mount --make-rprivate /
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
mkdir -p $V/sys/fs/cgroup/vxtest/apps
for a in rootie plainie sneaky; do
  chroot $V /usr/bin/env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=/root VAPP_APPS=/work/apps6 VAPP_STATE=/work/state6 /work/vapp \$a '/home/app/Downloads/a file.txt' 2>&1 | sed \"s/^/\$a: vapp says: /\"
done
chroot $V /usr/bin/env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=/root VAPP_APPS=/work/apps6 VAPP_STATE=/work/state6 /work/vapp rootie relative/path 2>&1 | sed 's/^/relative path: /'
chroot $V /usr/bin/env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=/root VAPP_APPS=/work/apps6 VAPP_STATE=/work/state6 /work/vapp rootie 2>&1 | sed 's/^/no file: /'
sleep 1
for f in $V/tmp/probe6-*.txt; do echo \"\$f: \$(cat \$f)\"; done
echo $V/sys/fs/cgroup/vxtest/apps/*/cgroup.procs > /dev/null
for g in rootie plainie sneaky; do echo 1 > $V/sys/fs/cgroup/vxtest/apps/\$g/cgroup.kill 2>/dev/null; done
sleep 0.5
"
rm -rf $V/usr/share/voidix/trusted.d/zz-test6 $V/etc/voidix/trusted $V/work/apps6 $V/work/state6 $V/work/probe6.sh
