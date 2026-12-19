Build kit m69.
Spotify desktop preview for m68 with Chromium. This incremental kit excludes m65 through m68. Sign-in and playback still need verification.
1. . /root/kit/boot-part.sh && boot_part
   cp ~/Downloads/build-kit-m69.tar /boot/tools/ ; sha256sum /boot/tools/build-kit-m69.tar
2. sh /root/kit/go.sh
3. reboot
If something misbehaves:  vx gen previous  then reboot  (goes back to before this kit).
