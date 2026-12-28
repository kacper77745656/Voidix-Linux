#!/bin/bash
# Workshop's team without a window and without the real Claude Code: a stand-in (claude.py) says and does what the steps tell it.
# Every check has a home, a repository and a job of its own; they run side by side. About 15 seconds.
#   usage: bash tests/workshop/team.sh [NAME...]      CF="-fsanitize=..." for a stricter build
S=$(cd "$(dirname "$0")" && pwd); V=$S/../../desktop/vapps
T=$(mktemp -d /tmp/workshop-test.XXXXXX); trap 'rm -rf "$T"' EXIT
cc -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -g ${CF:--O1} -I$V -I$V/../vkit -o $T/drive $S/drive.c $V/workshop_team.c $V/workshop_json.c $V/workshop_mcp.c || exit 1
mkdir $T/share; echo "You are the manager." > $T/share/manager.md; echo "You are a worker." > $T/share/worker.md
plan() {   # BRIEF BRIEF: what the manager is told so that it proposes the workers one (Opus, changes code) and two (Sonnet, looks)
	python3 -I - "$H/repo" "$(printf %b "$1")" "$(printf %b "$2")" <<-'P'
	import json, sys
	w = lambda n, t, m, e, b: {"name": n, "task": t, "model": m, "edits": e, "repo": sys.argv[1], "brief": b}
	print("@tool propose_team " + json.dumps({"job": "Two things", "summary": "Two workers", "workers": [w("one", "First thing", "opus", True, sys.argv[2]), w("two", "Second thing", "sonnet", False, sys.argv[3])]}))
	print("@say The plan is ready")
	P
}
log() { python3 -I - "$H/fake-sessions/log" "$@"; }
check() {   # NAME: runs the function t_NAME in a home of its own
	H=$T/$1; mkdir -p $H/repo; O=$H/out
	export HOME=$H WORKSHOP_HOME=$H/ws WORKSHOP_WORK=$H/work WORKSHOP_SHARE=$T/share WORKSHOP_CLAUDE=$S/claude.py GIT_CONFIG_GLOBAL=/dev/null GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@t.invalid GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@t.invalid
	git -C $H/repo init -q -b main; echo a > $H/repo/a; git -C $H/repo add a; git -C $H/repo commit -qm a
	if t_$1 > $O 2>&1; then echo "ok   $1"; else echo "FAIL $1"; sed 's/^/     /' $O | tail -${LINES_OUT:-25}; fi
}
d() { $T/drive "$@"; }
said() { grep -c "$1" $H/fake-sessions/log; }

t_talk() { d say:Hello "until:claude/0 I read: Hello" "until:manager waiting" "say:@slow
@say Some longer text in pieces
@use Read {\"file_path\":\"/x/y.c\"}
@use Read {\"file_path\":\"/x/z.c\"}
@sh true
@say The end" "until:> claude/0 The end" "until:tools/0 Read 2 files · ran 1 command" "until:manager waiting" "until:five 16 week 40" && [ $(said '"start"') = 1 ] && ! pgrep -f "$H/ws" ; }
t_keeps() { d "say:Remember this" "until:I read: Remember" "until:manager waiting" && d "until:user/0 Remember this" "until:job Remember this" "until:claude/0 I read: Remember this" "say:Again" "until:I read: Again" && grep -q '"resume": true' $H/fake-sessions/log && [ "$(stat -c %a $H/ws/jobs/*/chat.jsonl $H/ws/jobs/*/job.json $H/ws/jobs/*/tools-manager.json | sort -u)" = 600 ] ; }
t_plan_waits() { d "say:$(plan x y)" "until:plan/0 Two workers" "until:manager waiting" "until:waits 1" sleep:500 "not:one " && [ ! -e $H/work ] && [ $(said '"start"') = 1 ] ; }
t_plan_no() { d "say:$(plan x y)" "until:plan/0" "until:manager waiting" no-plan "until:plan/2" start sleep:300 "not:one queued" "not:one working" ; }
t_team() { d "say:$(plan '@tool progress {"percent":40,"now":"changing b"}\n@sleep 0.6\n@sh echo b > b; git add b; git commit -qm b\n@tool done {"report":"b is there"}' '@tool done {"report":"looked at a"}')" until:plan/0 "until:manager waiting" start "until:one working 40% busy changing b" "until:two done 100%" "until:one done 100%" \
	"until:note/0 one is done" "until:note/0 two is done" "until:manager waiting" "until:one done 100%  pid no" show &&
	git -C $H/repo log --oneline workshop/$(ls $H/work)/one | grep -q " b" && [ -z "$(git -C $H/work/*/two branch --show-current)" ] && log <<-'P'
	import json, sys
	l = [json.loads(x) for x in open(sys.argv[1])]
	s = [x for x in l if "start" in x]
	assert len(s) == 3, len(s)
	one = next(x for x in s if x["cwd"].endswith("/one")); two = next(x for x in s if x["cwd"].endswith("/two")); m = next(x for x in s if x not in (one, two))
	a = lambda x, o: x["args"][x["args"].index(o) + 1]
	assert a(m, "--model") == a(one, "--model") == "claude-opus-5-6" and a(two, "--model") == "claude-sonnet-5-6"
	assert "Edit" in a(one, "--tools") and "Edit" not in a(two, "--tools") and "Task" not in a(m, "--tools").replace("TaskStop", "")
	assert m["memory_off"] is None and one["memory_off"] == "1"
	assert "You are the manager" in a(m, "--append-system-prompt") and "Your name is one" in a(one, "--append-system-prompt")
	t = [x["tools"] for x in l if "tools" in x]
	assert "propose_team" in t[0] and all("propose_team" not in x and "done" in x for x in t[1:])
	assert any("report" in x.get("read", "") and "b is there" in x["read"] and "The user pressed Start" in x["read"] for x in l) or any("The user pressed Start" in x.get("read", "") for x in l)
	P
}
t_uncommitted() { d "say:$(plan '@sh echo b > b\n@tool done {"report":"early"}\n@sh git add b; git commit -qm b\n@tool done {"report":"now"}' '@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" start "until:one done 100%" "until:one> claude/0 now" "not:claude/0 early" && grep -q "Not yet: these changes are not committed" $H/fake-sessions/log ; }
t_asks() { d "say:$(plan '@tool ask_manager {"question":"Red or blue?"}' '@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" start "until:one waiting" "until:note/0 one asks: Red or blue?" "until:manager waiting" 'say:@tool message_worker {"name":"one","text":"Blue."}' "until:one> manager/0 Blue." "until:claude/0 I read: [Workshop] The manager says: Blue." sleep:300 ; }
t_nudge() { d "say:$(plan '@say I stop here' '@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" start "until:one problem" "until:trouble/0 one has a problem: it stopped without a report" && [ $(said 'neither done nor ask_manager') = 2 ] ; }
t_background() { d "say:$(plan '@background 1 @tool done {"report":"after the tests"}\n@say The tests run' '@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" start "until:one> claude/0 The tests run" "until:one done" "until:one> claude/0 after the tests" && [ $(said 'neither done') = 0 ] ; }
t_crash() { d "say:$(plan '@crash out of luck' '@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" start "until:one> note/0 It ended and was started again" 'until:one waiting' ; [ $(said '"cwd": ".*/one"') -ge 2 ] ; }
t_crash_twice() { d "say:$(plan '@say begun\n@sleep 20' '@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" start "until:one> claude/0 begun" kill:one "until:started again" "until:You were interrupted. Carry on" ; [ $(said 'You were interrupted') -ge 1 ] ; }
t_manager_crash() { d "say:@crash no luck" "until:trouble/0 no luck" "until:manager waiting cut\|x" ; d "until:user/0 @crash" "until:trouble/0 no luck" ; }
t_rubbish() { d "say:@rubbish
@say Still here" "until:claude/0 Still here" "until:manager waiting" ; }
t_limit() { d "say:@limit" "until:full 1" "until:cut 1" "until:busy 0" "until:note/0 Your Claude plan is used up" sleep:300 "until:cut 1" go "until:You were interrupted. Carry on" "until:full 0" "until:cut 0" ; }
t_signed_out() { d "say:@signedout" "until:cut 1" "until:busy 0" "not:run /login" sleep:300 && ( sleep 0.4; touch $H/fake-sessions/signed-in ) & sleep 0.2; wait; d "until:I read: [Workshop] You were interrupted" "until:cut 0" "not:trouble/0" && [ $(said '"start"') = 2 ] ; }
t_in_turn() { mkdir -p $H/ws; python3 -I -c 'import fcntl, os, sys, time; fcntl.flock(os.open(sys.argv[1], os.O_RDWR | os.O_CREAT), fcntl.LOCK_EX); time.sleep(3)' $H/ws/copies.lock & sleep 0.3; d "say:$(plan '@sleep 5' '@sleep 5')" until:plan/0 "until:manager waiting" start sleep:700 "until:one working -1% busy  pid no" sleep:2500 "until:one working -1% busy  pid yes" "until:two working -1% busy  pid yes"; local r=$?; wait; return $r ; }     # (copies of one repository are made one after the other)
t_error() { d "say:@error The server is tired" "until:trouble/0 The server is tired" "until:cut 1" go "until:I read: [Workshop] You were interrupted" ; }
t_ask_user() { d 'say:@tool ask_user {"question":"Tea or coffee?","options":["Tea","Coffee"]}' "until:ask/0 Tea or coffee?" "until:manager waiting" "until:waits 1" answer:1 "until:ask/2" "until:The user's answer to \"Tea or coffee?\": Coffee" "until:waits 0" ; }
t_ask_words() { d 'say:@tool ask_user {"question":"Tea or coffee?","options":["Tea","Coffee"]}' "until:ask/0" "until:manager waiting" "say:Neither" "until:ask/101" "until:I read: Neither" && d "until:ask/101" ; }
t_permit() { d 'say:@permit Bash {"command":"rm -r x","n":[1,"\u00e9"]}' "until:permit/0" "until:waits 1" yes "until:permit/1" 'until:The user said: allow {"command": "rm -r x", "n": [1, "\u00e9"]}' 'say:@permit Bash {"command":"y"}' "until:permit/0" no "until:permit/2" "until:The user said: deny" "until:manager waiting" ; }
t_permit_gone() { d 'say:@permit Bash {"command":"x"}' "until:permit/0" ; d "until:permit/100" "until:waits 0" ; }
t_permit_worker() { d "say:$(plan '@permit Bash {"command":"z"}\n@tool done {"report":"asked"}' '@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" start "until:manager> permit/0 one" yes "until:one done" ; }
t_interrupt() { d "say:@say Now
@sleep 9
@say Never" "until:claude/0 Now" stop "until:note/0 You stopped it" "until:manager waiting" "not:claude/0 Never" "say:Next" "until:I read: Next" && [ $(said '"start"') = 1 ] ; }
t_close_and_go_on() { d "say:$(plan '@tool progress {"percent":30,"now":"half"}\n@say begun\n@sleep 30' '@say begun\n@sleep 30')" until:plan/0 "until:manager waiting" start "until:one working 30% busy half" "until:one> claude/0 begun" "until:two> claude/0 begun" close && ! pgrep -f "$H/ws" &&
	d "until:one working" "until:one> claude/0 I read: [Workshop] You were interrupted. Carry on where you stopped." "until:two> claude/0 I read: [Workshop] You were interrupted" ; }
t_killed() {   # the app itself is killed in the middle: nobody is left behind, and it goes on
	d "say:$(plan '@say begun\n@sleep 30' '@say begun\n@sleep 30')" until:plan/0 "until:manager waiting" start "until:one> claude/0 begun" "until:two> claude/0 begun" "until:manager waiting" "to:one:Look at this too" sleep:20 die
	sleep 0.3; ! pgrep -f "$H/ws" && d "until:one> user/0 Look at this too" "until:one> claude/0 I read: [Workshop] The user says to you: Look at this too" "until:two> claude/0 I read: [Workshop] You were interrupted" sleep:300 && grep -q '"read".*Look at this too' $H/fake-sessions/log ; }
t_unread() { d "say:@sh sleep 1.5
@say x" "until:busy" sleep:400 "say:Do not lose this" sleep:100 close ; d "until:Do not lose this" "until:I read: [Workshop] You were interrupted" ; grep -q '"read".*Do not lose this' $H/fake-sessions/log ; }
t_stop_worker() { d "say:$(plan '@say begun\n@sleep 30' '@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" start "until:one> claude/0 begun" "until:manager waiting" 'say:@tool stop_worker {"name":"one"}' "until:one stopped -1%  pid no" "until:manager waiting" 'say:@tool message_worker {"name":"one","text":"Go on."}' "until:one> claude/0 I read: [Workshop] The manager says: Go on." ; }
t_stop_early() {   # while its copy of the code is still being made
	printf '#!/bin/sh\nsleep 1.8\n' > $H/repo/.git/hooks/post-checkout; chmod 755 $H/repo/.git/hooks/post-checkout
	d "say:$(plan '@say begun\n@sleep 30' '@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" 'say:@sleep 0.2
@tool stop_worker {"name":"one"}' start "until:one stopped" sleep:2200 "not:> claude/0 begun" "until:manager waiting" 'say:@tool message_worker {"name":"one","text":"Go on."}' "until:one> claude/0 begun" sleep:100 && grep -q '"read".*Go on.*begun\|"read".*begun.*Go on' $H/fake-sessions/log ; }
t_remove() { d "say:$(plan '@sh echo b > b; git add b; git commit -qm b\n@tool done {"report":"b"}' '@sh echo c > c\n@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" start "until:one done 100%  pid no" "until:two done 100%  pid no" "until:manager waiting" 'say:@tool remove_copy {"name":"one"}
@tool remove_copy {"name":"two"}
@sh git -C '$H'/repo merge -q --no-edit workshop/$(ls '$H'/work)/one
@tool remove_copy {"name":"one"}' "until:one removed" sleep:200 && grep -q "is not merged into what" $H/fake-sessions/log && grep -q "changes that are not committed" $H/fake-sessions/log && [ -e $H/work/*/two/c ] && [ -e $H/repo/b ] && [ ! -e $H/work/*/one ] && [ -z "$(git -C $H/repo branch --list '*one')" ] ; }
t_to_worker() { d "say:$(plan '@tool done {"report":"b"}' '@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" start "until:one done 100%  pid no" "until:two done" "until:manager waiting" "to:one:And another thing" "until:one> user/0 And another thing" "until:one> claude/0 I read: [Workshop] The user says to you: And another thing" "say:Well?" "until:For your information: the user wrote to worker one: And another thing" ; }
t_bad_plans() { d 'say:@tool propose_team {"job":"x","summary":"x","workers":[]}
@tool propose_team {"job":"x","summary":"x","workers":[{"name":"A b","task":"t","brief":"b","model":"opus","edits":false}]}
@tool propose_team {"job":"x","summary":"x","workers":[{"name":"a","task":"t","brief":"b","model":"opus","edits":true}]}
@tool propose_team {"job":"x","summary":"x","workers":[{"name":"a","task":"t","brief":"b","model":"opus","edits":true,"repo":"/nowhere"}]}
@tool propose_team {"job":"x","summary":"x","workers":[{"name":"a","task":"t","brief":"b","model":"opus","edits":false},{"name":"a","task":"t","brief":"b","model":"opus","edits":false}]}
@tool propose_team "x"
@tool no_such_tool {}
@say Over' "until:claude/0 Over" "until:manager waiting" "not:plan/" && [ $(said '"bad": true') = 7 ] ; }
t_no_repo() { d 'say:@tool propose_team {"job":"x","summary":"s","workers":[{"name":"web","task":"t","brief":"@sh pwd > where\n@tool done {\"report\":\"r\"}","model":"sonnet","edits":false}]}' "until:plan/0" "until:manager waiting" start "until:web done" && grep -q "/work/.*/web" $H/work/*/web/where ; }
t_five() { d "say:$(python3 -I -c 'import json, sys
w = [{"name": i, "task": "t", "model": "opus", "edits": True, "repo": sys.argv[1], "brief": "@sleep 0.3\n@sh echo %s > %s; git add .; git commit -qm %s\n@tool done {\"report\":\"%s\"}" % (i, i, i, i)} for i in "abcde"]
print("@tool propose_team " + json.dumps({"job": "x", "summary": "s", "workers": w}))' $H/repo)" "until:plan/0" "until:manager waiting" start "until:busy 5" "until:a done" "until:b done" "until:c done" "until:d done" "until:e done" "until:manager waiting" && [ $(git -C $H/repo branch --list 'workshop/*' | wc -l) = 5 ] ; }
t_jobs() { d "say:First job" "until:I read: First" "until:manager waiting" sleep:1100 new "until:job New job" "not:First job" "say:Second job" "until:I read: Second" "until:manager waiting" open:1 "until:job First job" "until:claude/0 I read: First job" "not:Second" && d "until:job Second job" ; }
t_twice() { d "say:x" "until:I read" sleep:1500 & sleep 0.6; $T/drive show; local r=$?; wait; [ $r = 2 ] ; }
t_no_conversation() { d "say:x" "until:I read: x" "until:manager waiting"; rm $H/fake-sessions/*-*; d "say:y" "until:trouble/0 No conversation found" go "until:I read: y" ; }
t_picture() { d "picture:See" "until:claude/0 I read: [picture 8]" "until:See" ; }
t_wrong_repo() { d "say:$(plan '@say x' '@say y')" until:plan/0 "until:manager waiting" "say:@sh mv $H/repo $H/gone" "until:tools/0 Ran 1" "until:manager waiting" start "until:one problem" "until:one has a problem: its copy of the code could not be made" ; }

# Commands, saving, deleting (2026-12-28).
t_command() { d "say:Hello" "until:I read: Hello" "until:manager waiting" "say:/compact keep the names" "until:user/0 /compact keep the names" "until:note/0 The conversation was shortened from 1k to 1k tokens" "until:manager waiting" "say:/context" "until:claude/0 ## Context Usage" "until:usage by category" "not:### Skills" "until:manager waiting" \
	"until:busy 0" "say:Next" "until:I read: Next" "until:manager waiting" "until:job Hello" && [ $(said '"read": "/compact keep the names"') = 1 ] && [ $(said '"start"') = 1 ] ; }
t_command_waits() { d "say:@say Now
@sleep 1
@say Then" "until:claude/0 Now" "say:/context" sleep:200 "not:Context Usage" "until:claude/0 Then" "until:claude/0 ## Context Usage" "until:manager waiting" "until:busy 0" ; }
t_command_news() {   # what the manager is to be told does not go along with a command: that would make it a plain message
	d "say:$(plan '@sleep 0.5\n@tool done {"report":"x1"}' '@sleep 0.5\n@tool done {"report":"x2"}')" until:plan/0 "until:manager waiting" start "say:/usage" "until:Current session: 11% used" "until:one done" "until:two done" "until:manager waiting" && [ $(said '"read": "/usage"') = 1 ] && [ $(said 'The user pressed Start') = 1 ] ; }
t_command_empty() { d "say:/compact" "until:note/0 Not enough messages to compact." "until:manager waiting" "say:Real work" "until:I read: Real work" "until:job Real work" ; }
t_command_stop() { COMPACT=9 d "say:Hello" "until:I read: Hello" "until:manager waiting" "say:/compact" sleep:300 "until:busy" stop "until:Compaction canceled." "until:note/0 You stopped it" "until:cut 0" "say:Next" "until:I read: Next" ; }
t_command_closed() { COMPACT=9 d "say:Hello" "until:I read: Hello" "until:manager waiting" "say:/compact" sleep:300 close ; d "until:/compact did not finish" "until:cut 0" sleep:400 "until:busy 0" && [ $(said '"start"') = 1 ] ; }
t_commands() { d commands "until:commands 7 compact* clear* context* usage* voidix-games* caveman-review code-review" "until:busy 0" "say:/voidix-games a small one" "until:I read: /voidix-games a small one" "until:manager waiting" "say:/home/x is a folder" "until:I read: /home/x is a folder" && [ $(said '"start"') = 1 ] ; }
t_clear() { d "say:Hello" "until:I read: Hello" "until:manager waiting" "say:/clear" "until:note/0 The conversation was cleared" "until:manager waiting" && d "say:Again" "until:I read: Again" "until:manager waiting" && [ $(said '"resume": false') = 2 ] &&
	d "say:Third" "until:I read: Third" && [ $(said '"resume": true') = 1 ] && [ $(python3 -I -c 'import json, sys; print(len(json.load(open(sys.argv[1]))["who"][0]["earlier"].split()))' $H/ws/jobs/*/job.json) = 2 ] ; }
t_pause() {   # after a long pause a long conversation goes on only when the user says so, a short one by itself
	d "say:@length 90000
@say begun
@sleep 30" "until:claude/0 begun" age:4000 close; d "until:long 90000" "until:cut 1" sleep:500 "until:busy 0" && [ $(said '"start"') = 1 ] && d go "until:I read: [Workshop] You were interrupted" "until:long 0" ; }
t_pause_short() { d "say:@length 9000
@say begun
@sleep 30" "until:claude/0 begun" age:4000 close; d "until:I read: [Workshop] You were interrupted" "until:long 0" ; }
t_no_pause() { d "say:@length 90000
@say begun
@sleep 30" "until:claude/0 begun" close; d "until:I read: [Workshop] You were interrupted" ; }
t_shorten() { d "say:$(plan '@length 90000\n@say begun\n@sleep 30' '@say begun\n@sleep 30')" until:plan/0 "until:manager waiting" start "until:one> claude/0 begun" "until:two> claude/0 begun" "until:manager waiting" age:4000 close; d "until:long 90000" "until:cut 2" sleep:300 "until:busy 0" shorten \
	"until:one> note/0 The conversation was shortened" "until:one> claude/0 I read: [Workshop] You were interrupted" "until:two> claude/0 I read: [Workshop] You were interrupted" "until:long 0" && [ $(said '"read": "/compact"') = 1 ] ; }
t_shorten_idle() { d "say:@length 90000
@say Over" "until:claude/0 Over" "until:manager waiting" "until:long 0" age:4000 "until:long 90000" shorten "until:note/0 The conversation was shortened from 90k to 1k tokens" "until:long 0" "until:busy 0" ; }
t_effort() { d "say:$(plan x y | sed 's/"name": "two"/"effort": "low", &/')" until:plan/0 "until:manager waiting" start "until:one problem" "until:two problem" && log <<-'P'
	import json, sys
	s = [x for x in map(json.loads, open(sys.argv[1])) if "start" in x]
	a = lambda x, o: x["args"][x["args"].index(o) + 1] if o in x["args"] else None
	who = {x["cwd"].rsplit("/", 1)[1]: x for x in s}
	assert a(who["one"], "--effort") == "high" and a(who["two"], "--effort") == "low", who
	assert "Skill" not in a(who["one"], "--tools") and all(a(x, "--autocompact") == "200000" for x in s)
	m = next(x for x in s if x not in (who["one"], who["two"]))
	assert "Skill" in a(m, "--tools") and a(m, "--effort") is None
	P
}
talks() { mkdir -p $H/.claude/projects/-x $H/.claude/file-history; for i in $(ls $H/fake-sessions | grep -) 11111111-2222-3333-4444-555555555555; do echo x > $H/.claude/projects/-x/$i.jsonl; mkdir -p $H/.claude/projects/-x/$i/a $H/.claude/file-history/$i; done; }
left() { ls $H/.claude/projects/-x $H/.claude/file-history | grep -c -- -; }
t_delete() {   # another job than the open one: with its conversations (also the one before /clear), and nothing else
	d "say:First job" "until:I read: First" "until:manager waiting" "say:/clear" "until:was cleared" "until:manager waiting" "say:More" "until:I read: More" "until:manager waiting" sleep:1100 new "until:job New job" "say:Second job" "until:I read: Second" "until:manager waiting" || return 1
	talks; local a=$(left); d "until:job Second job" delete:1 "until:job Second job" "until:claude/0 I read: Second job" && [ $(ls $H/ws/jobs | wc -l) = 1 ] && [ $a = 14 ] && [ $(left) = 8 ] && [ -e $H/.claude/projects/-x/11111111-2222-3333-4444-555555555555/a ] ; }
t_delete_open() { d "say:$(plan '@say begun\n@sleep 30' '@say begun\n@sleep 30')" until:plan/0 "until:manager waiting" start "until:one> claude/0 begun" "until:two> claude/0 begun" stays:0 delete:0 "until:job New job" "not:begun" "until:busy 0" sleep:200 && [ -z "$(ls $H/ws/jobs)" ] && grep -q "^stays 0" $O &&
	[ -z "$(ls $H/work)" ] && [ "$(git -C $H/repo worktree list | wc -l)" = 1 ] && [ -z "$(git -C $H/repo branch --list 'workshop/*')" ] && ! pgrep -f "$H/ws" ; }
t_delete_stays() {   # work that is nowhere else stays: a commit that is not merged, and a file that is not committed
	d "say:$(plan '@sh echo b > b; git add b; git commit -qm b\n@tool done {"report":"b"}' '@sh echo c > c\n@tool done {"report":"x"}')" until:plan/0 "until:manager waiting" start "until:one done 100%  pid no" "until:two done 100%  pid no" "until:manager waiting" "until:busy 0" stays:0 delete:0 "until:job New job" sleep:100 &&
	grep -q "^stays 2 $H/work/" $O && [ -z "$(ls $H/ws/jobs)" ] && [ -e $H/work/*/one/b ] && [ -e $H/work/*/two/c ] && [ -n "$(git -C $H/repo branch --list 'workshop/*/one')" ] ; }
t_delete_close() { d "say:$(plan '@say begun\n@sleep 30' '@say begun\n@sleep 30')" until:plan/0 "until:manager waiting" start "until:one> claude/0 begun" "until:two> claude/0 begun" delete:0 close && [ -z "$(ls $H/ws/jobs)" ] ; }

all=$(sed -n 's/^t_\([a-z_]*\)().*/\1/p' "$0")
for t in ${@:-$all}; do ( check $t ) > $T/$t.txt 2>&1 & done
wait
for t in ${@:-$all}; do grep -q "^ok" $T/$t.txt || cat $T/$t.txt; done; echo "$(cat $T/*.txt | grep -c '^ok') of $(echo ${@:-$all} | wc -w) checks passed"
! cat $T/*.txt | grep -q "^FAIL"
