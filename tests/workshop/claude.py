#!/usr/bin/python3 -I
"""A stand-in for Claude Code in Workshop's tests: it speaks the same lines (recorded from 2.1.358 on 2026-12-28) and uses the same
MCP helper, but does what the messages say. Lines that start with @ in a message are done one after the other:
  @say TEXT   @tool NAME JSON   @sh COMMAND   @sleep S   @permit NAME JSON   @background S TEXT   @crash [WORDS]   @rubbish   @limit
  @length N (how long the conversation is from now on)   @signedout   @error TEXT   @quiet (ends the turn)   @slow (writes the next @say in small pieces)
A message without them is answered with "I read: ...". Commands (/compact, /clear, /context, /usage, a skill) answer as the real one does."""
import json, os, queue, signal, subprocess, sys, threading, time, uuid

arg = sys.argv[1:]
def opt(name):
    return arg[arg.index(name) + 1] if name in arg else None
session = opt("--resume") or opt("--session-id")
here = os.path.dirname(os.path.realpath(__file__))
state = os.path.join(os.environ["HOME"], "fake-sessions")
os.makedirs(state, exist_ok=True)
file = os.path.join(state, session)
log = open(os.path.join(state, "log"), "a", buffering=1)
log.write(json.dumps({"start": session, "resume": "--resume" in arg, "cwd": os.getcwd(), "args": arg, "memory_off": os.environ.get("CLAUDE_CODE_DISABLE_AUTO_MEMORY")}) + "\n")
if "--resume" in arg and not os.path.exists(file):
    sys.exit("No conversation found with session ID: " + session)
past = json.load(open(file)) if os.path.exists(file) else []
lock = threading.Lock()
def out(o):
    o["session_id"] = session
    with lock:
        sys.stdout.write(json.dumps(o) + "\n"); sys.stdout.flush()

server = json.load(open(opt("--mcp-config")))["mcpServers"]["workshop"]
mcp = subprocess.Popen([server["command"]] + server["args"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
count = 0
def rpc(method, params):
    global count
    count += 1
    mcp.stdin.write(json.dumps({"jsonrpc": "2.0", "id": count, "method": method, "params": params}) + "\n")
    line = mcp.stdout.readline()
    if not line: sys.exit("the helper is gone")
    a = json.loads(line)
    assert a["id"] == count, a
    return a["result"]
assert rpc("initialize", {"protocolVersion": "2025-06-18"})["protocolVersion"] == "2025-06-18"
tools = [t["name"] for t in rpc("tools/list", {})["tools"]]
log.write(json.dumps({"tools": tools}) + "\n")

signed_in = os.path.exists(os.path.join(state, "signed-in"))
stop = threading.Event()
inbox = queue.Queue()
def reader():
    for l in sys.stdin:
        m = json.loads(l)
        if m["type"] == "control_request" and m["request"]["subtype"] == "initialize":
            c = lambda n, d, h="", **k: dict({"name": n, "description": d, "argumentHint": h}, **k)
            out({"type": "control_response", "response": {"subtype": "success", "request_id": m["request_id"], "response": {"commands": [
                c("voidix-games", "Make games for Voidix with Unity and Blender", source="user"), c("caveman:caveman-review", "(caveman) Short code review", aliases=["caveman-review"]),
                c("compact", "Free up context", "<optional instructions>"), c("clear", "Start a new session", "[name]", aliases=["reset", "new"]), c("context", "Show context"),
                c("code-review", "Review the current diff, or a PR", "[low|medium|high]", aliases=["review"], menuDescription="Review the current diff or a PR for bugs"),
                c("usage", "Show usage", aliases=["cost"]), c("agents", "(removed) Ask Claude"), c("__inner", "x")]}}})
        elif m["type"] == "control_request":
            stop.set()
            out({"type": "control_response", "response": {"subtype": "success", "request_id": m["request_id"], "response": {"still_queued": []}}})
        else: inbox.put(m)
    inbox.put(None)
threading.Thread(target=reader, daemon=True).start()
def on_int(*a):
    result("error_during_execution", True)
    os._exit(0)
signal.signal(signal.SIGINT, on_int)
signal.signal(signal.SIGTERM, lambda *a: os._exit(143))

def result(sub, bad, text=None):
    out({"type": "result", "subtype": sub, "is_error": bad, "result": text})
def read(m):
    global session, file, length
    text = "\n".join(b.get("text", "[picture %d]" % len(b.get("source", {}).get("data", ""))) for b in m["message"]["content"])
    past.append(text)
    json.dump(past, open(file, "w"))
    log.write(json.dumps({"in": session, "read": text}) + "\n")
    if text.split(" ")[0] in ("/compact", "/clear", "/context", "/usage"): return text      # (it does not say of these that it read them)
    m["isReplay"] = True
    out(m)
    return text
def event(e): out({"type": "stream_event", "event": e, "parent_tool_use_id": None})
def say(t, slow=False):
    event({"type": "content_block_start", "index": 0, "content_block": {"type": "text", "text": ""}})
    n = 6 if slow else 4000
    for i in range(0, len(t), n):
        event({"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": t[i:i + n]}})
        if slow: time.sleep(.03)
    out({"type": "assistant", "message": {"role": "assistant", "content": [{"type": "text", "text": t}]}, "parent_tool_use_id": None})
    event({"type": "content_block_stop", "index": 0})
def use(name, inp): out({"type": "assistant", "message": {"role": "assistant", "content": [{"type": "tool_use", "id": "toolu_1", "name": name, "input": inp}]}, "parent_tool_use_id": None})

def limits(status, five=.16, week=.4):
    out({"type": "rate_limit_event", "rate_limit_info": {"status": status, "resetsAt": int(time.time()) + int(os.environ.get("X", 2)), "unifiedWindows": {
        "five_hour": {"utilization": five, "resetsAt": int(time.time()) + 9000}, "seven_day": {"utilization": week, "resetsAt": int(time.time()) + 90000}}}})

length = 1000
def step(): event({"type": "message_start", "message": {"usage": {"input_tokens": 2, "cache_creation_input_tokens": 100, "cache_read_input_tokens": length - 102}}})
def command(text):
    global session, file, length, past
    name = text.split(" ")[0]
    init = lambda: out({"type": "system", "subtype": "init", "tools": tools})
    local = lambda t: out({"type": "assistant", "message": {"model": "<synthetic>", "role": "assistant", "content": [{"type": "text", "text": t}]}, "parent_tool_use_id": None})
    if name == "/compact":
        out({"type": "system", "subtype": "status", "status": "compacting"})
        if stop.wait(float(os.environ.get("COMPACT", .2))): stop.clear(); local("Compaction canceled."); result("error_during_execution", True); return True
        if not past[:-1]: result("success", False, "Not enough messages to compact."); return True
        out({"type": "system", "subtype": "status", "status": None, "compact_result": "success"})
        init()
        out({"type": "system", "subtype": "compact_boundary", "compact_metadata": {"trigger": "manual", "pre_tokens": length, "post_tokens": 1190}})
        length = 9000
        out({"type": "user", "message": {"role": "user", "content": "<local-command-stdout>Compacted </local-command-stdout>"}, "isReplay": True, "local_command_run": {"command": "compact", "args": ""}})
    elif name == "/clear":
        out({"type": "conversation_reset", "new_conversation_id": str(uuid.uuid4()), "trigger": "clear"})
        session = str(uuid.uuid4()); file = os.path.join(state, session); past = []; length = 1000
        init()
    else:
        init(); local("## Context Usage\n**Tokens:** 9.2k / 1m (1%)\n\n### Estimated usage by category\n| a | b |\n\n### Skills\n| many | more |" if name == "/context" else "Current session: 11% used")
    result("success", False, "")
    return True

def turn(text):
    global length
    if text.split(" ")[0] in ("/compact", "/clear", "/context", "/usage"): return command(text)
    try:                                                       # (window.sh: what is done after a plain message, or one that starts so)
        for k, v in json.load(open(os.path.join(os.environ["HOME"], "answers.json"))).items():
            if text == k or (k[-1] == "*" and text.startswith(k[:-1])): text = v
    except OSError: pass
    out({"type": "system", "subtype": "init", "tools": tools})
    step()
    limits("allowed")
    todo = [l[1:] for l in text.split("\n") if l.startswith("@")]
    slow = False
    if not todo: say("I read: " + text)
    for t in todo:
        try:
            while True:
                m = inbox.get_nowait()
                if m is None: return False
                read(m)
        except queue.Empty: pass
        if stop.is_set():
            stop.clear(); result("error_during_execution", True); return True
        what, _, rest = t.partition(" ")
        if what == "say": say(rest.replace("\\n", "\n"), slow)
        elif what == "slow": slow = True
        elif what == "length": length = int(rest); step()
        elif what == "sleep":
            if stop.wait(float(rest)): stop.clear(); result("error_during_execution", True); return True
        elif what == "tool":
            name, _, a = rest.partition(" ")
            use("mcp__workshop__" + name, json.loads(a or "{}"))
            r = rpc("tools/call", {"name": name, "arguments": json.loads(a or "{}")})
            log.write(json.dumps({"tool": name, "answer": r["content"][0]["text"], "bad": r["isError"]}) + "\n")
        elif what == "use":
            name, _, a = rest.partition(" "); use(name, json.loads(a))
        elif what == "sh": use("Bash", {"command": rest}); subprocess.run(rest, shell=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
        elif what == "permit":
            name, _, a = rest.partition(" ")
            r = json.loads(rpc("tools/call", {"name": "permission", "arguments": {"tool_name": name, "input": json.loads(a), "tool_use_id": "toolu_2"}})["content"][0]["text"])
            say("The user said: " + r["behavior"] + " " + json.dumps(r.get("updatedInput")))
        elif what == "background":
            s, _, words = rest.partition(" ")
            out({"type": "system", "subtype": "background_tasks_changed", "tasks": [{"task_id": "b1"}]})
            def later():
                time.sleep(float(s))
                out({"type": "system", "subtype": "background_tasks_changed", "tasks": []})
                inbox.put(words)
            threading.Thread(target=later, daemon=True).start()
        elif what == "crash": print(rest or "it broke", file=sys.stderr, flush=True); os._exit(3)
        elif what == "rubbish":
            with lock: sys.stdout.write("no JSON\n{\"type\":\n[[[[\n\xff\xfe{}\n{\"type\":\"assistant\",\"message\":7}\n{\"type\":\"result\"\n" + "[" * 3000 + "\n\"\\ud800\"\n"); sys.stdout.flush()
        elif what == "limit":
            limits("rejected", 1.0); say("You've hit your limit"); result("success", True, "You've hit your limit"); return True
        elif what == "signedout":                               # until the file "signed-in" is there; a process never notices it
            if signed_in: say("Signed in now"); continue
            out({"type": "assistant", "message": {"role": "assistant", "content": [{"type": "text", "text": "Not logged in \u00b7 Please run /login"}]}, "parent_tool_use_id": None, "error": "authentication_failed"})
            result("success", True, "Not logged in \u00b7 Please run /login"); return True
        elif what == "error": result("success", True, rest); return True
        elif what == "quiet": break
    result("success", False, "")
    return True

while True:
    m = inbox.get()
    if m is None: break
    if isinstance(m, str): t = "@say " + m if not m.startswith("@") else m.replace(" ; ", "\n")
    else: t = read(m)
    stop.clear()
    if turn(t) is False: break
mcp.stdin.close()
