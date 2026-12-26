#!/bin/sh
# Names a program (ELF file $1) that holds instructions x86-64-v3 processors may lack, with their counts. See make-stick.sh check.
f=$1
head -c4 "$f" 2>/dev/null | grep -q ELF || exit 0
objdump -d --no-show-raw-insn "$f" 2>/dev/null | awk -v f="$f" '
{ m=$2; if (m=="{vex}") m=$3 }
m ~ /^v?gf2p8|^vaes|^vpclmul|^sha(1|256)|^vsha512|^vsm[34]|^vpdp|^vpmadd52|^cmp[a-z]+xadd|^vbcstne|^vcvtne|^rdpid|^movdir|^ptwrite|^cldemote|^clwb|^u?mwait$|^umonitor|^tpause|^serialize|^adox|^adcx|^rdseed|^wbnoinvd|^enqcmd|^uiret|^senduipi|^prefetchw|^sha1/ {
  if (m ~ /^vaes/ && $0 !~ /ymm/) next
  if (m ~ /^vpclmul/ && $0 !~ /ymm/) next
  c[m]++ }
END { s=""; for (k in c) s=s" "k"="c[k]; if (s!="") print f s }'
