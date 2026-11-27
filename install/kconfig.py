"""Voidix's own reader of the kernel's Kconfig files (maintainer, 2026-11-27: "Write our own Kconfig reader", instead of
patching kconfiglib). It reads only what the installer needs to find the options a driver depends on: which options
exist, whether each has a prompt (can be set by a fragment), what each depends on (its own "depends on" lines, the
if/menu/choice blocks around it, the prompt's "if"), what selects it, and its defaults. It does not compute values:
install/parents.py takes those from the .config the kernel's own `make allnoconfig` writes, so the kernel's tools stay
the judge of what is on.

Expressions are tuples:
  ("sym", NAME)  ("const", TEXT)  ("and", A, B)  ("or", A, B)  ("not", A)  ("isn", A)   (A is n)
  ("cmp", OP, A, B)  (OP one of = != < <= > >=)   ("macro", TEXT)   (a $(...) the preprocessor would expand)
"depends on X if Y" (Linux 6.19 and newer) is read as X || (Y is n), as the kernel's scripts/kconfig/menu.c does.
"""
import os, re

KEYWORDS_END_ENTRY = {"config", "menuconfig", "choice", "endchoice", "comment", "menu", "endmenu", "if", "endif",
                      "source", "rsource", "osource", "orsource", "mainmenu"}
TYPES = {"bool", "tristate", "string", "hex", "int"}


class Node:
    """One definition of an option (an option can be defined in several places)."""
    def __init__(self, blocks):
        self.blocks = blocks          # the if/menu/choice frames around it
        self.depends = []             # its own "depends on" expressions
        self.prompt = False
        self.prompt_cond = None
        self.defaults = []            # (value expression, condition or None)
        self.where = ""

    def dep(self):
        """Everything this definition depends on, blocks and its own lines together."""
        parts = [f.dep for f in self.blocks if f.dep is not None] + self.depends
        return and_all(parts)


class Sym:
    def __init__(self, name):
        self.name = name
        self.type = None
        self.nodes = []
        self.selected_by = []         # (selector name, condition or None)

    def has_prompt(self):
        return any(n.prompt for n in self.nodes)


class Frame:
    """An if, menu or choice block: what everything inside it depends on."""
    def __init__(self, kind, dep=None):
        self.kind = kind
        self.dep = dep

    def add(self, expr):
        self.dep = expr if self.dep is None else ("and", self.dep, expr)


def and_all(parts):
    out = None
    for p in parts:
        out = p if out is None else ("and", out, p)
    return out


# ---- expressions ----

_TOKEN = re.compile(r'\s*(\|\||&&|!=|<=|>=|[()!=<>]|"(?:[^"\\]|\\.)*"|\'(?:[^\'\\]|\\.)*\'|[A-Za-z0-9_.+-]+)')


def tokenize(text):
    tokens, i = [], 0
    while i < len(text):
        if text[i].isspace():
            i += 1
            continue
        if text.startswith("$(", i):
            depth, j = 0, i
            while j < len(text):
                if text.startswith("$(", j):
                    depth += 1; j += 2; continue
                if text[j] == "(":
                    depth += 1
                elif text[j] == ")":
                    depth -= 1
                    if depth == 0:
                        break
                j += 1
            tokens.append(("macro", text[i:j + 1]))
            i = j + 1
            continue
        m = _TOKEN.match(text, i)
        if not m:
            raise ValueError("cannot read %r" % text[i:])
        tokens.append(("tok", m.group(1)))
        i = m.end()
    return tokens


class ExprParser:
    def __init__(self, text):
        self.t = tokenize(text)
        self.i = 0

    def peek(self):
        return self.t[self.i][1] if self.i < len(self.t) and self.t[self.i][0] == "tok" else None

    def take(self):
        tok = self.t[self.i]
        self.i += 1
        return tok

    def done(self):
        return self.i >= len(self.t)

    def expr(self):
        left = self.and_expr()
        while self.peek() == "||":
            self.take()
            left = ("or", left, self.and_expr())
        return left

    def and_expr(self):
        left = self.unary()
        while self.peek() == "&&":
            self.take()
            left = ("and", left, self.unary())
        return left

    def unary(self):
        if self.peek() == "!":
            self.take()
            return ("not", self.unary())
        if self.peek() == "(":
            self.take()
            e = self.expr()
            if self.peek() != ")":
                raise ValueError("missing )")
            self.take()
            return e
        left = self.atom()
        if self.peek() in ("=", "!=", "<", "<=", ">", ">="):
            op = self.take()[1]
            return ("cmp", op, left, self.atom())
        return left

    def atom(self):
        if self.done():
            raise ValueError("expression ends too soon")
        kind, text = self.take()
        if kind == "macro":
            return ("macro", text)
        if text[0] in "\"'":
            return ("const", text[1:-1])
        if text in ("y", "m", "n") or re.fullmatch(r"-?(0x[0-9a-fA-F]+|[0-9]+)", text):
            return ("const", text)
        if re.fullmatch(r"[A-Za-z0-9_]+", text):
            return ("sym", text)
        raise ValueError("unexpected %r" % text)


def parse_expr(text):
    p = ExprParser(text)
    e = p.expr()
    if not p.done():
        raise ValueError("extra words after the expression: %r" % text)
    return e


def split_if(text):
    """Split 'EXPR if COND' at the top-level word 'if' (not inside quotes, brackets or $(...))."""
    tokens = tokenize(text)
    depth = 0
    for k, (kind, tok) in enumerate(tokens):
        if kind != "tok":
            continue
        if tok == "(":
            depth += 1
        elif tok == ")":
            depth -= 1
        elif tok == "if" and depth == 0:
            return join_tokens(tokens[:k]), join_tokens(tokens[k + 1:])
    return text, None


def join_tokens(tokens):
    return " ".join(t for _, t in tokens)


# ---- files ----

def logical_lines(path):
    """The file's lines with backslash continuations joined: (line number, text)."""
    with open(path, encoding="utf-8", errors="replace") as f:
        raw = f.read().split("\n")
    out, k = [], 0
    while k < len(raw):
        start, line = k + 1, raw[k]
        while line.endswith("\\") and k + 1 < len(raw):
            k += 1
            line = line[:-1] + " " + raw[k].lstrip()
        out.append((start, line))
        k += 1
    return out


def indent_of(line):
    return len(line.expandtabs(8)) - len(line.expandtabs(8).lstrip())


def strip_comment(text):
    """Drop a # comment that is outside quotes."""
    q = None
    for k, c in enumerate(text):
        if q:
            if c == "\\":
                continue
            if c == q:
                q = None
        elif c in "\"'":
            q = c
        elif c == "#":
            return text[:k]
    return text


class Kconfig:
    def __init__(self, srctree, srcarch="x86", top="Kconfig"):
        self.srctree = srctree
        self.vars = {"SRCARCH": srcarch, "ARCH": srcarch}
        self.syms = {}
        self.stack = []
        self.files = 0
        self._read(os.path.join(srctree, top))
        if self.stack:
            raise ValueError("an if, menu or choice block is not closed")

    def sym(self, name):
        if name not in self.syms:
            self.syms[name] = Sym(name)
        return self.syms[name]

    def _path(self, text, here, relative):
        name = re.sub(r"\$\((\w+)\)", lambda m: self.vars.get(m.group(1), m.group(0)), text.strip().strip('"'))
        return os.path.join(os.path.dirname(here) if relative else self.srctree, name)

    def _read(self, path):
        self.files += 1
        lines = logical_lines(path)
        entry = None              # the Node, or a Frame (menu/choice header), or "skip" (comment/mainmenu)
        k = 0
        while k < len(lines):
            num, raw = lines[k]
            k += 1
            text = strip_comment(raw).strip()
            if not text:
                continue
            parts = text.split(None, 1)
            word, rest = parts[0], (parts[1].strip() if len(parts) > 1 else "")
            where = "%s:%d" % (os.path.relpath(path, self.srctree), num)
            try:
                if word in ("help", "---help---"):
                    # The help text runs until a line indented less than its first line (blank lines belong to it);
                    # the first line may be indented as much as "help" itself.
                    level = None
                    while k < len(lines):
                        _, h = lines[k]
                        if not h.strip():
                            k += 1
                            continue
                        if level is None:
                            level = indent_of(h)
                            if level == 0:
                                break                 # an empty help text (the kernel's lexer does the same)
                        if indent_of(h) < level:
                            break
                        k += 1
                    continue
                if word in ("config", "menuconfig"):
                    s = self.sym(rest)
                    entry = Node(list(self.stack))
                    entry.where = where
                    s.nodes.append(entry)
                    entry.sym = s
                    continue
                if word in ("source", "rsource", "osource", "orsource"):
                    p = self._path(rest, path, word.startswith(("r", "or")))
                    if os.path.exists(p):
                        self._read(p)
                    elif not word.startswith("o"):
                        raise ValueError("missing file %s" % p)
                    entry = None
                    continue
                if word == "if":
                    self.stack.append(Frame("if", parse_expr(rest)))
                    entry = None
                    continue
                if word in ("menu", "choice"):
                    f = Frame(word)
                    self.stack.append(f)
                    entry = f
                    continue
                if word in ("endif", "endmenu", "endchoice"):
                    want = {"endif": "if", "endmenu": "menu", "endchoice": "choice"}[word]
                    if not self.stack or self.stack[-1].kind != want:
                        raise ValueError("%s without its %s" % (word, want))
                    self.stack.pop()
                    entry = None
                    continue
                if word in ("comment", "mainmenu"):
                    entry = "skip"
                    continue
                if entry is None:
                    # Preprocessor lines (variable assignments, $(...) calls) outside an entry.
                    if re.match(r"^[A-Za-z0-9_-]+\s*(:=|\+=|=)", text) or text.startswith("$("):
                        continue
                    raise ValueError("unexpected line %r" % text)
                self._property(entry, word, rest)
            except ValueError as e:
                raise ValueError("%s: %s" % (where, e)) from None

    def _property(self, entry, word, rest):
        if word == "depends":
            if not rest.startswith("on"):
                raise ValueError("'depends' without 'on'")
            dep, cond = split_if(rest[2:].strip())
            e = parse_expr(dep)
            if cond is not None:
                e = ("or", e, ("isn", parse_expr(cond)))
            if isinstance(entry, Frame):
                entry.add(e)
            elif isinstance(entry, Node):
                entry.depends.append(e)
            return
        if word == "visible":
            if isinstance(entry, Frame) and rest.startswith("if"):
                entry.add(parse_expr(rest[2:].strip()))
            return
        if not isinstance(entry, Node):
            return                         # properties of choices, comments and the main menu: not needed
        s = entry.sym
        if word in TYPES or word in ("def_bool", "def_tristate"):
            s.type = {"def_bool": "bool", "def_tristate": "tristate"}.get(word, word)
            if rest:
                value, cond = split_if(rest)
                if word in TYPES:
                    entry.prompt = True
                    entry.prompt_cond = parse_expr(cond) if cond else None
                else:
                    entry.defaults.append((parse_expr(value), parse_expr(cond) if cond else None))
            return
        if word == "prompt":
            _, cond = split_if(rest)
            entry.prompt = True
            entry.prompt_cond = parse_expr(cond) if cond else None
            return
        if word == "default":
            value, cond = split_if(rest)
            entry.defaults.append((parse_expr(value), parse_expr(cond) if cond else None))
            return
        if word in ("select", "imply"):
            name, cond = split_if(rest)
            if word == "select":
                self.sym(name.strip()).selected_by.append((s.name, parse_expr(cond) if cond else None))
            return
        if word in ("range", "option", "modules", "transitional", "optional"):
            return
        raise ValueError("unknown property %r" % word)


# ---- values (from a .config) ----

def read_config(path):
    cfg = {}
    for line in open(path):
        m = re.match(r"^CONFIG_(\w+)=(.*)$", line.strip())
        if m:
            cfg[m.group(1)] = m.group(2).strip('"')
    return cfg


def tri(expr, cfg):
    """The value of an expression (0 = n, 1 = m, 2 = y) under a .config. A $(...) counts as y: the kernel's tools
    decide those, and a driver they turn off is reported by install/parents.py."""
    kind = expr[0]
    if kind == "sym":
        return {"y": 2, "m": 1}.get(cfg.get(expr[1], "n"), 0)
    if kind == "const":
        return {"y": 2, "m": 1}.get(expr[1], 0)
    if kind == "and":
        return min(tri(expr[1], cfg), tri(expr[2], cfg))
    if kind == "or":
        return max(tri(expr[1], cfg), tri(expr[2], cfg))
    if kind == "not":
        return 2 - tri(expr[1], cfg)
    if kind == "isn":
        return 2 if tri(expr[1], cfg) == 0 else 0
    if kind == "macro":
        return 2
    if kind == "cmp":
        a, b = text(expr[2], cfg), text(expr[3], cfg)
        op = expr[1]
        if op in ("=", "!="):
            return 2 if (a == b) == (op == "=") else 0
        try:
            x, y = int(a, 0), int(b, 0)
        except ValueError:
            x, y = a, b
        return 2 if {"<": x < y, "<=": x <= y, ">": x > y, ">=": x >= y}[op] else 0
    raise ValueError(kind)


def text(expr, cfg):
    if expr[0] == "sym":
        return cfg.get(expr[1], "n")
    if expr[0] == "const":
        return expr[1]
    return "y" if tri(expr, cfg) else "n"


def symbols_in(expr):
    if expr is None:
        return
    if expr[0] == "sym":
        yield expr[1]
    elif expr[0] in ("and", "or", "not", "isn", "cmp"):
        for part in expr[1:]:
            if isinstance(part, tuple):
                yield from symbols_in(part)


def show(expr):
    """An expression written the way Kconfig files write it (for messages)."""
    if expr is None:
        return "y"
    kind = expr[0]
    if kind in ("sym", "const", "macro"):
        return expr[1]
    if kind == "and":
        return "%s && %s" % (show(expr[1]), show(expr[2]))
    if kind == "or":
        return "(%s || %s)" % (show(expr[1]), show(expr[2]))
    if kind == "not":
        return "!" + show(expr[1])
    if kind == "isn":
        return "(%s is n)" % show(expr[1])
    return "%s%s%s" % (show(expr[2]), expr[1], show(expr[3]))
