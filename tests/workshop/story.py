#!/usr/bin/python3 -I
"""What the stand-in for Claude Code (claude.py) says so that Workshop's window has something of everything to show. REPO: the answers to a few plain messages."""
import json, sys
repo = sys.argv[1]
w = lambda n, t, m, e, b: {"name": n, "task": t, "model": m, "edits": e, "repo": repo, "brief": b}
text = """# What I found
The reader is in good shape. **Two things** need work, and one is *urgent*:

1. `src/json/reader.c` reads past the end of a string that stops in the middle of `\\u12`.
2. The page cache keeps pages of closed tabs. That costs about **40 MB** after an hour of use.
   - It is the list in `cache.c`, not the pictures.
   - A limit of 32 pages is enough.

```c
static int hex4(const char *p, const char *end)
{
\tif (end - p < 4) return -1;      /* this check was missing */
\treturn value(p[0]) << 12 | value(p[1]) << 8 | value(p[2]) << 4 | value(p[3]);
}
```

| Part | Lines | Result |
|---|---|---|
| Reader | 321 | one bug, fixed |
| Cache | 1,204 | one bug, the fix is on the branch `cache` and waits for a look at how it behaves with many tabs |

> Nothing here touches the network code.

More in [the notes](https://example.org/notes)."""
plan = [w("parser", "Look for mistakes in the JSON and HTML readers", "opus", True, '@tool progress {"percent":65,"now":"trying broken pages on the HTML reader"}\n@say I read both readers. The JSON one has a mistake at the end of strings, the HTML one looks good so far.\n@use Read {"file_path":"/x/tokens.c"}\n@use Read {"file_path":"/x/tree.c"}\n@use Bash {"command":"make test"}\n@say The tests pass with the fix.\n@use Bash {"command":"make fuzz","description":"Trying broken pages"}\n@sleep 60'),
        w("cache", "Find out why memory grows with many tabs, and fix it", "opus", True, '@tool progress {"percent":20,"now":"measuring with 30 tabs"}\n@sleep 60'),
        w("docs", "Check that the notes match the code", "sonnet", False, '@tool progress {"percent":90,"now":"writing the report"}\n@tool done {"report":"Three places in the notes are out of date."}'),
        w("network", "Review how connections are opened and closed", "sonnet", False, '@tool ask_manager {"question":"Should I look at the proxy code too?"}'),
        w("styles", "Look at the style rules that are slow", "sonnet", False, "@sleep 60")]
answers = {
    "tell me everything*": "@slow\n@say " + "\n\n".join([text] * 6).replace("\n", "\\n"),      # (speed.sh: a long answer in small pieces)
    "Look over the JSON reader and tell me what is wrong with it": "@use Read {\"file_path\":\"/x/a.c\"}\n@use Read {\"file_path\":\"/x/b.c\"}\n@use Bash {\"command\":\"make\"}\n@say " + text.replace("\n", "\\n"),
    "I want to look over all of the Mistral code": "@use Bash {\"command\":\"git log\"}\n@say I looked at the code. It falls into five parts that do not depend on each other.\n@tool propose_team " + json.dumps({"job": "Review of Mistral", "summary": "Five workers read all of Mistral side by side. You get one list of what is wrong, the worst first, and the clear mistakes are fixed.", "workers": plan}),
    "What about the memory?": '@tool ask_user ' + json.dumps({"question": "The cache can keep **32 pages** or forget them after ten minutes. Which do you want?", "options": ["Keep 32 pages (Recommended)", "Forget them after ten minutes, even if there is a lot of free memory and the page is one you open every day", "Leave it as it is"]}),
    "Install it": '@permit Bash ' + json.dumps({"command": "cp build/mistral /usr/bin/mistral\nrm -r build", "description": "Put the new build in place"}),
    "go on": "@limit",
    "sign in": "@signedout",
    "go on then": "@say Reading everything\n@sleep 30",
    "install it": '@permit Bash ' + json.dumps({"command": "cp build/mistral /usr/bin/mistral\nrm -r build", "description": "Put the new build in place"}),
    "Stop for now": "@say I am stopping here.",
    "[Workshop] The user pressed Start*": "@say The team is at work. I tell you as soon as something is ready.",
    "[Workshop] Worker docs*": "@say **docs** is done: three places in the notes are out of date. I am correcting them after the others are merged.",
    "[Workshop] Worker network asks*": "@say The proxy code belongs to it too.",
    "[Workshop] You were interrupted*": "@use Bash {\"command\":\"make test\",\"description\":\"Running the tests\"}\n@sleep 60",
}
json.dump(answers, sys.stdout)
