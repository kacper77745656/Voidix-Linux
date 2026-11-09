#!/bin/sh
# Runs inside the dev root (see run-rec.sh). One test case per call: inner-rec.sh CASE
# The mixer reads a file (/work/va-/work/va-mic.raw, a counting pattern) instead of a microphone and writes its sound output to a file;
# vpower's microphone switch is the file /tmp/va/mic (1 = on). Every case starts a fresh vaudio with its own socket.
cd /work/va
export VAUDIO_SOCKET=/tmp/va/sock
rm -rf /tmp/va && mkdir -p /tmp/va/trusted.d
echo "testapp" > /tmp/va/trusted
echo "pkgapp" > /tmp/va/trusted.d/voidix-test
echo 1 > /tmp/va/mic
server() {      # server [extra vaudio options]
	./vaudio --listen /tmp/va/sock --sink /tmp/va/out.raw --playing /tmp/va/playing --recording /tmp/va/recording \
		--mic /tmp/va/mic --capture-source /work/va-mic.raw --trusted-dir /tmp/va/trusted.d --trusted-file /tmp/va/trusted \
		--idle-ms 1500 --linger-ms 300 "$@" > /tmp/va/server.log 2>&1 &
	SP=$!
	sleep 0.3
}
finish() {
	wait $SP
	echo "server exit $?" > /tmp/va/server.exit
}
rec() {         # rec N [options]: a recording app, output in /tmp/va/rN.raw, its words in rN.log, exit code in rN.exit
	n=$1; shift
	./rec -o /tmp/va/r$n.raw "$@" > /tmp/va/r$n.log 2>&1
	echo $? > /tmp/va/r$n.exit
}
case "$1" in
trusted)        # a trusted app records 1 s; the list names it while it records
	server --app testapp
	./rec -t 1.5 -o /tmp/va/r1.raw > /tmp/va/r1.log 2>&1 &
	C1=$!
	sleep 0.8
	cat /tmp/va/recording > /tmp/va/recording.during
	wait $C1; echo $? > /tmp/va/r1.exit
	sleep 0.4
	cat /tmp/va/recording > /tmp/va/recording.after
	finish ;;
package)        # an app named by a package's trust list
	server --app pkgapp; rec 1 -t 0.5; finish ;;
denied)         # an app that is not trusted
	server --app stranger; rec 1 -t 0.5; finish ;;
off)            # the microphone is off
	echo 0 > /tmp/va/mic
	server --app testapp; rec 1 -t 0.5; finish ;;
plain)          # a program that is not an app (no control group /apps/NAME)
	server
	./rec -t 1.5 -o /tmp/va/r1.raw > /tmp/va/r1.log 2>&1 &
	C1=$!
	sleep 0.8
	cat /tmp/va/recording > /tmp/va/recording.during
	wait $C1; echo $? > /tmp/va/r1.exit
	finish ;;
switchoff)      # the microphone is switched off while an app records
	server --app testapp
	./rec -t 4 -P -o /tmp/va/r1.raw > /tmp/va/r1.log 2>&1 &
	C1=$!
	sleep 1
	date +%s%N > /tmp/va/t_off
	echo 0 > /tmp/va/mic
	wait $C1; echo $? > /tmp/va/r1.exit
	date +%s%N > /tmp/va/t_end
	sleep 0.3
	cat /tmp/va/recording > /tmp/va/recording.after
	# and it can be used again after switching on: a new open works
	echo 1 > /tmp/va/mic
	rec 2 -t 0.5
	finish ;;
twice)          # two recordings one after the other: each starts at the start of the source (a fresh open of the microphone)
	server --app testapp; rec 1 -t 0.5; sleep 0.3; rec 2 -t 0.5; finish ;;
two)            # a second app joins half a second later; one microphone for both
	server --app testapp
	./rec -t 2 -o /tmp/va/r1.raw > /tmp/va/r1.log 2>&1 &
	C1=$!
	sleep 0.5
	rec 2 -t 1
	wait $C1; echo $? > /tmp/va/r1.exit
	finish ;;
overrun)        # an app that does not read in time gets an overrun, recovers and goes on
	server --app testapp; rec 1 -t 0.5 -n 1500; finish ;;
both)           # playing and recording at the same time
	server --app testapp
	./client -l 1000 -t 1 > /tmp/va/c1.log 2>&1 &
	C1=$!
	rec 1 -t 1
	wait $C1; echo $? > /tmp/va/c1.exit
	finish ;;
evil)           # badly behaved recording clients, then a good recording
	server --app testapp
	for m in 6 7 8; do ./evil /tmp/va/sock $m > /tmp/va/evil$m.log 2>&1; done
	rec 1 -t 0.5
	finish ;;
*) echo "no case $1"; exit 2 ;;
esac
