#!/bin/bash
# Workshop used with the mouse and the keyboard on the hidden screen: what a click does is looked up in what the stand-in for Claude
# Code was told. Pictures are compared with whole ones all the while (VWIN_CHECK). About 15 seconds. After bd.sh plain vapps/vworkshop
# and bhh.sh plain.   usage: bash tests/workshop/clicks.sh
S=$(cd "$(dirname "$0")" && pwd); O=$(mktemp -d /tmp/workshop-clicks.XXXXXX); trap '[ -n "$FILES" ] || rm -rf "$O"' EXIT
export OUT=$O
w() { local n=$1; shift; KEEP=$O/$n bash $S/window.sh 2880x1800 "$@" > $O/$n.txt 2>&1; }
J="say:I want to look over all of the Mistral code"
TEAM=("$J" "until:plan/0" "until:manager waiting" start "until:docs done" "until:network waiting" "until:cache working 20%" "until:parser working 65%" sleep:300)
w start "1500 click 505 682
4500 quit" "$J" "until:plan/0" "until:manager waiting" &
w allow "1000 type install it
1050 key 28
2400 click 506 365
3200 quit" &
w deny "1000 type install it
1050 key 28
2400 click 618 365
3200 quit" &
w answer "1500 click 828 330
2300 quit" "say:What about the memory?" "until:ask/0" "until:manager waiting" &
w words "1500 type both of them
1600 key 28
2300 quit" "say:What about the memory?" "until:ask/0" "until:manager waiting" &
w newjob "1500 click 218 741
1900 type hello
1950 key 28
3000 quit" "say:Stop for now" "until:claude/0 I am" "until:manager waiting" sleep:1100 &
w close "2500 click 155 114
2900 click 840 510
9000 quit" "${TEAM[@]}" &
w keep "2500 chord 29 17
2900 click 703 510
3300 chord 29 17
3500 click 840 510
9000 quit" "${TEAM[@]}" &
w stop "1000 type go on then
1050 key 28
2200 key 1
2900 quit" &
w worker "2500 click 240 330
2800 type look at the tabs first
3400 key 28
4200 quit" "${TEAM[@]}" &
w picture "900 clippng $S/dot.png
1300 chord 29 47
1700 type what is this
1800 key 28
2900 quit" &
CLAUDE=$O/later/claude AFTER="sleep 0.6; mkdir -p $O/later; ln -s $S/claude.py $O/later/claude" w later "1000 type hello
1050 key 28
1200 click 1019 472
2300 click 900 700
2600 type hello
2650 key 28
3600 quit" &
w signin "1000 type sign in
1050 key 28
2600 click 1205 722
3800 quit" &
HELLO=("say:Hello" "until:I read: Hello" "until:manager waiting")
TWO=("${HELLO[@]}" sleep:1100 new "until:job New job" "say:Another job" "until:I read: Another" "until:manager waiting")
w command "1000 type /con
1400 key 28
2000 type /
2300 key 108
2400 key 108
2500 key 108
2600 key 28
3300 quit" "${HELLO[@]}" &
w menu "1000 type /
1600 click 500 621
2600 quit" "${HELLO[@]}" &
w unknown "1000 type /nosuch one
1300 key 28
1700 type s
1900 key 28
2200 key 28
2900 quit" "${HELLO[@]}" &
w path "1000 type /home/x is full
1300 key 28
2200 quit" "${HELLO[@]}" &
w forworker "1000 click 240 330
1400 type /compact
1700 key 28
2500 quit" "${TEAM[@]}" &
w draft "1500 click 240 330
1800 type tabs first
2300 click 240 170
2600 type hello
2900 click 240 330
3200 key 28
3600 click 240 170
3900 key 28
5000 quit" "${TEAM[@]}" &
w emptied "1000 type one line, and now so much more that the box needs at least three lines for all of it, because the caret has to go down from the first line to the second one and then further on
1600 chord 29 30
1600 key 14
1600 key 108
1600 key 108
1600 type ok
1900 key 28
2900 quit" &
w shorten "1500 click 1144 715
2600 quit" "say:@length 107000
@say Over" "until:claude/0 Over" "until:manager waiting" age:9000 "say:/context" "until:Usage" &
w delete "1000 click 218 781
1500 click 468 732
2200 click 840 498
3200 quit" "${TWO[@]}" &
w deleteopen "1000 click 218 781
1500 click 468 698
2200 click 840 498
4000 quit" "${TWO[@]}" &
w deletenot "1000 click 218 781
1500 click 468 698
2200 click 703 498
2600 key 1
3000 quit" "${TWO[@]}" &
AS=20099 AFTER='pgrep -f $T/app > $OUT/before; sleep 3; pgrep -f $T/app > $OUT/after' w locked "1500 click 455 315
4000 quit" &
wait
pass=0 fail=0
ok() {   # NAME: WHAT, CONDITION
	if eval "$2"; then pass=$((pass + 1)); else fail=$((fail + 1)); echo "FAIL $1"; local f=${1%%[: ]*}; head -c 600 $O/$f.txt; cut -c1-300 $O/$f/log | tail -4; fi; }
n() { cat $O/$1/${3:-log} 2>/dev/null | grep -c -- "$2"; }
ok "start: five workers begin, and only then" '[ $(n start "\"start\"") = 7 ] && [ $(n start "\"read\".*pressed Start") = 1 ]'      # (the manager twice: before the window and in it)
ok "allow" '[ $(n allow "\"behavior\": \"allow\"\|allow {" chat) = 1 ]'
ok "deny" '[ $(n deny "The user said: deny" chat) = 1 ]'
ok "answer: the second one" '[ $(n answer "Which do you want?.*: Forget them after") = 1 ]'
ok "words: an answer of one's own" '[ $(n words "\"read\": \"both of them\"") = 1 ]'
ok "newjob: another conversation" '[ $(n newjob "" jobs) = 2 ] && [ $(n newjob "\"read\": \"hello\"") = 1 ]'
ok "close: asks, pauses, and ends" '[ "$(cat $O/close/ended)" = 0 ] && [ $(n close "\"cut\":1\|\"cut\":true" job) -ge 1 ]'
ok "keep: Keep working keeps it open" '[ "$(cat $O/keep/ended)" = 0 ]'
ok "stop: Esc" '[ $(n stop "You stopped it" chat) = 1 ]'
ok "worker: is told, and the manager hears of it" '[ $(n worker "look at the tabs first" chat) = 1 ] && [ $(n worker "the user wrote to worker cache: look at the tabs first" job) = 1 ]'
ok "picture: goes along" '[ $(n picture "\"read\": \"\[picture [1-9]") = 1 ]'
ok "later: Claude Code comes while the window is open" '[ $(n later "\"read\": \"hello\"") = 1 ]'
ok "signin: Try again starts another one" '[ $(n signin "\"start\"") = 2 ] && [ $(n signin "You were interrupted") = 1 ]'
ok "command: letters and Enter, arrows and Enter" '[ $(n command "\"read\": \"/context\"") = 1 ] && [ $(n command "\"read\": \"/usage\"") = 1 ]'
ok "menu: a click on a row" '[ $(n menu "\"read\": \"/clear\"") = 1 ]'
ok "unknown: goes out only at the second Enter" '[ $(n unknown "\"read\": \"/nosuch ones\"") = 1 ] && [ $(n unknown "/nosuch") = 1 ]'
ok "path: is a message" '[ $(n path "\"read\": \"/home/x is full\"") = 1 ]'
ok "forworker: a worker gets no commands" '[ $(n forworker "says to you: /compact") = 0 ] && [ $(n forworker "/compact" chat) = 0 ] && [ $(n forworker "\"start\"") -ge 5 ]'
ok "draft: what is being written stays in its own chat" '[ $(n draft "\"in\":\"cache\",\"kind\":0,\"text\":\"tabs first\"" chat) = 1 ] && [ $(n draft "\"in\":\"\",\"kind\":0,\"text\":\"hello\"" chat) = 1 ]'
ok "emptied: keys right after the text was deleted" '[ "$(cat $O/emptied/ended)" = 0 ] && [ $(n emptied "\"read\": \"ok\"") = 1 ]'
ok "shorten: the button in the notice" '[ $(n shorten "\"read\": \"/compact\"") = 1 ]'
ok "delete: the other job goes" '[ $(n delete "" jobs) = 1 ] && [ $(n delete "Another job" chat) -ge 1 ]'
ok "deleteopen: the open one goes" '[ $(n deleteopen "" jobs) = 1 ] && [ $(n deleteopen "Another job" chat) = 0 ]'
ok "deletenot: Cancel" '[ $(n deletenot "" jobs) = 2 ]'
ok "locked: says so, and closes" '[ "$(cat $O/locked/ended)" = 0 ] && [ -s $O/before ] && [ ! -s $O/after ]'
ok "nobody is left running" '! grep -l "still running" $O/*.txt'
ok "no memory mistakes" '! grep -l "Sanitizer\|runtime error" $O/*.txt $O/*/app'
ok "every picture is right" '! grep -l WRONG $O/*.txt'
echo "$pass passed, $fail failed"
[ $fail = 0 ]
