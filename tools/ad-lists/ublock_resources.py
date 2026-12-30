# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Assembles the scripts and redirects of uBlock Origin as Brave does it.

Brave runs uBlock Origin's modules and asks each function for its text
(generateResources() in brave-core-crx-packager), and reads redirect-resources.js
line by line (resource_assembler.rs in adblock-rust). This reads the modules, too,
instead of running them. It knows only the forms that are in use, and refuses the
rest: something new needs a look, and a comparison with Brave's generator.
"""
import base64
import json
import re

ENTRY = 'src/js/resources/scriptlets.js'
REDIRECTS = 'src/js/redirect-resources.js'
REDIRECT_FILES = 'src/web_accessible_resources/'
# Brave leaves this one out.
NOT_IN_BRAVE = {'google-ima-dai.js'}

MIME_TYPES = {
    'css': 'text/css', 'gif': 'image/gif', 'html': 'text/html', 'js': 'application/javascript',
    'json': 'application/json', 'mp3': 'audio/mp3', 'mp4': 'video/mp4', 'png': 'image/png',
    'txt': 'text/plain', 'xml': 'text/xml',
}
TEXTUAL = {'application/javascript', 'text/html', 'text/plain'}

IMPORT = re.compile(r"^import\s+(?:\{([^}]*)\}\s+from\s+)?'(\.[^']+)';", re.M)
ALIAS = re.compile(r'^(?:export )?const (\w+) = (\w+);', re.M)
REGISTRATION = re.compile(
    r'^(?:registerScriptlet\(\s*(\w+)\s*,\s*\{\n(.*?)^\}\);|builtinScriptlets\.push\(\{\n(.*?)^\}\);)',
    re.M | re.S)
ANY_REGISTRATION = re.compile(r'^\s*(?:registerScriptlet|builtinScriptlets\.push)\(', re.M)


class UnknownForm(RuntimeError):
    """Upstream has something that this does not understand."""


def resource(name, aliases, mime, content, dependencies=None):
    made = {'name': name, 'aliases': aliases, 'kind': {'mime': mime},
            'content': base64.b64encode(content).decode()}
    if dependencies is not None:
        made['dependencies'] = dependencies
    return made


def resolve(path, reference):
    """Where |reference| leads from the module at |path|."""
    parts = path.split('/')[:-1]
    for step in reference.split('/'):
        if step == '..':
            parts.pop()
        elif step != '.':
            parts.append(step)
    return '/'.join(parts)


def object_fields(text, where):
    """The fields of an object literal, as far as registrations use them."""
    text = re.sub(r'(^|\s)//.*$', '', text, flags=re.M)
    fields, at = {}, 0
    field = re.compile(r"\s*(\w+)\s*:\s*(\[[^\]]*\]|'[^']*'|\w+)\s*(?:,|$)")
    while text[at:].strip():
        match = field.match(text, at)
        if not match:
            raise UnknownForm(f'{where}: {text[at:].strip()[:80]!r}')
        name, value = match.groups()
        if value.startswith('['):
            value = [item.strip() for item in value[1:-1].split(',') if item.strip()]
        fields[name] = value
        at = match.end()
    return fields


def unquoted(value, where):
    if not re.fullmatch(r"'[^'\\]*'", value):
        raise UnknownForm(f'{where}: {value!r} is not a plain string')
    return value[1:-1]


class Modules:
    """uBlock Origin's modules, by their path in its repository."""

    def __init__(self, read):
        self.read = read
        self.texts = {}
        self.order = []  # As a browser would run them.
        self.visit(ENTRY)

    def visit(self, path):
        if path in self.texts:
            return
        self.texts[path] = self.read(path).decode('utf-8')
        for _, reference in IMPORT.findall(self.texts[path]):
            self.visit(resolve(path, reference))
        self.order.append(path)

    def find(self, path, name):
        """The module that defines |name| as |path| knows it, and its name there."""
        text = self.texts[path]
        for names, reference in IMPORT.findall(text):
            for item in names.split(','):
                there, _, here = item.strip().partition(' as ')
                if (here or there).strip() == name:
                    return self.find(resolve(path, reference), there.strip())
        for alias, target in ALIAS.findall(text):
            if alias == name:
                return self.find(path, target)
        return path, name

    def source(self, path, name):
        """The text of a function or class, as its toString() gives it."""
        path, name = self.find(path, name)
        # They all stand at the start of a line, and end with the next line that
        # has nothing but their brace.
        pattern = rf'^(?:export )?((?:async )?(?:function|class) {re.escape(name)}\b.*?^\}})$'
        found = re.findall(pattern, self.texts[path], re.M | re.S)
        if len(found) != 1:
            raise UnknownForm(f'{path}: {len(found)} definitions of {name}')
        return found[0]


def scriptlets(read):
    modules = Modules(read)
    registered, names = [], {}
    for path in modules.order:
        text = modules.texts[path]
        found = list(REGISTRATION.finditer(text))
        if len(found) != len(ANY_REGISTRATION.findall(text)):
            raise UnknownForm(f'{path}: a registration in another form')
        for match in found:
            function, details, pushed = match.groups()
            fields = object_fields(details or pushed, path)
            if function is None:
                function = fields['fn']
            name = unquoted(fields['name'], path)
            names[modules.find(path, function)] = name
            registered.append((path, function, name, fields))
    made = []
    for path, function, name, fields in registered:
        dependencies = []
        for item in fields.get('dependencies', []):
            if item.startswith("'"):
                dependencies.append(unquoted(item, path))
            else:
                where = modules.find(path, item)
                if where not in names:
                    raise UnknownForm(f'{path}: {name} needs {item}, which has no name')
                dependencies.append(names[where])
        made.append(resource(name, [unquoted(item, path) for item in fields.get('aliases', [])],
                             'application/javascript', modules.source(path, function).encode(),
                             dependencies))
    known = {item['name'] for item in made}
    for item in made:
        for dependency in item['dependencies']:
            if dependency not in known:
                raise UnknownForm(f'{item["name"]} needs {dependency}, which is not there')
    return made


def redirect_table(text):
    """The entries of redirect-resources.js, read as adblock-rust reads them."""
    lines = iter(text.split('\n'))
    for line in lines:
        if line == 'export default new Map([':
            break
    else:
        raise UnknownForm(f'{REDIRECTS}: no table')
    table = '['
    for line in lines:
        if re.match(r'^\s*\]\s*\)', line):
            break
        table += re.sub(r'''\s*/\*[^'"]*\*/\s*$''', '', line.partition('//')[0])
    table = re.sub(r'\s', '', table + ']').replace("'", '"')
    table = re.sub(r',([\],}])', r'\1', table)
    table = re.sub(r'([{,])([a-zA-Z][a-zA-Z0-9_]*):', r'\1"\2":', table)
    try:
        return json.loads(table)
    except ValueError as error:
        raise UnknownForm(f'{REDIRECTS}: {error}') from error


def redirects(read):
    made = []
    for name, fields in redirect_table(read(REDIRECTS).decode('utf-8')):
        # adblock-rust has nothing that could fill in parameters.
        if 'params' in fields or name in NOT_IN_BRAVE:
            continue
        aliases = fields.get('alias', [])
        mime = MIME_TYPES.get(name.rpartition('.')[2], 'application/octet-stream')
        content = read(REDIRECT_FILES + name)
        if mime in TEXTUAL:
            content = content.replace(b'\r', b'')
        made.append(resource(name, [aliases] if isinstance(aliases, str) else aliases, mime, content))
    return made


def assemble(read, own):
    """The file that Brave ships, from |read(path)| and Brave's |own| resources."""
    made = redirects(read) + own + scriptlets(read)
    return json.dumps(made, ensure_ascii=False, separators=(',', ':'))
