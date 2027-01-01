#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

import os
import re
import sys

COMMENT = re.compile(r'^\s*(/\*|\*|//|#|;|--)')
MARKER = re.compile(r'^\s*(/\*+|\*+(?!/)|//+|#+|;+|--)\s?')
HOLDER = re.compile(r'(?i)^\s*(copyright\s*(\(c\)|©|\d|by\b)|(?:\(c\)|©)\s*\d)')
TERMS = re.compile(r'(?i)permission|redistribution|licen[cs]e')

def terms(text):
    if 'SPDX-License-Identifier' in text:
        return None
    start = None
    in_block = False
    pos = 0
    for line in text.splitlines(True):
        if re.search(r'(?i)copyright', line) or (
            (in_block or COMMENT.match(line)) and HOLDER.match(MARKER.sub('', line))
        ):
            start = pos
            break
        opened = line.rfind('/*')
        closed = line.rfind('*/')
        if opened >= 0 and closed < opened:
            in_block = True
        elif closed >= 0:
            in_block = False
        pos += len(line)
    if start is None:
        return None
    line_end = text.find('\n', start)
    first_line = text[start:] if line_end < 0 else text[start:line_end]
    in_block = in_block or first_line.lstrip().startswith('/*')
    lines = []
    for line in text[start:].splitlines():
        if not in_block and not COMMENT.match(line):
            break
        end = line.find('*/') if in_block else -1
        if end != -1:
            line = line[:end + 2]
        lines.append(MARKER.sub('', re.sub(r'\s*\*+/\s*$', '', line)).rstrip())
        if end != -1:
            break
    rest, notice = [], False
    for line in lines:
        notice = bool(HOLDER.match(line)) or (
            notice and bool(line.strip()) and not TERMS.search(line))
        if not notice:
            rest.append(line)
    rest = '\n'.join(rest)
    if not TERMS.search(rest):
        return None
    return '\n'.join(lines).strip('\n'), ' '.join(rest.split()).lower()

def main():
    root = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else None
    seen = {}
    for path in sys.stdin.read().split('\n'):
        if not path:
            continue
        try:
            with open(path, encoding='utf-8', errors='replace') as f:
                found = terms(f.read(40000))
        except OSError:
            continue
        if found:
            seen.setdefault(found[1], [found[0], []])[1].append(path)
    for body, paths in seen.values():
        more = ' and %d more' % (len(paths) - 1) if len(paths) > 1 else ''
        shown = (os.path.relpath(os.path.abspath(paths[0]), root) if root else paths[0]).replace(os.sep, '/')
        if not root:
            shown = re.sub(r'^(?:mesa/|.*?/mesa/)', '', shown)
        print('--- %s%s' % (shown, more))
        print(body)
        print()

if __name__ == '__main__':
    main()
