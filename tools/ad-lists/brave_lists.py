# SPDX-FileCopyrightText: 2019 The Brave Authors
# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: MPL-2.0
"""Makes a list of the catalog from its sources as Brave does it.

After preprocess() in lib/adBlockRustUtils.js and removeIncompatibleRules(),
enforceBraveDirectives() and generatePlaintextListFromLists() in
scripts/generateAdBlockRustDataFiles.js of brave/brave-core-crx-packager
bdbb4aad919ddadd3037c3d933a396c247b4b217. The result is meant to be the same,
byte for byte, so this keeps what looks odd there.
"""
import re

# What String.trim() and char::is_whitespace() take for a space. str.strip() has
# more of them.
SPACES = '\t\n\v\f\r \xa0\u1680' + ''.join(map(chr, range(0x2000, 0x200b))) + '\u2028\u2029\u202f\u205f\u3000'
JS_SPACES = SPACES + '\ufeff'
RUST_SPACES = SPACES + '\x85'

# Whether !#if NAME holds in Brave. For anything else, such as env_mobile, both
# sides stay.
CONDITIONS = {
    'ext_ublock': True, 'ext_devbuild': False, 'env_devbuild': False, 'env_chromium': True,
    'env_edge': False, 'env_firefox': False, 'env_legacy': False, 'env_safari': False,
    'cap_html_filtering': False, 'cap_user_stylesheet': True, 'false': False, 'ext_abp': False,
    'adguard': False, 'adguard_app_android': False, 'adguard_app_ios': False,
    'adguard_app_mac': False, 'adguard_app_windows': False, 'adguard_ext_android_cb': False,
    'adguard_ext_chromium': True, 'adguard_ext_edge': False, 'adguard_ext_firefox': False,
    'adguard_ext_opera': True, 'adguard_ext_safari': False,
}


class BrokenList(RuntimeError):
    """Brave does not publish such a list, either."""


def evaluate_conditions(lines, title):
    """The lines that are for Brave, without the !#if, !#else and !#endif."""
    kept, nested = [], []  # Of each !#if around a line: True, False, or None for unknown.
    for line in lines:
        directive = line.strip(JS_SPACES)
        dropped = bool(nested) and nested[-1] is False
        condition = re.fullmatch(r'!#if (!?)(.*)', directive)
        if condition:
            holds = CONDITIONS.get(condition[2])
            if dropped:
                holds = False
            elif holds is not None and condition[1]:
                holds = not holds
            nested.append(holds)
        elif directive in ('!#else', '!#endif'):
            if not nested:
                raise BrokenList(f'{title}: {directive} without !#if')
            holds = nested.pop()
            if directive == '!#else':
                # Also for an !#if inside of a part that is dropped.
                nested.append(None if holds is None else not holds)
        elif not dropped:
            kept.append(line)
    if nested:
        raise BrokenList(f'{title}: !#if without !#endif')
    return kept


def next_separator(text, separator):
    """The index of the next separator without a backslash, None without one. It is
    the length of |text| if that ends with one that has a backslash, or is empty."""
    end = 0
    while end < len(text):
        found = text.find(separator, end)
        if found < 0:
            return None
        before = text[end:found]
        if (len(before) - len(before.rstrip('\\'))) % 2 == 0:
            return found
        end = found + 1
    return end


def crashes_old_engines(rule):
    """Whether adblock-rust 0.8.3 to 0.8.6 read past the end of the arguments of a
    script. Brave keeps such rules out of its lists for the browsers that have it."""
    _, script, arguments = rule.partition('#+js(')
    if not script or not arguments.endswith(')'):
        return False
    arguments = arguments[:-1]
    if not arguments.strip(RUST_SPACES):
        return False
    while arguments:
        arguments = arguments.lstrip(RUST_SPACES) or arguments
        quote = arguments[0] if arguments[0] in '"\'`' else None
        if quote:
            arguments = arguments[1:]
        end = next_separator(arguments, quote or ',')
        if end is None:
            return False
        if end >= len(arguments):
            return True
        arguments = arguments[end + 1:]
        if quote:
            arguments = arguments.lstrip(RUST_SPACES) or arguments
            if not arguments.startswith(','):
                return False
            arguments = arguments[1:]
    return False


def is_readable(line):
    rule = line.strip(JS_SPACES)
    return not crashes_old_engines(rule) and not rule.startswith(r'/^dizipal\d+\.com$/##')


def may_use_brave_scripts(title):
    return title.startswith('Brave ') or title == 'Experimental ad blocker'


def filter_source(raw, title):
    """What Brave takes of the source |raw| of a list."""
    lines = evaluate_conditions(raw.decode('utf-8-sig').split('\n'), title)
    lines = [line for line in lines if is_readable(line)]
    if not may_use_brave_scripts(title):
        lines = [line for line in lines if '+js(brave-' not in line]
    return '\n'.join(lines)


def assemble(sources):
    """The list made from |sources|, pairs of a title and the bytes."""
    return '\n'.join(filter_source(raw, title) for title, raw in sources).encode()
