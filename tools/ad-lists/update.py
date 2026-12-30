#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Makes lists/ from the commits and hashes in pins.json.

It fetches everything first, refuses what it does not know, and only then changes
lists/. The same pins always give the same files. See docs/DEVELOPMENT.md.
"""
import argparse
import base64
import collections
from concurrent.futures import ThreadPoolExecutor
import difflib
import hashlib
from html.parser import HTMLParser
import json
from pathlib import Path
import re
import sys
import tomllib
import urllib.request

import brave_lists
import ublock_resources

ROOT = Path(__file__).resolve().parents[2]
PINS = Path(__file__).with_name('pins.json')
NETWORK_TIMEOUT_SECONDS = 60
AT_ONCE = 8

CATALOG = 'lists/catalog/list_catalog.json'
RESOURCES = 'lists/resources/resources.json'
MIRROR = 'brave/adblock-lists-mirror'
BRAVE = 'brave/adblock-resources'
UBLOCK = 'brave/uBlock'


class Refused(Exception):
    """Something that a person has to look at first."""


def sha256(content):
    return hashlib.sha256(content).hexdigest()


def fetch(url):
    # easylist.to refuses clients that do not say what they are.
    request = urllib.request.Request(url, headers={'User-Agent': 'filter-list-updater'})
    try:
        with urllib.request.urlopen(request, timeout=NETWORK_TIMEOUT_SECONDS) as response:
            return response.read()
    except OSError as error:
        raise Refused(f'{url}: {error}') from error


def fetch_all(urls, get=fetch):
    """The content of each of |urls|."""
    with ThreadPoolExecutor(AT_ONCE) as pool:
        return dict(zip(urls, pool.map(get, urls)))


def file_url(repository, commit, path):
    return f'https://raw.githubusercontent.com/{repository}/{commit}/{path}'


def mirror_path(url):
    """Where Brave's mirror has the list from |url|."""
    return f'lists/{hashlib.md5(url.encode()).hexdigest()}.txt'


def page_text(raw):
    """What a page says, without what changes with every visit."""
    class Text(HTMLParser):
        def __init__(self):
            super().__init__()
            self.hidden = 0
            self.parts = []

        def handle_starttag(self, tag, attributes):
            self.hidden += tag in ('script', 'style')

        def handle_endtag(self, tag):
            self.hidden -= tag in ('script', 'style')

        def handle_data(self, text):
            if not self.hidden:
                self.parts.append(text)

    parser = Text()
    parser.feed(raw.decode())
    return ' '.join(' '.join(parser.parts).split()).encode()


# Fetching what is pinned.

def pinned_files(pins):
    """(url, entry, key) of each file with a hash: the hash is entry[key]."""
    found = []
    for name, repository in pins['repositories'].items():
        for path in repository.get('files', {}):
            found.append((file_url(name, repository['commit'], path), repository['files'], path))
    mirror = pins['repositories'][MIRROR]
    for listed in pins['lists']:
        for source in listed['sources']:
            url = file_url(MIRROR, mirror['commit'], mirror_path(source['url']))
            found.append((url, source, 'sha256'))
    return found


def fetch_pinned(pins, record, get=fetch):
    """The content of each pinned file by its address. With |record|, |pins| gets
    the hashes; without it, they have to be right."""
    files = pinned_files(pins)
    contents = fetch_all([url for url, _, _ in files], get)
    for url, entry, key in files:
        found = sha256(contents[url])
        if record:
            entry[key] = found
        elif found != entry[key]:
            raise Refused(f'{url} is not what was pinned')
    return contents


def check_licenses(pins, get=fetch):
    """Refuses if somebody has changed the terms since a person has read them. These
    hashes are never recorded by themselves."""
    for license_ in pins['licenses']:
        text = get(license_['url'])
        found = sha256(page_text(text) if license_.get('page') else text)
        if found != license_['sha256']:
            raise Refused(f'The license at {license_["url"]} has changed: read it, then record {found}')


# The lists.

def license_line(raw):
    """What the list says of its license at its top, or None."""
    for line in raw.decode('utf-8-sig').splitlines()[:30]:
        found = re.match(r'!\s*licen[cs]e:\s*(\S.*)', line, re.I)
        if found:
            return found[1].strip()
    return None


def choose_entries(catalog, pins):
    """The entries of Brave's catalog that are on by default, without the sources
    that are left out. Refuses any that nobody has looked at."""
    left_out = pins['left_out']['sources']
    known = {listed['component']: [source['url'] for source in listed['sources']]
             for listed in pins['lists']}
    chosen = []
    for entry in catalog:
        if not entry.get('default_enabled'):
            continue
        component = entry['list_text_component']['component_id']
        sources = [source for source in entry['sources'] if source['url'] not in left_out]
        if [source['url'] for source in sources] != known.get(component):
            raise Refused(f'The sources of "{entry["title"]}" ({component}) are not those in pins.json')
        if any(source['format'] != 'Standard' for source in sources):
            raise Refused(f'"{entry["title"]}" has a source in another format')
        chosen.append({**entry, 'sources': sources})
    missing = set(known) - {entry['list_text_component']['component_id'] for entry in chosen}
    if missing:
        raise Refused(f'No longer on by default: {", ".join(sorted(missing))}')
    return chosen


def count_rules(raw):
    return sum(bool(line.strip()) and not line.startswith((b'!', b'[')) for line in raw.split(b'\n'))


def make_lists(chosen, pins, contents):
    """The list.txt of each entry, by its path."""
    commit = pins['repositories'][MIRROR]['commit']
    reviewed = {source['url']: source for listed in pins['lists'] for source in listed['sources']}
    made = {}
    for entry in chosen:
        sources = []
        for source in entry['sources']:
            raw = contents[file_url(MIRROR, commit, mirror_path(source['url']))]
            if license_line(raw) != reviewed[source['url']].get('license_line'):
                raise Refused(f'{source["url"]} names another license: {license_line(raw)}')
            sources.append((source.get('title') or entry['title'], raw))
        text = brave_lists.assemble(sources)
        dropped = count_rules(b'\n'.join(raw for _, raw in sources)) - count_rules(text)
        print(f'{entry["title"]}: {count_rules(text)} rules, {dropped} are not for Brave')
        made[f'lists/components/{entry["list_text_component"]["component_id"]}/list.txt'] = text
    return made


# The scripts and redirects.

def without_left_out(resources, pins):
    names = pins['left_out']['resources']
    missing = set(names) - {resource['name'] for resource in resources}
    if missing:
        raise Refused(f'No longer there, so nothing to leave out: {", ".join(sorted(missing))}')
    return [resource for resource in resources if resource['name'] not in names]


def check_sources(resources, shipped):
    """Refuses a resource of Brave whose source would not go along: the same file, or
    one of consent-rr, whose build puts files together. |shipped| is by path."""
    names = {Path(path).name for path in shipped if path.startswith('resource-sources/consent-rr/src/')}
    for resource in resources:
        source = shipped.get(f'resource-sources/brave/{resource["name"]}')
        is_same = source is not None and base64.b64decode(resource['content']) == source
        if not is_same and resource['name'] not in names:
            raise Refused(f'The source of {resource["name"]} is not in pins.json')
    for path, content in shipped.items():
        if path.startswith('resource-sources/consent-rr/src/'):
            for include in re.findall(rb'^// @include (\S+)', content, re.M):
                where = ublock_resources.resolve(path, include.decode())
                if where not in shipped:
                    raise Refused(f'{path} includes {where}, which is not in pins.json')


def missing_resources(text, known):
    """How many rules of a list want a script or a redirect, and which of these
    are not in |known|, by their number of rules."""
    wanted = {'scripts': [], 'redirects': []}
    for line in text.splitlines():
        if line.startswith('!'):
            continue
        script = re.search(r'##\+js\(\s*([^,)]+)', line)
        if script:
            # As adblock-rust looks for it.
            name = script[1].strip().strip('\'"`')
            wanted['scripts'].append(name if name.endswith('.js') else name + '.js')
        elif '##' not in line and not line.startswith('@@'):
            redirect = re.search(r'[$,]redirect(?:-rule)?=([^,:]+)', line)
            if redirect:
                wanted['redirects'].append(redirect[1].strip())
    return {kind: (len(names), collections.Counter(name for name in names if name not in known))
            for kind, names in wanted.items()}


def check_resources(resources, texts, least_percent):
    """Refuses if too many rules in |texts| have no script or redirect."""
    known = {name for resource in resources for name in [resource['name'], *resource['aliases']]}
    totals = {'scripts': [0, collections.Counter()], 'redirects': [0, collections.Counter()]}
    for text in texts:
        for kind, (count, missing) in missing_resources(text, known).items():
            totals[kind][0] += count
            totals[kind][1] += missing
    for kind, (count, missing) in totals.items():
        lost = sum(missing.values())
        print(f'{count - lost} of {count} rules with {kind} have theirs')
        for name, times in missing.most_common():
            print(f'  missing: {name}, {times} rules')
        if count and 100 * (count - lost) / count < least_percent[kind]:
            raise Refused(f'Too many rules without their {kind}')


def make_resources(pins, contents, shipped):
    """The text of resources.json, from uBlock Origin's files and Brave's."""
    ublock, brave = (pins['repositories'][name] for name in (UBLOCK, BRAVE))

    def read(path):
        if path not in ublock['files']:
            raise Refused(f'uBlock Origin needs {path}, which is not in pins.json')
        return contents[file_url(UBLOCK, ublock['commit'], path)]

    own = json.loads(contents[file_url(BRAVE, brave['commit'], 'dist/resources.json')])
    own = without_left_out(own, pins)
    check_sources(own, shipped)
    return ublock_resources.assemble(read, own)


# What goes along.

def shipped_files(pins, contents):
    """The files that are in lists/ as they are fetched, by their path there."""
    shipped = {}
    for name, repository in pins['repositories'].items():
        for path in repository.get('files', {}):
            if path in repository.get('inputs', ()):
                continue
            place = repository.get('renamed', {}).get(path, path).removeprefix(repository.get('from', ''))
            shipped[f'{repository["into"]}/{place}'] = contents[
                file_url(name, repository['commit'], path)]
    return shipped


def expression(licenses):
    """The SPDX expression for files under all of |licenses|."""
    parts = sorted(set(licenses))
    if len(parts) == 1:
        return parts[0]
    return ' AND '.join(f'({part})' if ' ' in part else part for part in parts)


def check_annotations(pins, annotations):
    """Refuses if REUSE.toml tells other licenses than pins.json."""
    told = {}
    for annotation in annotations:
        paths = annotation['path']
        for path in [paths] if isinstance(paths, str) else paths:
            told[path] = annotation['SPDX-License-Identifier']
    wanted = {f'lists/lists/components/{listed["component"]}/list.txt':
              expression(source['license'] for source in listed['sources']) for listed in pins['lists']}
    wanted[f'lists/{RESOURCES}'] = pins['resources']['license']
    for repository in pins['repositories'].values():
        if 'into' in repository:
            wanted[f'lists/{repository["into"]}/**'] = repository['license']
    for path, license_ in wanted.items():
        if told.get(path) != license_:
            raise Refused(f'REUSE.toml has to say {license_} for {path}')


def make_notices(chosen, pins):
    """NOTICES.md, for whoever gets lists/ without this repository."""
    repositories = pins['repositories']
    lines = ['# Filter lists: where they come from, and their licenses', '',
             'Made by `tools/ad-lists/update.py` of T1000. These files belong to others and keep their own',
             'terms; the license of T1000 does not change that. The texts of the licenses are in `LICENSES/`.', '',
             '## Lists', '',
             'They are the lists that Brave has on by default. Each `list.txt` is its sources one after the',
             f'other, as they were in https://github.com/{MIRROR}/tree/{repositories[MIRROR]["commit"]}.', '',
             f'**The lists were changed on {pins["changed"]}**, as Brave does it: the parts under `!#if` that are',
             'for other browsers and ad blockers are gone, with these directives, and so are a few rules that',
             "crashed old versions of Brave's engine. The rest is as its authors wrote it, and in the form in",
             'which they write it.', '']
    reviewed = {source['url']: source for listed in pins['lists'] for source in listed['sources']}
    for entry in chosen:
        component = entry['list_text_component']['component_id']
        lines += [f'### {entry["title"]}', '', f'`lists/components/{component}/list.txt`', '']
        for source in entry['sources']:
            about = reviewed[source['url']]
            lines.append(f'- {source["url"]}: {about["license"]}, {about["copyright"]}')
        lines.append('')
    lines += ['## Scripts and redirects', '',
              f'`{RESOURCES}` has them encoded in base64, under {pins["resources"]["license"]}. Their',
              'source is here:', '']
    for name, repository in repositories.items():
        if repository.get('into', '').startswith('resource-sources/'):
            lines.append(f'- `{repository["into"]}/`: https://github.com/{name}/tree/{repository["commit"]}, '
                         f'{repository["license"]}, {repository["copyright"]}')
            for note in repository.get('notes', ()):
                lines.append(f'  - {note}')
    lines += ['', '## Catalog and local data', '',
              f'`{CATALOG}` has only the entries of the lists above, from https://github.com/{BRAVE}, and',
              '`lists/local-data/` is from https://github.com/brave/adblock-lists/tree/'
              f'{repositories["brave/adblock-lists"]["commit"]}: MPL-2.0, Brave Software.']
    return '\n'.join(lines) + '\n'


# Changing lists/.

def changed_lines(old, new):
    """How many lines were added and removed."""
    added = removed = 0
    for operation, a, b, c, d in difflib.SequenceMatcher(
            None, old.splitlines(), new.splitlines(), autojunk=False).get_opcodes():
        if operation != 'equal':
            removed += b - a
            added += d - c
    return added, removed


def publish(files, directory):
    """Makes |directory| have exactly |files|, and says what has changed."""
    there = {str(path.relative_to(directory)) for path in directory.rglob('*') if path.is_file()}
    changed = []
    for name in sorted(there | set(files)):
        path = directory / name
        old = path.read_bytes() if name in there else None
        new = files.get(name)
        if old == new:
            continue
        changed.append(name)
        if new is None:
            path.unlink()
            print(f'{name}: removed')
            continue
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(new)
        added, removed = changed_lines(old or b'', new)
        print(f'{name}: {"new, " if old is None else ""}+{added} -{removed}')
    print(f'{len(changed)} of {len(files)} files changed')
    return changed


def make_files(pins, record, annotations, get=fetch):
    """Everything in lists/, by path. |pins| gets new hashes with |record|."""
    check_annotations(pins, annotations)
    check_licenses(pins, get)
    contents = fetch_pinned(pins, record, get)
    brave = pins['repositories'][BRAVE]
    catalog = json.loads(contents[file_url(BRAVE, brave['commit'], 'filter_lists/list_catalog.json')])
    chosen = choose_entries(catalog, pins)
    lists = make_lists(chosen, pins, contents)
    shipped = shipped_files(pins, contents)
    resources = make_resources(pins, contents, shipped)
    check_resources(json.loads(resources), [text.decode() for text in lists.values()],
                    pins['resources']['least_percent'])
    found = sha256(resources.encode())
    if record and found != pins['resources']['sha256']:
        pins['resources']['sha256'] = found
        print(f'{RESOURCES} is new: compare it with what {pins["resources"]["compared_with"]} makes')
    elif found != pins['resources']['sha256']:
        raise Refused(f'{RESOURCES} is not what was compared with Brave\'s: {found}')
    return {**lists, **shipped, RESOURCES: resources.encode(),
            CATALOG: (json.dumps(chosen, indent=2) + '\n').encode(),
            'NOTICES.md': make_notices(chosen, pins).encode()}


def main():
    parser = argparse.ArgumentParser(description=__doc__.partition('\n')[0])
    parser.add_argument('--record', action='store_true',
                        help='after new commits in pins.json: write the hashes of what they have')
    options = parser.parse_args()
    pins = json.loads(PINS.read_text())
    annotations = tomllib.loads((ROOT / 'REUSE.toml').read_text())['annotations']
    try:
        files = make_files(pins, options.record, annotations)
    except (Refused, brave_lists.BrokenList, ublock_resources.UnknownForm) as error:
        sys.exit(f'Nothing was changed. {error}')
    publish(files, ROOT / 'lists')
    if options.record:
        PINS.write_text(json.dumps(pins, indent=2) + '\n')


if __name__ == '__main__':
    main()
