# Installer: puts Voidix on this PC. Only the live system on the USB stick has it (this folder is not part of `make install`),
# where it opens by itself at the start. It is one of Voidix's own apps there: root and without a sandbox, because it erases and
# fills a disk through /usr/lib/voidix/install/vinstall. cpu = all: the driver build may use the whole processor. It must also be
# on /etc/voidix/background, or the compositor would freeze it, and the installation with it, while its window is minimised.
name     = Installer
command  = /usr/bin/vinstaller
icon     = vk:download
windows  = one
user     = root
titlebar = app
cpu      = all
