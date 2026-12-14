#!/usr/bin/env python3
"""Fail on new ctype calls without an (unsigned char) cast, unsafe function-like
macros, header functions that can fail without HTS_CHECK_RESULT, a span's
.p handed to a function that reads up to a NUL or printed with %s, and a call
passing x.p, x.len (or x.p + n, x.len - n) as two arguments where the callee
could take the span, raw strcpy, strcat, strncpy, strncat, sprintf or
vsprintf calls outside the htssafe.h wrappers, a file-scope or static array of
pointers whose pointers are not const, which stays writable, a header
prototype of a function that only its defining file uses, a header
function returning a fresh char or void pointer without HTS_OWNED, and a slot
of the rotating buffer of opt returned without HTS_RING or taken off the crawl
thread.
A kept case carries a /* api-lint: <rule> <subject> ok(<tag>, ...): <reason> */
comment, alone on the line above the flagged line or on the flagged line itself.
The subject is the macro or function flagged, and the tags name each of its
problems kept, such as a macro's parameter or free name. A finding with no
problem part, such as a check-result function, takes a bare "ok:". The lint
fails when the findings on that line differ from what the annotation names, and
on an annotation with no reason. The libc rule takes none.
Known limits: a failure delegated through two calls or to a static function,
free names inside _Generic, and a function defined only in a later branch of an
unbalanced #if group go unreported. A span is seen only as a local, a parameter
or a URL view field, never through a pointer copy, another struct or a macro,
and only the NUL_READERS functions and printf-style %s count, so a span handed
to any other function goes unreported. A K&R definition is keyed "(file scope)",
and raw libc calls through a macro alias, (strcpy)(...), a function pointer or
__builtin_* are not seen. The table rule misses arrays of typedef'd or struct
elements, function-pointer arrays, const char *const *x[], and heads starting
with a macro, and it scans only src/.
The local rule counts names, so a function sharing its name with a field or a
macro stays unreported. It never sees a function whose prototype is not in a
header, nor one whose definition a macro builds.
The macro rule takes a name in a cast type as unevaluated, even in a VLA cast,
and sees a local shadowing a global only when its type is a plain type name.
The owned rule follows a return only into a call, or into a local whose every
assignment is a call or NULL, so a buffer a macro or a String builds goes
unreported.
The ring rule sees a thread only when its entry is named in an hts_newthread
call or in OTHER_THREADS, and a call only by name, so a call through a function
pointer or a macro other than the RING_SOURCES goes unreported.
Even when it asks, never mark a block also stored elsewhere before it is
returned, nor a void * grow helper over a block of pointers.
"""

import argparse
import bisect
import collections
import functools
import os
import re
import sys

RULES = (
    "ctype",
    "macro",
    "check-result",
    "span",
    "pair",
    "libc",
    "table",
    "local",
    "owned",
    "ring",
)
# Rules the tree satisfies outright, so no annotation may hide a case.
NO_ANNOTATION = ("libc",)
ANNOTATION = re.compile(r"/\*\s*api-lint:(.*)\*/\Z", re.S)
ANNOTATION_RULE = re.compile(r"\s*([\w-]+)\s+(\S.*?)\s+ok\s*(?=[(:])", re.S)
# Fewer words than this is a label, not a reason.
MIN_REASON_WORDS = 3

# Vendored trees follow their upstream's conventions.
VENDORED = ("src/coucal", "src/minizip")

# C sources outside src/ that may call an internal function.
USERS = ("fuzz", "libtest", "tests", "tools")

# Well under the tree's count, so an empty listing fails instead of passing.
MIN_SOURCES = 100

CTYPE = (
    "isalnum isalpha isascii isblank iscntrl isdigit isgraph islower isprint "
    "ispunct isspace isupper isxdigit tolower toupper"
).split()
CTYPE_CALL = re.compile(r"(?<![\w.>])(" + "|".join(CTYPE) + r")\s*\(")
UCHAR_CAST = re.compile(r"^\(\s*(const\s+)?unsigned\s+char\s*\)")
# Exempt: a plain name declared int in the same function, since it may hold EOF.
QUALIFIERS = r"(?:(?:const|volatile|static|register|signed|unsigned|short|long)\s+)*"
DECL = (
    r"(?<![\w.>])(" + QUALIFIERS + r"(?:(?:struct|union|enum)\s+)?([A-Za-z_]\w*))"
    r"\s*((?:[\w*\s]+(?:=[^,;()]*(?:\([^()]*\))?)?,\s*)*)(\**)\s*%s\s*[=;,)\[]"
)

KEYWORDS = set(
    """auto break case char const continue default do double else enum extern
    float for goto if inline int long register restrict return short signed
    sizeof static struct switch typedef union unsigned void volatile while
    _Bool _Alignof _Static_assert bool true false NULL defined typeof
    __typeof__ __inline __inline__ __attribute__ __extension__ __restrict
    __declspec""".split()
)
TYPE_WORDS = set(
    "char short int long float double void signed unsigned _Bool bool".split()
)
# Their operand is never evaluated.
UNEVALUATED = (
    "sizeof",
    "__typeof__",
    "typeof",
    "_Alignof",
    "__builtin_types_compatible_p",
    "__builtin_constant_p",
)
# Library types a cast may name without a typedef in the tree.
LIBC_TYPES = {"va_list", "FILE", "DIR", "jmp_buf", "fd_set"}
# <inttypes.h> conversions a constant format macro may paste.
LIBC_FORMATS = {
    p + c + w
    for p in ("PRI", "SCN")
    for c in "diouxX"
    for w in ("8", "16", "32", "64", "MAX", "PTR")
}
# Process-wide names every C file may use.
LIBC_GLOBALS = {"errno", "stderr", "stdout", "stdin"}
STATEMENT_START = re.compile(
    r"^(\{|if\b|for\b|while\b|switch\b|return\b|goto\b|break\b)"
)
CONTROL = {"if", "else", "for", "while", "do", "switch", "return", "goto"}
DO_WHILE0 = re.compile(r"^do\s*\{.*\}\s*while\s*\(\s*0\s*\)$", re.S)
DEFINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+(\w+)\(([^)]*)\)(.*)$")
IDENT = re.compile(r"(?<!\w)[A-Za-z_]\w*")

# A return that signals failure, by return class.
FAILURE = {
    "int": re.compile(r"\breturn\s*\(?\s*-\s*\d"),
    "hts_boolean": re.compile(r"\breturn\s*\(?\s*(HTS_FALSE|0|false)\s*\)?\s*;"),
    "pointer": re.compile(r"\breturn\s*\(?\s*(NULL|0)\s*\)?\s*;"),
}


def blank(text, start, end):
    """Replace text[start:end] by spaces, keeping newlines so lines still count."""
    return re.sub(r"[^\n]", " ", text[start:end])


def strip_comments(text):
    """Blank comments and the contents of literals, keeping their quotes."""
    out = []
    i = 0
    n = len(text)
    directive = re.match(r"[ \t]*#", text) is not None
    while i < n:
        c = text[i]
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            gap = blank(text, i, j)
            if directive:
                # The comment does not end the directive, so keep it continued.
                rows = gap.split("\n")
                gap = "\\\n".join([r[:-1] for r in rows[:-1]] + rows[-1:])
            out.append(gap)
            i = j
        elif text.startswith("//", i):
            j = i
            while j < n and text[j] != "\n":
                j += 2 if text[j] == "\\" and j + 1 < n and text[j + 1] == "\n" else 1
            out.append(blank(text, i, j))
            i = j
        elif c in "\"'":
            # A literal never crosses a newline, so a stray quote eats one line.
            j = i + 1
            while j < n and text[j] not in (c, "\n"):
                j += 2 if text[j] == "\\" and text[j + 1 : j + 2] != "\n" else 1
            j = min(j, n)
            closed = j < n and text[j] == c
            inner = blank(text, i + 1, j)
            if not closed and j > i + 1 and text[j - 1] == "\\":
                inner = inner[:-1] + "\\"
            out.append(c + inner + (c if closed else ""))
            i = j + 1 if closed else j
        else:
            if c == "\n":
                continued = text[i - 1 : i] == "\\"
                directive = (directive and continued) or bool(
                    re.match(r"[ \t]*#", text[i + 1 : i + 80])
                )
            out.append(c)
            i += 1
    return "".join(out)


def strip_preprocessor(text):
    """Blank every directive line and its continuations."""
    lines = text.split("\n")
    in_directive = False
    for k, line in enumerate(lines):
        if in_directive or line.lstrip().startswith("#"):
            in_directive = line.endswith("\\")
            lines[k] = " " * len(line)
    return "\n".join(lines)


def matching(text, open_at, pair="()"):
    """Index just past the bracket closing the one at open_at, or len(text)."""
    depth = 0
    for k in range(open_at, len(text)):
        if text[k] == pair[0]:
            depth += 1
        elif text[k] == pair[1]:
            depth -= 1
            if depth == 0:
                return k + 1
    return len(text)


def line_of(text, pos):
    return text.count("\n", 0, pos) + 1


def squash(s):
    return " ".join(s.split())


def in_scope(text, decl, at):
    """Is a declaration at decl still in scope at position at?"""
    opener = enclosing_paren(text, decl)
    if opener is not None:
        before = text[:opener].rstrip()
        if before.endswith(")"):
            return False
        if re.search(r"\bfor$", before):
            close = matching(text, opener)
            rest = re.match(r"\s*\{", text[close:])
            end = (
                matching(text, close + rest.end() - 1, "{}")
                if rest
                else text.find(";", close)
            )
            return end < 0 or at <= end
    depth = 0
    for c in text[decl:at]:
        depth += c == "{"
        depth -= c == "}"
        if depth < 0:
            return False
    return True


def enclosing_paren(text, pos):
    """Index of the innermost ( still open at pos, or None."""
    depth = 0
    for k in range(pos - 1, -1, -1):
        if text[k] == ")":
            depth += 1
        elif text[k] == "(":
            if depth == 0:
                return k
            depth -= 1
        elif text[k] in "{};":
            return None
    return None


def int_variable(code, functions, at, arg, types):
    """Is the nearest declaration of arg in scope at position at a plain int?"""
    if not re.fullmatch(r"[A-Za-z_]\w*", arg):
        return False
    for start, end in functions:
        if start <= at < end:
            text = code[start:at]
            decls = [
                m
                for m in re.finditer(DECL % re.escape(arg), text)
                if is_type(m.group(2), types)
            ]
            for m in sorted(decls, key=lambda m: m.end(), reverse=True):
                if in_scope(text, m.start(), len(text)):
                    words = m.group(1).split()
                    plain = set(words[:-1]) <= {"const", "volatile", "register"}
                    return words[-1] == "int" and plain and not m.group(4)
            return False
    return False


def check_ctype(path, code, types):
    """Yield (line, key, message) for each ctype call lacking the cast."""
    functions = []
    for start, head, body in top_level(code):
        if body is not None:
            functions.append((start, start + len(head) + len(body)))
    for m in CTYPE_CALL.finditer(code):
        open_at = m.end() - 1
        arg = code[open_at + 1 : matching(code, open_at) - 1].strip()
        if UCHAR_CAST.match(arg) or arg.startswith("'") or re.fullmatch(r"-?\d+", arg):
            continue
        if int_variable(code, functions, m.start(), arg, types):
            continue
        call = squash(m.group(1) + "(" + arg + ")")
        yield line_of(code, m.start()), call, call + " needs an (unsigned char) cast"


DEFINITION = re.compile(
    r"^[ \t]*#[ \t]*define[ \t]+(\w+)(?:\(([^)]*)\))?((?:[^\n]*\\\n)*[^\n]*)", re.M
)


def macros(code):
    """Yield (line, name, params, body) for each #define, where params is None
    for an object-like macro."""
    line, at = 1, 0
    for m in DEFINITION.finditer(code):
        line += code.count("\n", at, m.start())
        at = m.start()
        params = m.group(2)
        if params is not None:
            params = [p.strip() for p in params.split(",") if p.strip()]
        body = m.group(3).replace("\\\n", " ").strip()
        yield line, m.group(1), params, body


def spans(body, words):
    """Spans of body inside the parentheses following one of words."""
    for m in re.finditer(r"\b(" + "|".join(words) + r")\s*\(", body):
        yield m.end() - 1, matching(body, m.end() - 1)


def is_type(word, types):
    return (
        word in TYPE_WORDS or word in types or word in LIBC_TYPES or word.endswith("_t")
    )


def locals_of(body, types):
    """Names the body declares itself, as in do { size_t n = ...; } while (0)."""
    found = set()
    for m in re.finditer(
        r"([A-Za-z_]\w*)[\s*]+(?:const\s+)?([A-Za-z_]\w*)\s*[=;,\[)]", body
    ):
        if is_type(m.group(1), types):
            found.add(m.group(2))
    return found


def split_top(text, sep):
    """Split text at each sep outside any bracket."""
    parts, depth, last = [], 0, 0
    for k, c in enumerate(text):
        depth += c in "([{"
        depth -= c in ")]}"
        if c == sep and depth == 0:
            parts.append(text[last:k])
            last = k + 1
    return parts + [text[last:]]


def generic_uses(text, named, types, declared, quiet=()):
    """Count the parameter uses of a _Generic( ... ) body, where only one
    association runs."""
    uses = collections.Counter()
    for assoc in split_top(text, ",")[1:]:
        expr = ":".join(split_top(assoc, ":")[1:]) or assoc
        uses |= idents(expr, named, types, declared, quiet)[0]
    return uses


CAST_HEAD = re.compile(r"\(\s*((?:(?:const|volatile|struct|union|enum)\s+)*)(\w+)")


def cast_spans(body, types, named=()):
    """Return the spans of the parenthesized types of casts, which evaluate
    nothing."""
    found = []
    for m in CAST_HEAD.finditer(body):
        if re.search(r"[\w\]]\s*$", body[: m.start()]):
            continue  # a call's arguments
        if m.group(2) in named or not (
            re.search(r"struct|union|enum", m.group(1)) or is_type(m.group(2), types)
        ):
            continue
        end = matching(body, m.start())
        if re.match(r"\s*[\w(\"'*&!~+-]", body[end:]):
            found.append((m.start(), end))
    return found


def idents(body, named, types, declared, quiet=()):
    """Return (evaluated parameter uses, free names) of a macro body, where
    quiet names the macros that evaluate none of their arguments."""
    unevaluated = list(spans(body, UNEVALUATED + tuple(quiet)))
    unevaluated += cast_spans(body, types, named)
    attributes = list(spans(body, ("__attribute__", "__declspec")))
    generics = []
    for a, b in spans(body, ("_Generic",)):
        if not any(x <= a < y for x, y in generics):
            generics.append((a, b))
    uses = collections.Counter()
    free = set()
    for a, b in generics:
        uses.update(generic_uses(body[a + 1 : b - 1], named, types, declared, quiet))
    for m in IDENT.finditer(body):
        ident, at = m.group(0), m.start()
        if any(a <= at < b for a, b in generics):
            continue
        before = body[:at].rstrip()
        after = body[m.end() :].lstrip()
        if before.endswith("#") or after.startswith("##"):
            continue
        if ident in named or ident == "__VA_ARGS__":
            if not any(a <= at < b for a, b in unevaluated):
                uses[ident] += 1
            continue
        if (
            before.endswith((".", "->"))
            or after.startswith("(")
            or re.search(r"\b(struct|union|enum)$", before)
            or ident in KEYWORDS
            or ident in declared
            or ident in LIBC_GLOBALS
            or is_type(ident, types)
            or any(a <= at < b for a, b in attributes)
            or ident.startswith("__")
            or ident.endswith("_t")
            or re.fullmatch(r"[A-Z0-9_]+", ident)
        ):
            continue
        free.add(ident)
    return uses, free


def macro_problems(name, params, body, types, quiet=(), bound=frozenset()):
    """List the rule-6 problems of one macro, each a stable phrase, where bound
    names the globals and constants the macro may read."""
    problems = []
    named = [p for p in params if p != "..."]
    declared = locals_of(body, types)
    uses, free = idents(body, named, types, declared, quiet)
    members = type_members_blanked(body)
    if members:
        free = idents(members, named, types, declared, quiet)[1]
    free -= bound
    upper = re.fullmatch(r"[A-Z0-9_]+", name) is not None
    if not upper and "__builtin_choose_expr" not in body:
        for p in sorted(p for p in uses if uses[p] > 1):
            problems.append("evaluates %s twice" % p)
    for ident in sorted(free):
        problems.append("uses free name %s" % ident)
    statements = STATEMENT_START.match(body) or depth0_semicolon(body)
    declaration = members or brace_initializer(body) or function_definition(body)
    shaped = DO_WHILE0.match(body) or loop_header(body)
    if statements and not shaped and not declaration:
        problems.append("holds statements outside do { } while (0)")
    return problems


def closes_at_end(text, open_at, pair="()"):
    """Tell whether the bracket at open_at is closed by the last character."""
    depth = 0
    for k in range(open_at, len(text)):
        depth += text[k] == pair[0]
        depth -= text[k] == pair[1]
        if depth == 0:
            return k == len(text) - 1
    return False


def loop_header(body):
    """Tell whether body is a bare for or while head, whose body the caller
    writes after it."""
    m = re.match(r"(?:for|while)\s*\(", body)
    return m is not None and closes_at_end(body, m.end() - 1)


def function_definition(body):
    """Tell whether body is one function definition, as a macro generating
    functions writes."""
    open_at = body.find("(")
    head = body[:open_at]
    words = re.findall(r"[A-Za-z_]\w*", head)
    if open_at < 0 or not re.fullmatch(r"[\w\s*#]*", head) or len(words) < 2:
        return False
    if CONTROL & set(words):
        return False
    rest = body[matching(body, open_at) :].lstrip()
    end = len(body) - len(rest)
    return rest.startswith("{") and closes_at_end(body, end, "{}")


def brace_initializer(body):
    """Tell whether body is a brace initializer, which holds no statement."""
    return (
        body.startswith("{")
        and matching(body, 0, "{}") == len(body)
        and ";" not in body
    )


def type_members_blanked(body):
    """Return a struct, union or enum type body with its members blanked, since
    they are not free names, or None for any other body."""
    m = re.match(r"(?:struct|union|enum)\b[^{;]*\{", body)
    if not m:
        return None
    end = matching(body, m.end() - 1, "{}")
    if not re.fullmatch(r"[\w\s,*]*", body[end:]):
        return None
    return body[: m.end()] + blank(body, m.end(), end - 1) + body[end - 1 :]


def file_scope_names(code):
    """Find the variables and enum constants declared at file scope in code."""
    names = set()
    for _, head, body in top_level(code):
        if body is not None:
            continue
        for m in re.finditer(r"\benum\b[^{;]*\{", head):
            end = matching(head, m.end() - 1, "{}")
            for item in split_top(head[m.end() : end - 1], ","):
                names.update(re.findall(r"^\s*([A-Za-z_]\w*)", item))
        if "typedef" in head or "(" in head and function_head(head):
            continue
        decl, n = head, 1
        while n:
            decl, n = re.subn(r"\{[^{}]*\}", " ", decl)
        for part in split_top(decl, ","):
            part = part.split("=")[0].rstrip()
            while part.endswith("]"):
                part = part[: part.rfind("[")].rstrip()
            words = re.findall(r"\w+", part[-80:])
            if words and part.endswith(words[-1]) and not words[-1][0].isdigit():
                if len(words) < 2 or words[-2] not in ("struct", "union", "enum"):
                    names.add(words[-1])
    return names


def definitions(found):
    """Map each #define name of the per-file macros() lists to its (params,
    body) list."""
    defs = collections.defaultdict(list)
    for items in found.values():
        for _, name, params, body in items:
            defs[name].append((params, body))
    return defs


def closed_macros(defs, types):
    """Find the object-like macros whose every definition reads no free name."""
    return {
        name
        for name, versions in defs.items()
        if not re.fullmatch(r"[A-Z0-9_]+", name)
        and all(
            params is None and idents(body, [], types, set())[1] <= LIBC_FORMATS
            for params, body in versions
        )
    }


def quiet_version(params, body, types, quiet):
    """Tell whether a macro definition reads each argument but evaluates none,
    as through sizeof only. A pasted argument is never quiet."""
    if not params or "..." in params:
        return False
    for p in params:
        word = re.escape(p)
        if not re.search(r"\b%s\b" % word, body):
            return False
        if re.search(r"##\s*%s\b|\b%s\s*##" % (word, word), body):
            return False
    return not idents(body, params, types, locals_of(body, types), quiet)[0]


def quiet_macros(defs, types):
    """Find the function-like macros whose every definition is quiet. Only a
    body that names an unevaluated context, or calls a quiet macro, can be."""
    quiet = set()
    hint = re.compile(r"#|\b(sizeof|typeof|__typeof__|_Alignof|__builtin_\w+)\b")
    while True:
        pending = [
            n
            for n, v in defs.items()
            if n not in quiet and any(hint.search(b) for _, b in v)
        ]
        new = {
            n
            for n in pending
            if all(
                quiet_version(params, body, types, quiet) for params, body in defs[n]
            )
        }
        if not new:
            return tuple(sorted(quiet))
        quiet |= new
        hint = re.compile(r"\b(%s)\s*\(" % "|".join(sorted(new)))


def declarator_at(code, at):
    """Tell whether the name at code[at] may be declared there, as after a type
    word, a *, a comma or a parenthesis, which a macro may also expand to."""
    if re.match(r"[\w.>]", code[at - 1 : at]):
        return False
    before = code[max(0, at - 64) : at].rstrip()
    word = re.search(r"(?<![.>])\b(\w+)$", before)
    if word:
        return word.group(1) not in ("return", "case", "sizeof", "else", "goto")
    return before.endswith(("*", ",", "(", ")"))


def tree_locals(files, names):
    """Find which of names a function of the tree may declare as a local or a
    parameter, since such a local shadows the global. A doubt counts as one."""
    found = set()
    for code in files.values():
        here = [n for n in names - found if n in code]
        if not here:
            continue
        starts, ends = [], []
        for start, head, body in top_level(code):
            if body is not None or "(" in head:  # a K&R head ends with a ;
                body = body or ""
                starts.append(start)
                ends.append(start + len(head) + len(body))
        # A literal-first pattern per name searches far faster than \b(a|b).
        for name in here:
            tail = r"\b\s*(?:__attribute__\s*\(\(.*?\)\)\s*)?[=;,\[)]"
            for m in re.finditer(re.escape(name) + tail, code):
                k = bisect.bisect_right(starts, m.start()) - 1
                if k >= 0 and m.start() < ends[k] and declarator_at(code, m.start()):
                    found.add(name)
                    break
    return found


def macro_bound_names(files, defs, types):
    """Map each file to the names its macros may read without taking them.
    These are the file-scope variables and enum constants of that file or of
    any header that no function reuses as a local, and closed object-like
    macros."""
    scoped = {path: file_scope_names(code) for path, code in files.items()}
    shared = set()
    for path, names in scoped.items():
        if path.endswith(".h"):
            shared |= names
    read = {
        w for versions in defs.values() for _, b in versions for w in IDENT.findall(b)
    }
    shadowed = tree_locals(files, read & shared.union(*scoped.values()))
    closed = closed_macros(defs, types)
    return {
        path: frozenset((names | shared) - shadowed | closed)
        for path, names in scoped.items()
    }


def check_macros(files, types):
    """Yield (path, line, key, message) per problem of each function-like macro."""
    found = {path: list(macros(code)) for path, code in files.items()}
    defs = definitions(found)
    quiet = quiet_macros(defs, types)
    bound = macro_bound_names(files, defs, types)
    for path, items in found.items():
        for line, name, params, body in items:
            if params is None:
                continue
            for problem in macro_problems(
                name, params, body, types, quiet, bound[path]
            ):
                key = "%s: %s" % (name, problem)
                yield path, line, key, "macro " + key


def depth0_semicolon(body):
    """Is there a ; outside any parenthesis, the mark of a statement?"""
    depth = 0
    for c in body:
        depth += c == "("
        depth -= c == ")"
        if c == ";" and depth == 0:
            return True
    return False


def collect_types(codes):
    """Typedef names across the tree, which a macro body may name freely."""
    types = set()
    for code in codes:
        flat = strip_preprocessor(code)
        for m in re.finditer(r"\btypedef\b([^;{]*(\{)?)", flat):
            if m.group(2):
                end = matching(flat, m.start(2), "{}")
                decl = flat[end : flat.find(";", end)]
            else:
                decl = m.group(1)
            fn = re.search(r"\(\s*\*\s*(\w+)\s*\)", decl)
            names = (
                [fn.group(1)] if fn else re.findall(r"(\w+)\s*(?:\[[^]]*\])?\s*$", decl)
            )
            types.update(names)
    return types


def first_branches(text):
    """strip_preprocessor, also blanking the later branches of an #if group whose
    branches leave braces or parentheses open, so brackets match on one branch."""
    raw = text.split("\n")
    lines = strip_preprocessor(text).split("\n")

    def delta(a, b):
        seg = "\n".join(lines[a:b])
        return seg.count("{") - seg.count("}"), seg.count("(") - seg.count(")")

    stack = []
    for k, line in enumerate(raw):
        m = re.match(r"[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b", line)
        if not m:
            continue
        if m.group(1).startswith("if"):
            stack.append([k])
        elif stack and m.group(1) != "endif":
            stack[-1].append(k)
        elif stack:
            marks = stack.pop() + [k]
            branches = list(zip(marks, marks[1:]))
            if any(delta(a, b) != (0, 0) for a, b in branches):
                for a, b in branches[1:]:
                    lines[a:b] = [" " * len(x) for x in lines[a:b]]
    return "\n".join(lines)


_TOP_LEVEL = {}


def top_level(code):
    """Return top_level_scan(code), parsed once per text since every rule asks."""
    if code not in _TOP_LEVEL:
        _TOP_LEVEL[code] = tuple(top_level_scan(code))
    return _TOP_LEVEL[code]


def top_level_scan(code):
    """Yield (start, head, body) per top-level declaration: body is None for a ;.
    Brackets match on the first branch of an unbalanced #if, but head and body
    hold every branch."""
    extern = r'\bextern\s*"[^"\n]*"\s*\{'
    flat = re.sub(extern, lambda m: " " * len(m.group(0)), strip_preprocessor(code))
    first = re.sub(extern, lambda m: " " * len(m.group(0)), first_branches(code))
    start = 0
    k = 0
    while k < len(first):
        c = first[k]
        if c == "(":
            k = matching(first, k)
            continue
        if c == ";":
            yield start, flat[start:k], None
            start = k = k + 1
            continue
        if c == "{":
            end = matching(first, k, "{}")
            head = flat[start:k]
            if re.search(r"\)\s*$", head):
                yield start, head, flat[k:end]
                start = k = end
            else:
                k = end
            continue
        if c == "}":
            start = k + 1
        k += 1


@functools.lru_cache(maxsize=None)
def function_head(head):
    """(name, return text) of a function declaration head, else None."""
    if re.search(r"\b(typedef)\b|=", head):
        return None
    for m in re.finditer(r"([A-Za-z_]\w*)\s*\(", head):
        name = m.group(1)
        if re.fullmatch(r"[A-Z0-9_]+", name) or name in KEYWORDS:
            continue
        ret = re.sub(r"\b(__attribute__|[A-Z][A-Z0-9_]*)\s*\(", "", head[: m.start()])
        if not ret.strip() or "(" in ret:
            return None
        return name, head[: m.start()]
    return None


def return_class(ret):
    ret = re.sub(r"\b[A-Z][A-Z0-9_]*(\s*\([^)]*\))?", " ", ret)
    if "*" in ret:
        return "pointer"
    words = ret.split()
    if words and words[-1] == "hts_boolean":
        return "hts_boolean"
    if words and words[-1] == "int" and "unsigned" not in words:
        return "int"
    return None


def yes_no(body):
    """Does an int function return 0 and otherwise only 1 or a boolean expression?"""
    values = {
        squash(v).strip("() ") for v in re.findall(r"\breturn\b\s*([^;]*);", body)
    }
    boolean = re.compile(r"^!|==|!=|<|>|&&|\|\||^1$|^0$|^strnotempty\b")
    return "0" in values and len(values) > 1 and all(boolean.search(v) for v in values)


DELEGATE = re.compile(r"\breturn\s+([A-Za-z_]\w*)\s*\(")
# Callees whose return is a value, not a status, so delegating to them is no failure.
NOT_STATUS = frozenset(
    """
    engine_stats hts_status_reason hts_host_alias_resolve get_httptype_sized
    back_clear_entry
    """.split()
)


def delegates(body):
    """Yield each g that BODY returns bare, as `return g(...);`."""
    for m in DELEGATE.finditer(body):
        if re.match(r"\s*;", body[matching(body, m.end() - 1) :]):
            yield m.group(1)


def replaced(name, head, marked):
    """Is HEAD deprecated in favour of a marked NAME_checked?"""
    return name + "_checked" in marked and re.search(r"\bHTS_DEPRECATED\b", head)


def check_result(files):
    """Yield (path, line, key, message) for header functions that can fail unmarked."""
    bodies = collections.defaultdict(list)
    marked = set()
    decls = []
    for path, code in files.items():
        for start, head, body in top_level(code):
            fh = function_head(head)
            if not fh:
                continue
            name, ret = fh
            if re.search(r"\b(HTS_CHECK_RESULT|HTS_OWNED(?:_BY)?)\b", head):
                marked.add(name)
            if body is not None and "static" not in ret.split():
                bodies[name].append(body)
            if path.endswith(".h"):
                decls.append((path, start, head, name, ret, body))

    def bodies_of(name, body):
        return [body] if body is not None else bodies.get(name, [])

    def literal(cls, found):
        return any(
            FAILURE[cls].search(b) or (cls == "int" and yes_no(b)) for b in found
        )

    # Functions whose failure shows in a literal return, or that are marked.
    failing = set(marked)
    for path, start, head, name, ret, body in decls:
        cls = return_class(ret)
        if cls and literal(cls, bodies_of(name, body)):
            failing.add(name)
    for path, start, head, name, ret, body in decls:
        cls = return_class(ret)
        if cls is None or name in marked or replaced(name, head, marked):
            continue
        # One level of `return g(...);` where g can fail.
        calls = {g for b in bodies_of(name, body) for g in delegates(b)}
        if name in failing or calls & (failing - NOT_STATUS):
            line = line_of(files[path], start + len(head) - len(head.lstrip()))
            msg = "%s returns failure (%s) without HTS_CHECK_RESULT" % (name, cls)
            yield path, line, name, msg


# Functions that read their argument up to a NUL.
NUL_READERS = frozenset(
    """
    strlen strnlen strcmp strncmp strcasecmp strncasecmp strchr strrchr strstr
    strspn strcspn strpbrk strcpy strncpy strcat strncat strdup strtok strtol
    strtoul strtoll strtoull strtod atoi atol atoll atof sscanf fputs puts fopen
    getaddrinfo hts_strcasecmp hts_strncasecmp hts_strdup hts_strtod_c
    hts_stringLengthUTF8 strdupt strcpybuff strcatbuff strlcpybuff strlcatbuff
    strclipbuff strncatbuff strlncatbuff streql strstrcase
    strnotempty strjoker str_begins strrchr_limit hts_authority_end hts_span_of
    hts_parse_url_port hts_header_param strjokerfind strtoimax strtoumax
    strendwith_ structcheck strlist_add
    """.split()
)
VIEW_FIELDS = r"(?:scheme|userinfo|host|port|path|query|fragment)"
SPAN_DECL = re.compile(
    r"[;{}(,]\s*(?:(?:const|static|register)\s+)*hts_span\b(?!\s*\()(?=([^;{}()]*))"
)
CAST = re.compile(r"^\(\s*(?:const\s+)?(?:unsigned\s+)?char\s*\*\s*\)\s*")
CALL = re.compile(r"(?<![\w.>])([A-Za-z_]\w*)\s*\(")
CONVERSION = re.compile(
    r"%[-+ #0]*(\*|\d+)?(\.(\*|\d*))?(hh|h|ll|l|L|z|j|t|I64)?([a-zA-Z%])"
)


def span_names(text):
    """Names declared as hts_span in a function head or body."""
    names = set()
    for m in SPAN_DECL.finditer(text):
        # A later parameter starts with its own type, which is never a name.
        for item in split_top(m.group(1), ","):
            name = re.match(r"\s*(?:const\s+)?\**\s*(?:const\s+)?([A-Za-z_]\w*)", item)
            if name:
                names.add(name.group(1))
    return names


def span_ref(arg, spans):
    """Is arg a span's .p, maybe cast or offset, or a URL view field's?"""
    names = "|".join(map(re.escape, sorted(spans))) or "(?!)"
    pat = (
        r"^(?:(?:%s)\s*(?:\.|->)|[\w\]\)\s.>-]*?(?:\.|->)\s*%s\s*\.)"
        r"\s*p\b(?:\s*[-+].*)?$" % (names, VIEW_FIELDS)
    )
    return re.match(pat, CAST.sub("", arg.strip()), re.S) is not None


def format_args(raw, inner_start, args):
    """Indexes of the arguments a %s with no precision prints, or []."""
    offset = 0
    for k, a in enumerate(args):
        lit = raw[inner_start + offset : inner_start + offset + len(a)].strip()
        offset += len(a) + 1
        if not lit.startswith('"'):
            continue
        text = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', lit))
        found, at = [], k + 1
        for c in CONVERSION.finditer(text):
            if c.group(5) == "%":
                continue
            at += (c.group(1) == "*") + (c.group(3) == "*")
            if c.group(5) == "s" and c.group(2) is None:
                found.append(at)
            at += 1
        return found
    return []


def bounded_strnlen(name, args):
    """Is this strnlen(x.p, x.len), which stops at the span's end?"""
    if name != "strnlen" or len(args) != 2:
        return False
    m = re.match(r"^(.*?)\s*(\.|->)\s*p$", args[0].strip(), re.S)
    bare = re.sub(r"\s+", "", args[1])
    return m is not None and bare == re.sub(r"\s+", "", m.group(1)) + m.group(2) + "len"


def check_span(path, raw, code):
    """Yield (line, key, message) for a span's .p read as a C string."""
    for start, head, body in top_level(code):
        if body is None:
            continue
        text = head + body
        spans = span_names(text)
        field = re.search(r"(?:\.|->)\s*%s\s*\.\s*p\b" % VIEW_FIELDS, text)
        if not spans and not field:
            continue
        for m in CALL.finditer(text):
            open_at = m.end() - 1
            close = matching(text, open_at)
            args = split_top(text[open_at + 1 : close - 1], ",")
            at = start + open_at + 1
            name = m.group(1)
            hits = []
            if name in NUL_READERS and not bounded_strnlen(name, args):
                hits = [(a, "reads a span up to a NUL") for a in args]
            for k in format_args(raw, at, args):
                if k < len(args):
                    hits.append((args[k], "prints a span with %s, use %.*s"))
            for arg, why in hits:
                if span_ref(arg, spans):
                    call = squash("%s(%s)" % (name, arg.strip()))
                    yield line_of(code, start + m.start()), call, "%s %s" % (call, why)


# Callees outside the tree, or in installed headers, that take (pointer, size).
PAIR_TAKERS = frozenset(
    """
    memcpy memmove memcmp memchr memmem strnlen fwrite fread EVP_DigestUpdate
    hts_span_at htsbuff_catn TypedArrayAppend coucal_hash_data
    """.split()
)
SPAN_P = re.compile(r"^(.*?)(\.|->)p(?:\+(.+))?$", re.S)


def byte_sinks(files):
    """(name, index) of each parameter declared void *, which takes any bytes."""
    sinks = set()
    for code in files.values():
        for _, head, _ in top_level(code):
            fh = function_head(head)
            if not fh:
                continue
            open_at = head.find("(", len(fh[1]))
            params = head[open_at + 1 : matching(head, open_at) - 1]
            for k, param in enumerate(split_top(params, ",")):
                if re.search(r"\bvoid\s*\*", param):
                    sinks.add((fh[0], k))
    return sinks


def check_pair(code, sinks):
    """Yield (line, key, message) for a call passing x.p, x.len as two arguments."""
    for start, head, body in top_level(code):
        if body is None:
            continue
        text = head + body
        for m in CALL.finditer(text, len(head)):
            name = m.group(1)
            if name in PAIR_TAKERS or name in KEYWORDS:
                continue
            open_at = m.end() - 1
            args = [
                re.sub(r"\s+", "", a)
                for a in split_top(text[open_at + 1 : matching(text, open_at) - 1], ",")
            ]
            for k in range(len(args) - 1):
                p = SPAN_P.match(args[k])
                tail = "-" + p.group(3) if p and p.group(3) else ""
                if (
                    p
                    and args[k + 1] == p.group(1) + p.group(2) + "len" + tail
                    and (name, k) not in sinks
                ):
                    call = "%s(%s, %s)" % (name, args[k], args[k + 1])
                    msg = "%s splits a span, pass the hts_span" % call
                    yield line_of(code, start + m.start()), call, msg


def check_local(files, others):
    """Yield (path, line, key, message) for a header prototype whose function
    only its defining .c file uses."""
    definers = collections.defaultdict(set)
    decls = []
    for path, code in files.items():
        for start, head, body in top_level(code):
            fh = function_head(head)
            if not fh or "static" in fh[1].split() or "HTSEXT_API" in head:
                continue
            if body is not None and path.endswith(".c"):
                definers[fh[0]].add(path)
            elif body is None and path.endswith(".h"):
                decls.append((path, start, head, fh[0]))
    seen = collections.defaultdict(collections.Counter)
    for path, code in list(files.items()) + list(others.items()):
        for name, n in collections.Counter(IDENT.findall(code)).items():
            seen[name][path] = n
    declared = collections.Counter(name for _, _, _, name in decls)
    for path, start, head, name in decls:
        users = {p for p in seen[name] if not p.endswith(".h")}
        heads = sum(n for p, n in seen[name].items() if p.endswith(".h"))
        if len(users) == 1 and users == definers[name] and heads == declared[name]:
            line = line_of(files[path], start + len(head) - len(head.lstrip()))
            msg = "%s is used only in %s, make it static" % (name, users.pop())
            yield path, line, name, msg


LIBC_CALL = re.compile(
    r"(?<![\w.>])(strcpy|strcat|strncpy|strncat|sprintf|vsprintf)\s*\("
)
# The wrappers that make these calls safe live here.
LIBC_WRAPPERS = ("src/htssafe.h",)


def enclosing_name(code, functions, at):
    """Return the name of the #define or function holding position at."""
    first = code.rfind("\n", 0, at) + 1
    while first > 1 and code[first - 2] == "\\":
        first = code.rfind("\n", 0, first - 1) + 1
    m = DEFINE.match(code[first : code.find("\n", first)])
    if m:
        return m.group(1)
    for start, end, name in functions:
        if start <= at < end:
            return name
    return "(file scope)"


def check_libc(path, code):
    """Yield (line, key, message) for each raw unbounded copy or format call."""
    if path in LIBC_WRAPPERS:
        return
    functions = []
    for start, head, body in top_level(code):
        fh = function_head(head) if body is not None else None
        if fh:
            functions.append((start, start + len(head) + len(body), fh[0]))
    for m in LIBC_CALL.finditer(code):
        open_at = m.end() - 1
        dest = split_top(code[open_at + 1 : matching(code, open_at) - 1], ",")[0]
        call = squash("%s(%s)" % (m.group(1), dest.strip()))
        where = enclosing_name(code, functions, m.start())
        key = "%s: %s" % (where, call)
        msg = "%s in %s is unbounded, use an hts_buf or htssafe.h helper" % (
            call,
            where,
        )
        yield line_of(code, m.start()), key, msg


# A file-scope or static array of pointers whose pointers are writable.
TABLE = re.compile(
    r"^(?:[ \t]*static[ \t]+|(?=[A-Za-z_]))(?!(?:typedef|extern|return)\b)"
    r"(?:(?:const|volatile|static|unsigned|signed|struct|union|enum)\s+)*\w+"
    r"(?:\s+const)?\s*\*+\s*([A-Za-z_]\w*)\s*\[[^;=]*\]\s*=",
    re.M,
)


def check_table(code):
    """Yield (line, key, message) for a pointer table missing its second const."""
    for m in TABLE.finditer(code):
        msg = "%s[] is a writable pointer table, make it *const" % m.group(1)
        yield line_of(code, m.start()), m.group(1), msg


# Calls whose result is a fresh heap pointer the caller frees.
ALLOCATORS = frozenset(
    "malloct calloct realloct strdupt hts_span_dup StringAcquire".split()
)
OWNED_TYPE = re.compile(r"^(?:(?:const|unsigned|signed)\s+)*(?:char|void)\s*\*$")
OWNED_CALL = re.compile(r"(?:\([\w\s*]+\)\s*)?([A-Za-z_]\w*)\s*\(")
NULLS = ("NULL", "0", "(NULL)")


def dereferenced(body, at):
    """Is the name at AT the target of a *name, rather than a declared name?"""
    before = body[max(0, at - 64) : at].rstrip()
    if not before.endswith("*"):
        return False
    before = before.rstrip("* \t\n")
    return not before or not (before[-1].isalnum() or before[-1] == "_")


def owned_deps(body):
    """Return the callees that must all be owned for every non-NULL return of
    BODY to be fresh, or None when one never is."""
    deps = set()

    def call(e):
        m = OWNED_CALL.match(e)
        if m is None or matching(e, m.end() - 1) != len(e):
            return False
        deps.add(m.group(1))
        return True

    values = [squash(v).strip() for v in re.findall(r"\breturn\b\s*([^;]*);", body)]
    values = [v for v in values if v not in NULLS]
    if not values:
        return None
    for v in values:
        if call(v):
            continue
        var = re.fullmatch(r"\(?\s*([A-Za-z_]\w*)\s*\)?", v)
        if not var:
            return None
        name = re.escape(var.group(1))
        sets = [
            m.group(1)
            for m in re.finditer(r"(?<![\w.>])%s\s*=(?!=)\s*([^;]*)" % name, body)
            if not dereferenced(body, m.start())
        ]
        moved = r"(?<![\w.>])%s\s*(\+\+|--|[-+]=)|(\+\+|--)\s*%s\b" % (name, name)
        if not sets or re.search(moved, body):
            return None
        if not all(e.strip() in NULLS or call(e.strip()) for e in sets):
            return None
    return deps


def check_owned(files):
    """Yield (path, line, key, message) for a header function returning a fresh
    char or void pointer without HTS_OWNED."""
    deps = collections.defaultdict(list)
    decls = []
    marked = set()
    for path, code in files.items():
        for start, head, body in top_level(code):
            fh = function_head(head)
            if not fh or "*" not in fh[1]:
                continue
            name, ret = fh
            if "HTS_OWNED" in head:
                marked.add(name)
            if body is not None:
                deps[name].append(owned_deps(body))
            if path.endswith(".h"):
                decls.append((path, start, head, name, ret))
    owned = set(ALLOCATORS) | marked
    grew = True
    while grew:
        grew = False
        for name, found in deps.items():
            if name not in owned and all(d is not None and d <= owned for d in found):
                owned.add(name)
                grew = True
    for path, start, head, name, ret in decls:
        ret = squash(re.sub(r"\b(static|extern|inline|[A-Z][A-Z0-9_]*)\b", " ", ret))
        if name in marked or name not in owned or not OWNED_TYPE.match(ret.strip()):
            continue
        line = line_of(files[path], start + len(head) - len(head.lstrip()))
        yield path, line, name, "%s returns a fresh pointer without HTS_OWNED" % name


# The rotating per-opt buffer that one thread at a time may use (#2328).
RING_SOURCES = ("OPT_GET_BUFF", "OPT_GET_HTS_BUF")
SPAWN = re.compile(r"(?<![\w.>])hts_newthread(?:_checked|_tail)?\s*\(")
# WebHTTrack's worker that runs the crawl itself.
CRAWL_THREADS = frozenset(["back_launch_cmd"])
# Threads beside the crawl that no hts_newthread call starts: the WebHTTrack server.
OTHER_THREADS = frozenset(["smallserver"])
RingFunction = collections.namedtuple("RingFunction", "path decl at body texts head")


def ring_call(names):
    return re.compile(r"(?<![\w.>])(%s)\s*\(" % "|".join(sorted(names)))


def returned_texts(body):
    """Return what BODY returns, plus what it assigns to a local it returns."""
    texts = []
    for v in re.findall(r"\breturn\b\s*([^;]*);", body):
        texts.append(v)
        var = re.fullmatch(r"\(?\s*([A-Za-z_]\w*)(?:\.p)?\s*\)?", squash(v).strip())
        if var:
            name = re.escape(var.group(1))
            texts += re.findall(r"(?<![\w.>])%s\s*=(?!=)([^;]*)" % name, body)
    return texts


def param_names(head, name):
    """Return the parameter names of function NAME declared by HEAD."""
    m = re.search(r"\b%s\s*\(" % re.escape(name), head)
    inner = head[m.end() : matching(head, m.end() - 1) - 1]
    names = []
    for p in split_top(inner, ","):
        fp = re.search(r"\(\s*\*\s*([A-Za-z_]\w*)\s*\)", p)
        words = re.findall(r"[A-Za-z_]\w*", p)
        names.append(fp.group(1) if fp else words[-1] if words else "")
    return names


def call_args(body, name):
    """Yield the argument lists of each call to NAME in BODY."""
    for m in re.finditer(r"(?<![\w.>])%s\s*\(" % re.escape(name), body):
        yield [
            a.strip()
            for a in split_top(body[m.end() : matching(body, m.end() - 1) - 1], ",")
        ]


def thread_roots(funcs):
    """Return the functions started as a thread body or tail, following a
    function that passes its own parameter on to hts_newthread."""
    roots = set(OTHER_THREADS)
    todo = []
    for name, found in funcs.items():
        for f in found:
            if "hts_newthread" not in f.body:
                continue
            params = param_names(f.head, name)
            for m in SPAWN.finditer(f.body):
                args = split_top(
                    f.body[m.end() : matching(f.body, m.end() - 1) - 1], ","
                )
                # The thread body, then hts_newthread_tail's tail.
                for a in (x.strip() for x in args[0:1] + args[2:3]):
                    if a in params:
                        todo.append((name, params.index(a)))
                    roots.add(a)
    seen = set(todo)
    while todo:
        callee, k = todo.pop()
        for name, found in funcs.items():
            for f in found:
                if callee not in f.body:
                    continue
                params = param_names(f.head, name)
                for args in call_args(f.body, callee):
                    a = args[k] if k < len(args) else ""
                    if a in params and (name, params.index(a)) not in seen:
                        seen.add((name, params.index(a)))
                        todo.append((name, params.index(a)))
                    roots.add(a)
    return roots


def check_ring(files):
    """Yield (path, line, key, message) for a ring returner missing HTS_RING, and
    for a ring use in a function a thread other than the crawl's can reach."""
    funcs = collections.defaultdict(list)
    marked = set()
    for path, code in files.items():
        for start, head, body in top_level(code):
            fh = function_head(head)
            if not fh:
                continue
            if "HTS_RING" in head:
                marked.add(fh[0])
            if body is not None:
                funcs[fh[0]].append(
                    RingFunction(
                        path,
                        start + len(head) - len(head.lstrip()),
                        start + len(head),
                        body,
                        returned_texts(body) if "*" in fh[1] else [],
                        head,
                    )
                )
    ring = set(RING_SOURCES) | marked
    grew = True
    while grew:
        grew = False
        call = ring_call(ring)
        for name, found in funcs.items():
            if name not in ring and any(call.search(t) for f in found for t in f.texts):
                ring.add(name)
                grew = True
    for name in sorted(ring - marked - set(RING_SOURCES)):
        f = funcs[name][0]
        line = line_of(files[f.path], f.decl)
        yield f.path, line, name, "%s returns a ring slot without HTS_RING" % name

    roots = thread_roots(funcs) - CRAWL_THREADS
    thread = {r: r for r in roots if r in funcs}
    todo = sorted(thread)
    while todo:
        name = todo.pop()
        for f in funcs[name]:
            for m in CALL.finditer(f.body):
                g = m.group(1)
                if g in funcs and g not in thread and g not in ring:
                    thread[g] = thread[name]
                    todo.append(g)
    call = ring_call(ring)
    for name in sorted(thread):
        for f in funcs[name]:
            for m in call.finditer(f.body):
                line = line_of(files[f.path], f.at + m.start())
                msg = "%s runs on the %s thread and takes a ring slot of opt via %s" % (
                    name,
                    thread[name],
                    m.group(1),
                )
                yield f.path, line, "%s: %s" % (name, m.group(1)), msg


def scan(root):
    """Map each rule to a list of (path, line, key, message)."""
    paths = []
    for top, dirs, names in os.walk(os.path.join(root, "src")):
        rel = os.path.relpath(top, root).replace(os.sep, "/")
        dirs[:] = sorted(d for d in dirs if rel + "/" + d not in VENDORED)
        paths += [os.path.join(top, f) for f in names if f.endswith((".c", ".h"))]
    paths.sort()
    if len(paths) < MIN_SOURCES:
        sys.exit("check-api-lint: only %d sources under %s" % (len(paths), root))
    files, raws = {}, {}
    for p in paths:
        rel = os.path.relpath(p, root).replace(os.sep, "/")
        with open(p, encoding="utf-8", errors="surrogateescape") as f:
            raws[rel] = f.read()
        files[rel] = strip_comments(raws[rel])
    found = {rule: [] for rule in RULES}
    types = collect_types(files.values())
    for path, code in files.items():
        for line, key, msg in check_ctype(path, code, types):
            found["ctype"].append((path, line, key, msg))
    found["macro"] = list(check_macros(files, types))
    found["check-result"] = list(check_result(files))
    others = {}
    for d in USERS:
        for top, _, names in os.walk(os.path.join(root, d)):
            for f in sorted(names):
                if f.endswith(".c"):
                    with open(
                        os.path.join(top, f), encoding="utf-8", errors="surrogateescape"
                    ) as fh:
                        others[os.path.join(top, f)] = strip_comments(fh.read())
    found["local"] = list(check_local(files, others))
    found["owned"] = list(check_owned(files))
    found["ring"] = list(check_ring(files))
    for path, code in files.items():
        for line, key, msg in check_span(path, raws[path], code):
            found["span"].append((path, line, key, msg))
    sinks = byte_sinks(files)
    for path, code in files.items():
        for line, key, msg in check_pair(code, sinks):
            found["pair"].append((path, line, key, msg))
    for path, code in files.items():
        for line, key, msg in check_libc(path, code):
            found["libc"].append((path, line, key, msg))
        for line, key, msg in check_table(code):
            found["table"].append((path, line, key, msg))
    return found, raws


def block_comments(raw):
    """Yield (start, end) of each /* */ comment, skipping literals as C does."""
    i, n = 0, len(raw)
    while i < n:
        if raw.startswith("/*", i):
            j = raw.find("*/", i + 2)
            j = n if j < 0 else j + 2
            yield i, j
            i = j
        elif raw.startswith("//", i):
            while i < n and raw[i] != "\n":
                i += 2 if raw.startswith("\\\n", i) else 1
        elif raw[i] in "\"'":
            # An escape, a backslash-newline included, never ends the literal.
            q, i = raw[i], i + 1
            while i < n and raw[i] not in (q, "\n"):
                i += 2 if raw[i] == "\\" else 1
            i += 1
        else:
            i += 1


def annotation_tags(text):
    """Split "(a, b): reason" into ([a, b], reason), or None for a bare "ok:"."""
    if not text.startswith("("):
        return None, text[1:] if text.startswith(":") else None
    depth = 0
    for k, c in enumerate(text):
        depth += {"(": 1, ")": -1}.get(c, 0)
        if depth == 0:
            tags, depth, cut = [], 0, 1
            for m, d in enumerate(text[1:k], 1):
                depth += {"(": 1, ")": -1}.get(d, 0)
                if d == "," and depth == 0:
                    tags.append(text[cut:m].strip())
                    cut = m + 1
            tags.append(text[cut:k].strip())
            rest = text[k + 1 :].lstrip()
            return tags, rest[1:] if rest.startswith(":") else None
    return None, None


def annotations(raw):
    """Yield (line, target line, rule, subject, tags, reason) per api-lint
    comment; rule is None when malformed, tags None for a bare "ok:"."""
    for start, end in block_comments(raw):
        m = ANNOTATION.match(raw, start, end)
        if m is None:
            continue
        line = raw.count("\n", 0, start) + 1
        last = raw.count("\n", 0, end) + 1
        bol = raw.rfind("\n", 0, start) + 1
        eol = raw.find("\n", end)
        eol = len(raw) if eol < 0 else eol
        # Code beside the comment means it keeps that line, else the one below.
        if raw[end:eol].strip():
            target = last
        elif raw[bol:start].strip():
            target = line
        else:
            target = last + 1
        body = ANNOTATION_RULE.match(m.group(1))
        tags = reason = None
        if body is not None:
            tags, reason = annotation_tags(m.group(1)[body.end() :])
        if reason is None:
            yield line, target, None, None, None, ""
        else:
            yield line, target, body.group(1), body.group(2), tags, reason


def split_key(key):
    """Split a finding's key into its subject and the tag an annotation names
    for its problem, None when the key is the subject alone."""
    if ": " not in key:
        return key, None
    subject, part = key.split(": ", 1)
    m = re.fullmatch(r"evaluates (\w+) twice|uses free name (\w+)", part)
    return subject, (m.group(1) or m.group(2)) if m else part


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--root", default=os.path.dirname(here), help="tree to scan")
    args = ap.parse_args()

    found, raws = scan(args.root)
    status = 0
    at = collections.defaultdict(list)
    for rule in RULES:
        for f in found[rule]:
            at[rule, f[0], f[1]].append(f)
    covered = collections.Counter()
    seen = set()
    for path, raw in sorted(raws.items()):
        for line, target, rule, subject, tags, reason in annotations(raw):
            where = "%s:%d: api-lint annotation" % (path, line)
            here = [f for f in at[rule, path, target] if split_key(f[2])[0] == subject]
            have = {split_key(f[2])[1] for f in here}
            if rule not in RULES:
                print("%s: write <rule> <subject> ok(<tags>): <reason>" % where)
            elif rule in NO_ANNOTATION:
                print("%s: the %s rule takes no annotation" % (where, rule))
            elif len(reason.split()) < MIN_REASON_WORDS:
                print("%s: %s: give the reason the case is kept" % (where, rule))
            elif tags is not None and len(set(tags)) < len(tags):
                print("%s: %s: a tag is named twice" % (where, rule))
            elif (rule, path, target, subject) in seen:
                print("%s: %s: %s is already annotated" % (where, rule, subject))
            elif not here:
                print(
                    "%s: %s: line %d does not flag %s, delete it"
                    % (where, rule, target, subject)
                )
            elif (tags is None) != (have == {None}):
                print(
                    "%s: %s: write %s ok%s:"
                    % (
                        where,
                        rule,
                        subject,
                        "" if have == {None} else "(%s)" % ", ".join(sorted(have)),
                    )
                )
            else:
                seen.add((rule, path, target, subject))
                gone = sorted(set(tags or ()) - have)
                for tag in gone:
                    print("%s: %s: %s no longer fires, delete it" % (where, rule, tag))
                status = 1 if gone else status
                # Each name keeps one finding, so a repeat on the line still fails.
                for tag in set(tags) if tags is not None else {None}:
                    for f in here:
                        if split_key(f[2])[1] == tag:
                            covered[rule, f] += 1
                            break
                continue
            seen.add((rule, path, target, subject))
            status = 1
    for rule in RULES:
        for f in found[rule]:
            if covered[rule, f] > 0:
                covered[rule, f] -= 1
            else:
                print("%s:%d: %s: violation: %s" % (f[0], f[1], rule, f[3]))
                status = 1
    return status


if __name__ == "__main__":
    sys.exit(main())
