Build kit m82.
V-Media dock, sound controls, inserts, automation, freeze, audio loops and stems for m81
1. . /root/kit/boot-part.sh && boot_part
   cp ~/Downloads/build-kit-m82.tar /boot/tools/ ; sha256sum /boot/tools/build-kit-m82.tar
2. sh /root/kit/go.sh
3. reboot
If something misbehaves:  vx gen previous  then reboot  (goes back to before this kit).
