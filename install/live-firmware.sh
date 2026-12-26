#!/bin/sh
# Installer part A: every firmware file an ordinary PC may ask for, for the stick. An installed Voidix keeps only the files its
# own devices loaded (install/scan.sh).
#   usage: sh install/live-firmware.sh LINUX-FIRMWARE-FOLDER SOF-BIN.tar.gz INTEL-MICROCODE.tar.gz REGDB-FOLDER OUT
set -eu
LF=$1 SOF=$2 UC=$3 REG=$4 OUT=$5
[ ! -e "$OUT" ] || { echo "$OUT is already there"; exit 1; }
mkdir -p "$OUT"
(cd "$LF" && sh ./copy-firmware.sh "$OUT") > "$OUT.log" 2>&1 || { tail -5 "$OUT.log"; exit 1; }
# Other kinds of machines: phones and boards, servers' network cards, TV cards.
cd "$OUT"
rm -rf qcom arm imx amlogic meson amphion nxp rockchip powervr ti-keystone cnm cavium liquidio netronome mellanox qed cxgb3 cxgb4 \
	dpaa2 bnx2x mrvl/prestera dvb* sms1xxx* cmmb* isdbt* tdmb* s5p-* v4l-* go7007 av7110 ueagle-atm vxge slicoss tehuti sxg \
	r8a779x* rcar* airoha aeonsemi inside-secure ixp4xx qlogic ql2* myri10ge* cbfw* ctfw* ct2fw* hfi1* keyspan* usbdux* moxa edgeport \
	f2255usb.bin tlg2300* as102* amdnpu aic
# Intel's sound processors: the signed files are the ones ordinary PCs accept, and the kernel looks for them one folder up.
T=$(mktemp -d "${TMPDIR:-/var/tmp}/sof.XXXXXX"); trap 'rm -rf "$T"' EXIT
tar -C "$T" --strip-components=1 -xzf "$SOF"
mkdir -p intel
for d in "$T"/sof*; do [ -d "$d" ] && cp -a "$d" intel/; done
find intel/sof* -path '*/intel-signed/*' -type f | while read -r f; do
	up=$(dirname "$(dirname "$f")")/$(basename "$f")
	[ -e "$up" ] || ln -s "intel-signed/$(basename "$f")" "$up"
done
# The kernel asks for a sound effect library by its module id.
find intel/sof-ipc4-lib -name 'drc.llext' -path '*intel-signed*' 2>/dev/null | while read -r f; do
	ln -sfn intel-signed/drc.llext "$(dirname "$(dirname "$f")")/B36EE4DA-006F-47F9-A06D-FECBE2D8B6CE.bin"
done
cp "$REG/regulatory.db" "$REG/regulatory.db.p7s" .
mkdir -p "$T/uc"; tar -C "$T/uc" --strip-components=1 -xzf "$UC"
cp -r "$T/uc/intel-ucode" .
echo "firmware: $(find . -type f | wc -l) files, $(find . -type l | wc -l) links, $(du -sm . | cut -f1) MB, broken links: $(find . -xtype l | wc -l)"
