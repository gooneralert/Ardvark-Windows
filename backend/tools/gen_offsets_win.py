#!/usr/bin/env python3
"""Regenerate src/update/offsets-win.hpp from a dumper/dumper offsets.h dump.

Usage: gen_offsets_win.py <path/to/offsets.h> [target offsets-win.hpp]

Every raw dump is kept in src/update/windows-dumps/ (one file per dump date)
and the header is merged from all of them: for each name the value with the
most dump votes wins, and a tie keeps the value the header already has (so a
changed value needs more dumps than the old one). Names only older dumps emit
are taken from the newest dump that has them ("// from dump <date>"). Every
numeric entry a dump emits wins over names that were marked unavailable or
carried over before. Names no dump emits keep the value from the previous
header ("carried over - verify"), or stay "unavailable on Windows" when their
value is 0. Mac-only names are mapped onto their Windows equivalents. A raw
copy of the newest dump is also stored next to the header as windows-dump.h.
"""
import os
import re
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_HEADER = os.path.normpath(os.path.join(HERE, '..', 'src', 'update', 'offsets-win.hpp'))

# mac source name -> Windows equivalent already in the dump
ALIASES = {
    'BasePart::Color': 'BasePart::Color3',
    'BasePart::ReadableTransparency': 'BasePart::Transparency',
    'Humanoid::RootPart': 'Humanoid::HumanoidRootPart',
    'IntValue::Value': 'Value::Value',
    'ObjectValue::Value': 'Value::Value',
    'WorldRoot::FunctionPointerOffset': 'WorldRoot::RaycastBoundFn',
    'Humanoid::State': 'Humanoid::HumanoidState',
}
# layout facts rather than dump values
FIXED = {
    'Misc::StringLength': ('0x10', 'Windows layout'),
    'Misc::StringFlag': ('0x0', 'Windows layout'),
    'Primitive::CFrame': ('0xb0', 'mapped: CFrame block = rotation (0xb0, 9 floats) + position (0xd4)'),
}
# Names whose value depends on the game state rather than on the Roblox
# version. FakeDataModel::Pointer: the home-menu DataModel ("LuaApp") stays in
# memory next to the loaded game, so dumps from the menu vote for the menu
# slot; the newest dump (normally taken in a game) has the game slot.
PREFER_NEWEST = {
    'FakeDataModel::Pointer',
}
BT_RTTI = [
    ('Hammer', ['.?AVHammerTool@RBX@@', '.?AVHammerTool@@']),
    ('Grab', ['.?AVGrabTool@RBX@@', '.?AVGrabTool@@', '.?AVDragTool@RBX@@', '.?AVDragTool@@']),
    ('Clone', ['.?AVCloneTool@RBX@@', '.?AVCloneTool@@']),
]

NAME_RE = re.compile(r'namespace\s+([\w:]+)\s*\{')
CONSTEXPR_RE = re.compile(r'(?:inline\s+)?constexpr\s+[\w:<>]+\s+(\w+)\s*=\s*([^;]+);')
NUMBER_RE = re.compile(r'-?(?:0[xX][0-9a-fA-F]+|\d+)[uUlL]*')


def enclosed(text, start):
    """Return (body, end) of the brace block opened at text[start - 1] == '{'."""
    depth = 1
    i = start
    while i < len(text) and depth:
        if text[i] == '{':
            depth += 1
        elif text[i] == '}':
            depth -= 1
        i += 1
    return text[start:i - 1], i


def remove_namespace_blocks(body):
    out = []
    pos = 0
    for m in NAME_RE.finditer(body):
        if m.start() < pos:
            continue
        out.append(body[pos:m.start()])
        _, pos = enclosed(body, m.end())
    out.append(body[pos:])
    return ''.join(out)


def parse_namespaces(text):
    """Parse every `namespace name { ... }` block (name may be `A::B`)."""
    out = {}
    for m in NAME_RE.finditer(text):
        body, _ = enclosed(text, m.end())
        body = remove_namespace_blocks(body)
        for v in CONSTEXPR_RE.finditer(body):
            val = v.group(2).strip()
            if NUMBER_RE.fullmatch(val):
                out[m.group(1) + '::' + v.group(1)] = val
    return out


def parse_dump(path):
    raw = open(path, encoding='utf-8-sig', errors='ignore').read()
    meta = {}
    for key in ('Dump Date', 'Roblox Version'):
        mm = re.search(r'%s\s*:\s*(.+)' % key, raw)
        if mm:
            meta[key] = mm.group(1).strip()
    text = re.sub(r'/\*.*?\*/', '', raw, flags=re.S)
    text = re.sub(r'//[^\n]*', '', text)
    m = re.search(r'^\s*namespace\s+Offsets\s*\{', text, flags=re.M)
    if m:
        text, _ = enclosed(text, m.end())
    return parse_namespaces(text), meta


def parse_header(path):
    vals, notes = {}, {}
    ns = None
    if not os.path.exists(path):
        return vals, notes
    for line in open(path, encoding='utf-8-sig', errors='ignore'):
        m = re.match(r'\s*namespace\s+([\w:]+)\s*\{', line)
        if m:
            ns = m.group(1)
            continue
        m = re.match(r'\s*inline constexpr uintptr_t (\w+) = ([^;]+);(?:\s*//\s*(.*))?', line)
        if m and ns:
            vals[ns + '::' + m.group(1)] = m.group(2).strip()
            notes[ns + '::' + m.group(1)] = (m.group(3) or '').strip()
    return vals, notes


def load_history(dumps_dir, dump_path, meta, cur):
    """Store the new dump in dumps_dir (by date); return [(date, entries)] newest first."""
    os.makedirs(dumps_dir, exist_ok=True)
    stamp = re.sub(r'[^0-9]', '', meta.get('Dump Date', '') or '') or 'unknown'
    target = os.path.join(dumps_dir, 'dump-%s.h' % stamp)
    if os.path.abspath(dump_path) != os.path.abspath(target):
        shutil.copyfile(dump_path, target)
    new_date = meta.get('Dump Date') or os.path.basename(target)
    out = []
    for fn in sorted(os.listdir(dumps_dir)):
        if not fn.endswith('.h'):
            continue
        path = os.path.join(dumps_dir, fn)
        if os.path.abspath(path) == os.path.abspath(target):
            out.append((new_date, cur))
            continue
        entries, dm = parse_dump(path)
        if entries:
            out.append((dm.get('Dump Date') or fn, entries))
    if not any(entries is cur for _, entries in out):
        out.append((new_date, cur))  # incoming dump was not stored in the folder
    out.sort(key=lambda item: item[0], reverse=True)
    return out


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    dump_path = sys.argv[1]
    header_path = sys.argv[2] if len(sys.argv) > 2 else DEFAULT_HEADER
    cur, meta = parse_dump(dump_path)
    prev_header, notes = parse_header(header_path)

    update_dir = os.path.dirname(os.path.abspath(header_path))
    dumps_dir = os.path.join(update_dir, 'windows-dumps')
    sources = load_history(dumps_dir, dump_path, meta, cur)
    dump_copy = os.path.join(update_dir, 'windows-dump.h')
    if os.path.abspath(dump_path) != os.path.abspath(dump_copy):
        shutil.copyfile(dump_path, dump_copy)

    newer_date = sources[0][0]  # newest dump in the history folder

    def numeric(text):
        return int(text, 0) if text and NUMBER_RE.fullmatch(text) else None

    names, seen = [], set()
    for _, entries in sources:
        for k in entries:
            if k not in seen:
                seen.add(k)
                names.append(k)

    merged = {}  # name -> (value, note)
    for k in names:
        obs = [(date, entries[k]) for date, entries in sources if k in entries]
        counts, text = {}, {}
        for _, val in obs:
            n = numeric(val)
            counts[n] = counts.get(n, 0) + 1
            text.setdefault(n, val)
        chosen = obs[0][1]
        note = ''
        if len(counts) > 1:
            if k not in PREFER_NEWEST:
                top = max(counts.values())
                old = prev_header.get(k)
                old_n = numeric(old)
                if old_n in counts and counts[old_n] == top:
                    chosen = old  # ties keep the value the header already has
                else:
                    for _, val in obs:
                        if counts[numeric(val)] == top:
                            chosen = val  # newest dump among the majority values
                            break
            votes = ', '.join('%s x%d' % (text[n], c) for n, c in sorted(counts.items()))
            note = 'dump votes: %s -> %s - verify' % (votes, chosen)
        if k not in sources[0][1]:
            note = 'from dump %s' % obs[0][0] + ('; ' + note if note else '')
        if numeric(chosen) == 0:
            note = (note + '; ' if note else '') + 'dump value is 0 - verify'
        merged[k] = (chosen, note)

    data = {}  # name -> (value, note)
    for k, (val, note) in merged.items():
        data[k] = (val, note)
    for k, v in prev_header.items():
        if k in data:
            continue
        if 'unavailable on Windows' in notes.get(k, '') or v in ('0x0', '0'):
            data[k] = ('0x0', 'unavailable on Windows')
        else:
            data[k] = (v, 'carried over - verify')
    for k, src in ALIASES.items():
        if k not in merged and src in data:
            data[k] = (data[src][0], 'mapped from ' + src)
    for k, (val, note) in FIXED.items():
        if k not in merged:
            data[k] = (val, note)

    by_ns = {}
    for k, (val, note) in data.items():
        ns, name = k.rsplit('::', 1)
        by_ns.setdefault(ns, []).append((name, val, note))

    from_dump = sum(1 for k in data if k in merged)
    carried = sum(1 for _, note in data.values() if note == 'carried over - verify')
    zero = sum(1 for val, _ in data.values() if NUMBER_RE.fullmatch(val) and int(val, 0) == 0)
    dates = [d for d, _ in sources]
    history = '%d dumps (%s .. %s)' % (len(dates), dates[-1], dates[0])
    lines = ['/* ==============================================================',
             ' *  ardvark-win Windows offsets (x64)',
             ' *  Generated by tools/gen_offsets_win.py from windows-dumps/*.h.',
             ' *  Dump        : %s' % newer_date,
             ' *  History     : %s' % history,
             ' *  Roblox      : %s' % meta.get('Roblox Version', 'unknown'),
             ' *  From dump   : %d current entries.' % from_dump,
             ' *  Carried over: %d entries no dump emitted keep the old value (verify).' % carried,
             ' *  Zero        : %d entries are 0 (not available on Windows, see PORTING.md).' % zero,
             ' * ============================================================== */',
             '#pragma once', '', '#include <cstdint>', '', 'namespace Offsets {',
             '    inline constexpr const char* ClientVersion = "%s";' % meta.get('Roblox Version', 'unknown'), '']
    for ns in sorted(by_ns):
        lines.append('    namespace %s {' % ns)
        for name, val, note in sorted(by_ns[ns]):
            lines.append('        inline constexpr uintptr_t %s = %s;%s' % (name, val, (' // ' + note) if note else ''))
        lines.append('    }')
        lines.append('')
    lines.append('    namespace BtoolsRtti {')
    for name, names in BT_RTTI:
        lines.append('        inline constexpr const char* %s[] = { %s, nullptr };' % (name, ', '.join('"%s"' % n for n in names)))
    lines.append('    }')
    lines.append('}')
    lines.append('')
    open(header_path, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines))
    print('wrote %s: %d namespaces, %d entries (%d from dump, %d carried over, %d zero; %s)' % (
        header_path, len(by_ns), len(data), from_dump, carried, zero, history))
    return 0


if __name__ == '__main__':
    sys.exit(main())
