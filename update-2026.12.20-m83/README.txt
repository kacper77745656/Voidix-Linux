Build kit m83.
V-Media MP3 export and support for the separate local sound and effects package. Requires m81 or m82 and HTTPS access for LAME source on first build.
1. . /root/kit/boot-part.sh && boot_part
   cp ~/Downloads/build-kit-m83.tar /boot/tools/ ; sha256sum /boot/tools/build-kit-m83.tar
2. sh /root/kit/go.sh
3. reboot
If something misbehaves:  vx gen previous  then reboot  (goes back to before this kit).
