#!/usr/bin/env python3
"""Rewrite UE_LOG and UE_CLOG calls in both plugins as O3D_LOG and O3D_CLOG.

UE 6 deprecates UE_LOG and UE_CLOG for UE_LOGF and UE_CLOGF, which take a
UTF-8 format string; UE 5.7 has neither. O3D_LOG and O3D_CLOG
(Open3DShared/Public/O3DEngineCompat.h) map to UE_LOGF/UE_CLOGF from UE 5.8
and to UE_LOG/UE_CLOG with TEXT(Format) on 5.7. Their format string is a
plain "..." literal in which every string conversion names its width: %ls for
a TCHAR* argument and %hs for a char* argument. A bare %s would mean TCHAR*
to UE_LOG and char* to UE_LOGF.

For each call the script
  - renames the macro (UE_LOG -> O3D_LOG, UE_CLOG -> O3D_CLOG);
  - replaces each TEXT("...") of the format argument with "...";
  - rewrites the conversions in the format: %s -> %ls and %S -> %hs (flags,
    width and precision are kept; %ls, %hs and every non-string conversion
    stay as they are). The plugins build with format-string validation
    (UBT's bValidateFormatStrings, on from BuildSettingsVersion.V5), so a %s
    argument already is a TCHAR pointer and a %S or %hs argument a char
    pointer;
  - adds #include "O3DEngineCompat.h" to a file it changes when the file
    does not include it already.
Every other character of the file stays as it is.

A call is left alone and reported when the script cannot convert it safely:
a format that is not one or more TEXT("...") literals, a literal with
non-ASCII characters or \\u, \\U or \\x escapes (their narrow encoding depends
on the compiler's source and execution character sets), a %c conversion (a
TCHAR argument would be cut to one byte by UE_LOGF), a %n or unknown
conversion, or a number of arguments that does not match the conversions.

Files: the .h, .cpp and .inl files git tracks under Source/ of
ProjectSandbox/Plugins/Open3DBroadcast and Open3DBroadcastWebRTC, except
anything under a ThirdParty/ directory, generated files and O3DEngineCompat.h. The result is
the same for the same input, and a second run changes nothing.

Python 3.8 or later, standard library only. Exit codes: 0 nothing was left
for manual handling (with --check: no file would change either); 1 a call
was left for manual handling (with --check: also when a file would change);
2 bad input.
"""

import argparse
import os
import re
import subprocess
import sys

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DEFAULT_PLUGIN_DIRS = [
    os.path.join(REPO_ROOT, "ProjectSandbox", "Plugins", "Open3DBroadcast"),
    os.path.join(REPO_ROOT, "ProjectSandbox", "Plugins", "Open3DBroadcastWebRTC"),
]
EXTENSIONS = (".h", ".cpp", ".inl")
GENERATED_SUFFIXES = (".generated.h", "_generated.h", ".gen.cpp")
COMPAT_HEADER = "O3DEngineCompat.h"
INCLUDE_LINE = '#include "O3DEngineCompat.h"'

MACROS = {"UE_LOG": ("O3D_LOG", 2), "UE_CLOG": ("O3D_CLOG", 3)}
CALL_RE = re.compile(r"\b(UE_LOG|UE_CLOG)\s*\(")
IDENT_CHAR = re.compile(r"[A-Za-z0-9_]")

# printf conversion as UE's validator (String/FormatStringSan.h) and printf accept it.
SPEC_RE = re.compile(
    r"%(?P<flags>[-+ #0]*)(?P<width>\*|\d+)?(?:\.(?P<prec>\*|\d+))?"
    r"(?P<len>hh|ll|I64|h|l|z)?(?P<conv>[diuxXfeEgGcspS%n])?"
)


class Manual(Exception):
    """A call the script will not rewrite."""


def skip_string(text, i):
    """i is at an opening quote; return the index after the closing one."""
    quote = text[i]
    i += 1
    while i < len(text):
        c = text[i]
        if c == "\\":
            i += 2
            continue
        if c == quote:
            return i + 1
        if c == "\n":
            raise Manual("unterminated literal")
        i += 1
    raise Manual("unterminated literal")


def skip_comment(text, i):
    """i is at '/'; return the index after the comment, or i when none starts here."""
    if text.startswith("//", i):
        end = text.find("\n", i)
        return len(text) if end < 0 else end
    if text.startswith("/*", i):
        end = text.find("*/", i + 2)
        return len(text) if end < 0 else end + 2
    return i


def is_raw_string(text, i):
    """True when the quote at i opens a raw string literal (R"(...)")."""
    j = i - 1
    return j >= 0 and text[j] == "R" and (j == 0 or not IDENT_CHAR.match(text[j - 1]) or text[j - 1] in "Lu8U")


def split_call(text, open_paren):
    """Return (argument spans, index after ')') for the call whose '(' is at open_paren."""
    depth = 0
    spans = []
    start = open_paren + 1
    i = open_paren
    while i < len(text):
        c = text[i]
        if c in "\"'":
            if c == '"' and is_raw_string(text, i):
                raise Manual("raw string literal in the call")
            i = skip_string(text, i)
            continue
        if c == "/":
            j = skip_comment(text, i)
            if j != i:
                i = j
                continue
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                spans.append((start, i))
                return spans, i + 1
        elif c == "," and depth == 1:
            spans.append((start, i))
            start = i + 1
        i += 1
    raise Manual("no closing parenthesis")


LITERAL_TOKEN_RE = re.compile(r'TEXT\s*\(\s*("(?:[^"\\\n]|\\.)*"(?:\s*"(?:[^"\\\n]|\\.)*")*)\s*\)')
WS_OR_COMMENT_RE = re.compile(r"(?:\s+|//[^\n]*|/\*.*?\*/)+", re.S)


def convert_format(arg):
    """Rewrite one format argument; return (new text, number of arguments it takes)."""
    pieces = []
    literals = []
    pos = 0
    while pos < len(arg):
        m = WS_OR_COMMENT_RE.match(arg, pos)
        if m:
            pieces.append(m.group(0))
            pos = m.end()
            continue
        m = LITERAL_TOKEN_RE.match(arg, pos)
        if not m:
            raise Manual("format is not a sequence of TEXT(\"...\") literals: %s" % " ".join(arg.split()))
        for part in re.finditer(r'"(?:[^"\\\n]|\\.)*"|\s+', m.group(1)):
            if part.group(0).startswith('"'):
                literals.append(len(pieces))
            pieces.append(part.group(0))
        pos = m.end()
    if not literals:
        raise Manual("format has no TEXT(\"...\") literal")

    body = "".join(pieces[k][1:-1] for k in literals)
    if re.search(r"[^\x00-\x7f]", body) or re.search(r"\\[uUx]", body):
        raise Manual("format literal has non-ASCII characters or \\u, \\U or \\x escapes")
    # A conversion split across adjacent literals would be checked against the wrong text.
    for k in literals:
        inner = pieces[k][1:-1]
        stripped = re.sub(r"%%", "", inner)
        if stripped.endswith("%") or re.search(r"%[-+ #0-9.*hlIz]*$", stripped):
            raise Manual("a conversion spans two literals")

    arg_count = 0
    for k in literals:
        inner = pieces[k][1:-1]
        out = []
        last = 0
        for m in SPEC_RE.finditer(inner):
            conv = m.group("conv")
            length = m.group("len") or ""
            if conv is None:
                raise Manual("unknown conversion %r" % inner[m.start():m.start() + 4])
            if conv == "%":
                if m.group(0) != "%%":
                    raise Manual("unexpected %%%% form %r" % m.group(0))
                continue
            if conv == "n":
                raise Manual("%n conversion")
            if conv == "c":
                raise Manual("%c conversion: a TCHAR argument would be cut to one byte by UE_LOGF")
            for part in (m.group("width"), m.group("prec")):
                if part == "*":
                    arg_count += 1
            arg_count += 1
            if conv in "sS":
                if conv == "s" and length == "":
                    new_len = "l"
                elif conv == "S" and length == "":
                    new_len, conv = "h", "s"
                elif conv == "s" and length in ("l", "h"):
                    new_len = length
                else:
                    raise Manual("unexpected string conversion %r" % m.group(0))
                out.append(inner[last:m.start()])
                out.append("%" + m.group("flags") + (m.group("width") or "")
                           + ("." + m.group("prec") if m.group("prec") is not None else "")
                           + new_len + conv)
                last = m.end()
        out.append(inner[last:])
        pieces[k] = '"' + "".join(out) + '"'
    return "".join(pieces), arg_count


def line_of(text, index):
    return text.count("\n", 0, index) + 1


def convert_text(text):
    """Return (new text, number converted, list of (line, reason))."""
    out = []
    manual = []
    converted = 0
    i = 0
    last = 0
    while i < len(text):
        c = text[i]
        if c in "\"'":
            if c == '"' and is_raw_string(text, i):
                end = text.find(')' + text[i + 1:text.index("(", i)] + '"', i)
                i = len(text) if end < 0 else end + 1
                continue
            try:
                i = skip_string(text, i)
            except Manual:
                i += 1
            continue
        if c == "/":
            j = skip_comment(text, i)
            if j != i:
                i = j
                continue
        m = CALL_RE.match(text, i)
        if m and (i == 0 or not IDENT_CHAR.match(text[i - 1])):
            name = m.group(1)
            open_paren = m.end() - 1
            try:
                spans, end = split_call(text, open_paren)
                new_name, fmt_index = MACROS[name]
                if len(spans) <= fmt_index:
                    raise Manual("too few arguments")
                fmt_start, fmt_end = spans[fmt_index]
                new_fmt, needed = convert_format(text[fmt_start:fmt_end])
                given = len(spans) - fmt_index - 1
                if given != needed:
                    raise Manual("format takes %d argument(s), call passes %d" % (needed, given))
            except Manual as err:
                manual.append((line_of(text, i), str(err)))
                i = m.end()
                continue
            out.append(text[last:i])
            out.append(new_name + text[m.end(1):fmt_start] + new_fmt + text[fmt_end:end])
            last = end
            i = end
            converted += 1
            continue
        i += 1
    out.append(text[last:])
    return "".join(out), converted, manual


INCLUDE_RE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*["<]([^">]+)[">]')


def add_include(text):
    """Append INCLUDE_LINE to the file's first block of #include lines, unless it is there.

    The block starts at the first #include and runs over #include, blank and // comment
    lines, so the new line lands under the same #if as the file's other includes.
    """
    lines = text.splitlines(keepends=True)
    if any((m := INCLUDE_RE.match(line)) and os.path.basename(m.group(1)) == COMPAT_HEADER for line in lines):
        return text
    first = next((n for n, line in enumerate(lines) if INCLUDE_RE.match(line)), None)
    if first is None:
        raise Manual("no #include to put %s after" % INCLUDE_LINE)
    last = first
    for n in range(first, len(lines)):
        stripped = lines[n].strip()
        if INCLUDE_RE.match(lines[n]):
            last = n
        elif stripped and not stripped.startswith("//"):
            break
    newline = "\r\n" if lines[last].endswith("\r\n") else "\n"
    if not lines[last].endswith("\n"):
        lines[last] += newline
    lines.insert(last + 1, INCLUDE_LINE + newline)
    return "".join(lines)


def tracked_files(plugin_dirs):
    files = []
    for plugin in plugin_dirs:
        source = os.path.join(plugin, "Source")
        try:
            listed = subprocess.run(["git", "ls-files", "-z", "--", source], cwd=REPO_ROOT,
                                    check=True, capture_output=True).stdout
        except (OSError, subprocess.CalledProcessError) as err:
            print("error: git ls-files failed: %s" % err, file=sys.stderr)
            sys.exit(2)
        for rel in listed.decode("utf-8").split("\0"):
            if not rel or not rel.endswith(EXTENSIONS) or rel.endswith(GENERATED_SUFFIXES):
                continue
            # The compat header implements O3D_LOG with UE_LOG for UE 5.7.
            if "ThirdParty" in rel.split("/") or os.path.basename(rel) == COMPAT_HEADER:
                continue
            files.append(rel)
    return sorted(files)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--check", action="store_true", help="change nothing; exit 1 when a file would change")
    parser.add_argument("--plugin-dir", action="append", help="plugin folder to convert (repeatable)")
    args = parser.parse_args()
    plugin_dirs = [os.path.abspath(p) for p in args.plugin_dir] if args.plugin_dir else DEFAULT_PLUGIN_DIRS

    total = 0
    manual_total = []
    changed = []
    per_module = {}
    for rel in tracked_files(plugin_dirs):
        path = os.path.join(REPO_ROOT, rel)
        with open(path, "rb") as f:
            raw = f.read()
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError:
            print("error: %s is not UTF-8" % rel, file=sys.stderr)
            return 2
        new_text, converted, manual = convert_text(text)
        for line, reason in manual:
            manual_total.append("%s:%d: %s" % (rel, line, reason))
        if converted:
            try:
                new_text = add_include(new_text)
            except Manual as err:
                manual_total.append("%s: %s" % (rel, err))
                continue
            parts = rel.split("/")
            module = "/".join(parts[2:3] + parts[4:5])
            per_module[module] = per_module.get(module, 0) + converted
            total += converted
        if new_text != text:
            changed.append(rel)
            if not args.check:
                with open(path, "wb") as f:
                    f.write(new_text.encode("utf-8"))

    for module in sorted(per_module):
        print("%5d  %s" % (per_module[module], module))
    print("%5d  calls %s in %d file(s)" % (total, "to convert" if args.check else "converted", len(changed)))
    for entry in manual_total:
        print("manual: " + entry)
    if args.check:
        return 1 if changed or manual_total else 0
    return 1 if manual_total else 0


if __name__ == "__main__":
    sys.exit(main())
