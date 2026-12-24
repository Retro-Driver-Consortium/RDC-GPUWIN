#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""KMAKE.PY - the source files a Linux Kbuild Makefile builds into a module,
for the drivers whose Makefiles are too involved to read by hand (amdgpu:
its own Makefile includes the power, display and RAS ones, which build
their lists with variables and $(addprefix ...)).

A small make evaluator: variables (=, :=, ?=, +=), $(VAR) and ${VAR},
$(addprefix), $(addsuffix), $(patsubst), $(subst), $(strip), $(filter),
$(filter-out), $(wildcard) (empty), $(sort), $(foreach), $(if),
ifdef/ifndef/ifeq/ifneq/else/endif with the CONFIG_ options given, and
include. Rules and recipes are skipped.

Usage: KMAKE.PY <linux-tree> <makefile> <module> [CONFIG_X=y ...] [VAR=value ...]
prints the .c files of <module>-y (and obj-y) relative to the tree, one a
line, and CFLAGS_<file> lines as "#cflags <file> <flags>".
"""
import os
import re
import sys


DIRECTIVES = ('ifeq', 'ifneq', 'ifdef', 'ifndef', 'else', 'endif', 'include', '-include', 'sinclude',
              'export', 'define', 'endef')


class Make:
    def __init__(self, tree, defs):
        self.tree = tree
        self.vars = dict(defs)

    # ---- expansion -------------------------------------------------------
    def expand(self, s):
        out = []
        i = 0
        while i < len(s):
            c = s[i]
            if c == '$' and i + 1 < len(s):
                n = s[i + 1]
                if n in '({':
                    close = ')' if n == '(' else '}'
                    depth, j = 1, i + 2
                    while j < len(s) and depth:
                        if s[j] in '({':
                            depth += 1
                        elif s[j] in ')}':
                            depth -= 1
                        j += 1
                    out.append(self.call(s[i + 2:j - 1]))
                    i = j
                    continue
                if n == '$':
                    out.append('$')
                    i += 2
                    continue
                out.append(self.vars.get(n, ''))
                i += 2
                continue
            out.append(c)
            i += 1
        return ''.join(out)

    def split_args(self, s):
        args, depth, cur = [], 0, []
        for c in s:
            if c in '({':
                depth += 1
            elif c in ')}':
                depth -= 1
            if c == ',' and depth == 0:
                args.append(''.join(cur))
                cur = []
            else:
                cur.append(c)
        args.append(''.join(cur))
        return args

    def call(self, body):
        m = re.match(r'([a-z-]+)\s+(.*)$', body, re.S)
        if m and m.group(1) in ('addprefix', 'addsuffix', 'patsubst', 'subst', 'strip', 'filter',
                                'filter-out', 'wildcard', 'sort', 'foreach', 'if', 'notdir', 'dir',
                                'shell', 'error', 'warning', 'info', 'abspath', 'realpath', 'word'):
            fn, rest = m.group(1), m.group(2)
            a = self.split_args(rest)
            if fn == 'foreach':
                var, words, text = a[0].strip(), self.expand(a[1]).split(), ','.join(a[2:])
                res = []
                old = self.vars.get(var)
                for w in words:
                    self.vars[var] = w
                    res.append(self.expand(text))
                if old is None:
                    self.vars.pop(var, None)
                else:
                    self.vars[var] = old
                return ' '.join(res)
            if fn == 'if':
                cond = self.expand(a[0]).strip()
                if cond:
                    return self.expand(a[1]) if len(a) > 1 else ''
                return self.expand(a[2]) if len(a) > 2 else ''
            a = [self.expand(x) for x in a]
            if fn == 'addprefix':
                return ' '.join(a[0].strip() + w for w in a[1].split())
            if fn == 'addsuffix':
                return ' '.join(w + a[0].strip() for w in a[1].split())
            if fn == 'patsubst':
                pat, rep = a[0].strip(), a[1].strip()
                return ' '.join(self.patsubst(pat, rep, w) for w in a[2].split())
            if fn == 'subst':
                return a[2].replace(a[0], a[1])
            if fn == 'strip':
                return ' '.join(a[0].split())
            if fn == 'filter':
                pats = a[0].split()
                return ' '.join(w for w in a[1].split() if any(self.match(p, w) for p in pats))
            if fn == 'filter-out':
                pats = a[0].split()
                return ' '.join(w for w in a[1].split() if not any(self.match(p, w) for p in pats))
            if fn == 'sort':
                return ' '.join(sorted(set(a[0].split())))
            if fn == 'notdir':
                return ' '.join(os.path.basename(w) for w in a[0].split())
            if fn == 'dir':
                return ' '.join(os.path.dirname(w) + '/' for w in a[0].split())
            if fn == 'word':
                ws = a[1].split()
                k = int(a[0])
                return ws[k - 1] if 0 < k <= len(ws) else ''
            if fn in ('abspath', 'realpath'):
                return a[0]
            return ''                           # wildcard, shell, messages
        name = self.expand(body).strip()
        if ':' in name and '=' in name:         # $(VAR:a=b)
            var, sub = name.split(':', 1)
            frm, to = sub.split('=', 1)
            return ' '.join(w[:-len(frm)] + to if frm and w.endswith(frm) else w
                            for w in self.vars.get(var, '').split())
        return self.vars.get(name, '')

    @staticmethod
    def match(p, w):
        if '%' not in p:
            return p == w
        a, b = p.split('%', 1)
        return w.startswith(a) and w.endswith(b) and len(w) >= len(a) + len(b)

    @staticmethod
    def patsubst(p, r, w):
        if '%' not in p:
            return r if w == p else w
        a, b = p.split('%', 1)
        if w.startswith(a) and w.endswith(b) and len(w) >= len(a) + len(b):
            stem = w[len(a):len(w) - len(b)]
            return r.replace('%', stem, 1)
        return w

    # ---- reading ---------------------------------------------------------
    # a 'target: deps' line starts a rule whose tab lines are its recipe
    def lines(self, path):
        text = open(path, encoding='utf-8', errors='replace').read()
        text = text.replace('\\\n', ' ')
        in_rule = False
        for line in text.split('\n'):
            if line.startswith('\t') and in_rule:
                continue                        # a recipe (a tab line elsewhere is make syntax)
            line = re.sub(r'(?<!\\)#.*', '', line).rstrip()
            if not line.strip():
                continue
            st = line.strip()
            if not line.startswith('\t'):
                in_rule = bool(re.match(r'^[^=:]*:(?![:=])', st)) and st.split(None, 1)[0] not in DIRECTIVES
            yield st

    def cond(self, line):
        kw, rest = line.split(None, 1) if ' ' in line else (line, '')
        if kw in ('ifdef', 'ifndef'):
            v = self.vars.get(self.expand(rest).strip(), '')
            return bool(v) if kw == 'ifdef' else not v
        rest = rest.strip()
        if rest.startswith('('):
            a = self.split_args(rest[1:-1])
            x, y = self.expand(a[0]).strip(), self.expand(','.join(a[1:])).strip()
        else:
            parts = re.findall(r'"([^"]*)"|\'([^\']*)\'', rest)
            x, y = [self.expand(p[0] or p[1]).strip() for p in parts[:2]]
        return (x == y) if kw == 'ifeq' else (x != y)

    def run(self, path):
        stack = []                              # (active, taken)
        for line in self.lines(path):
            kw = line.split(None, 1)[0]
            if kw in ('ifdef', 'ifndef', 'ifeq', 'ifneq'):
                parent = all(a for a, _ in stack)
                ok = parent and self.cond(line)
                stack.append((ok, ok))
                continue
            if kw == 'else':
                active, taken = stack.pop()
                parent = all(a for a, _ in stack)
                rest = line[4:].strip()
                if rest and rest.split(None, 1)[0] in ('ifdef', 'ifndef', 'ifeq', 'ifneq'):
                    ok = parent and not taken and self.cond(rest)
                    stack.append((ok, taken or ok))
                else:
                    stack.append((parent and not taken, True))
                continue
            if kw == 'endif':
                stack.pop()
                continue
            if not all(a for a, _ in stack):
                continue
            if kw in ('include', '-include', 'sinclude'):
                for inc in self.expand(line.split(None, 1)[1]).split():
                    p = inc if os.path.isabs(inc) else os.path.join(self.tree, inc)
                    if os.path.exists(p):
                        self.run(p)
                    elif kw == 'include':
                        sys.stderr.write("KMAKE: %s not found\n" % inc)
                continue
            m = re.match(r'([^\s:+?=]+(?:\s*[^\s:+?=]+)*)\s*(:=|::=|\+=|\?=|=)\s*(.*)$', line)
            if m and not line.startswith('export '):
                var, op, val = self.expand(m.group(1)).strip(), m.group(2), m.group(3)
                if op in (':=', '::='):
                    self.vars[var] = self.expand(val)
                elif op == '+=':
                    self.vars[var] = (self.vars.get(var, '') + ' ' + self.expand(val)).strip()
                elif op == '?=':
                    if var not in self.vars:
                        self.vars[var] = self.expand(val)
                else:
                    self.vars[var] = self.expand(val)   # (recursive: expanded now)
            # rules (target: deps) are skipped


def main():
    tree, mk, mod = sys.argv[1], sys.argv[2], sys.argv[3]
    defs = {}
    for a in sys.argv[4:]:
        k, v = a.split('=', 1)
        defs[k] = v
    m = Make(tree, defs)
    m.run(os.path.join(tree, mk))
    base = os.path.dirname(mk)
    seen = set()
    for o in (m.vars.get(mod + '-y', '') + ' ' + m.vars.get(mod + '-objs', '')).split():
        if not o.endswith('.o'):
            continue
        c = os.path.normpath(os.path.join(base, o[:-2] + '.c'))
        if c in seen:
            continue
        seen.add(c)
        if os.path.exists(os.path.join(tree, c)):
            print(c)
        else:
            sys.stderr.write("KMAKE: no source for %s\n" % o)
    for k in ('ccflags-y', 'subdir-ccflags-y'):
        print("#%s %s" % (k, ' '.join(m.vars.get(k, '').split())))
    for k, v in sorted(m.vars.items()):
        if k.startswith('CFLAGS_') and k.endswith('.o'):
            f = os.path.normpath(os.path.join(base, k[7:-2] + '.c'))
            print("#cflags %s %s" % (f, ' '.join(v.split())))


if __name__ == "__main__":
    main()
