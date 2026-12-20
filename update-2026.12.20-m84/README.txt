Build kit m84.
V-Media live Mustang Micro USB monitoring and recording with six guitar tones. Requires m81 through m83, including FFmpeg 8.1.2 release 4. First build downloads LAME. Personal sounds and offline effects remain separate.
1. . /root/kit/boot-part.sh && boot_part
   cp ~/Downloads/build-kit-m84.tar /boot/tools/ ; sha256sum /boot/tools/build-kit-m84.tar
2. sh /root/kit/go.sh
3. reboot
If something misbehaves:  vx gen previous  then reboot  (goes back to before this kit).
