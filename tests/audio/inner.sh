#!/bin/sh
# Runs inside the dev root (see run.sh). One test case per call: inner.sh CASE
# The mixer writes its output to /tmp/va/out.raw instead of a sound card (at real-time speed); the results are looked at
# by run.sh afterwards. Every case starts a fresh vaudio with its own socket.
cd /work/va
export VAUDIO_SOCKET=/tmp/va/sock
rm -rf /tmp/va && mkdir -p /tmp/va
server() {      # server [extra vaudio options]
	./vaudio --listen /tmp/va/sock --sink /tmp/va/out.raw --playing /tmp/va/playing --idle-ms 1500 --linger-ms 300 "$@" > /tmp/va/server.log 2>&1 &
	SP=$!
	sleep 0.3
}
finish() {
	wait $SP
	echo "server exit $?" > /tmp/va/server.exit
}
case "$1" in
single)         # one app, 1 s
	server; ./client -l 1000 -t 1 -D > /tmp/va/c1.log 2>&1; echo $? > /tmp/va/c1.exit; finish ;;
two)            # a second app joins half a second later and stops first
	server
	./client -l 1000 -t 2 > /tmp/va/c1.log 2>&1 &
	C1=$!
	./client -l 2000 -t 1 -d 0.5 > /tmp/va/c2.log 2>&1
	wait $C1; finish ;;
clip)           # two loud apps: the sum is clipped, not wrapped
	server
	./client -l 30000 -t 1 > /tmp/va/c1.log 2>&1 &
	C1=$!
	./client -l 30000 -t 1 > /tmp/va/c2.log 2>&1
	wait $C1; finish ;;
convert)        # mono, 44100 per second: converted by the plug-in
	server; ./client -r 44100 -c 1 -l 5000 -t 1 > /tmp/va/c1.log 2>&1; echo $? > /tmp/va/c1.exit; finish ;;
xrun)           # an app starts its stream and never writes
	server; ./client -S > /tmp/va/c1.log 2>&1; echo $? > /tmp/va/c1.exit; finish ;;
gap)            # two sounds with a pause longer than the linger time between them: the speakers are released and opened again
	server
	./client -l 1000 -t 0.5 > /tmp/va/c1.log 2>&1
	sleep 0.8
	./client -l 2000 -t 0.5 > /tmp/va/c2.log 2>&1
	finish ;;
killed)         # an app that is killed while playing
	server
	./client -l 1000 -t 3 > /tmp/va/c1.log 2>&1 &
	C1=$!
	sleep 0.5
	kill -9 $C1
	wait $C1 2>/dev/null
	sleep 0.3
	./client -l 2000 -t 0.5 > /tmp/va/c2.log 2>&1; echo $? > /tmp/va/c2.exit
	finish ;;
evil)           # badly behaved apps, then a good one
	server
	for m in 1 2 3 4; do ./evil /tmp/va/sock $m > /tmp/va/evil$m.log 2>&1; done
	./evil /tmp/va/sock 5 > /tmp/va/evil5.log 2>&1
	./client -l 1000 -t 0.5 > /tmp/va/c1.log 2>&1; echo $? > /tmp/va/c1.exit
	finish ;;
many)           # 33 apps at once: 32 fit
	server
	i=0
	while [ $i -lt 33 ]; do ./client -l 10 -t 2 > /tmp/va/m$i.log 2>&1 & i=$((i+1)); sleep 0.02; done
	wait $(jobs -p | grep -v "^$SP$") 2>/dev/null
	finish ;;
name)           # the list of playing apps
	server --app testapp
	./client -l 1000 -t 1.5 > /tmp/va/c1.log 2>&1 &
	C1=$!
	sleep 0.7
	cat /tmp/va/playing > /tmp/va/playing.during
	wait $C1
	sleep 0.5
	cat /tmp/va/playing > /tmp/va/playing.after
	finish ;;
*) echo "no case $1"; exit 2 ;;
esac
