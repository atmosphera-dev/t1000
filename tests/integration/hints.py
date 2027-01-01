# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Finds the names that our answers, errors and descriptions mention.

An agent does what they say, so each name must exist. For that they are written so that
they can be found: a parameter or a value in quotes, or as `with until "event"` or
`read: true`.
"""
import ast
from pathlib import Path
import re

SOURCES = Path(__file__).parents[2]
# Whatever these say reaches an agent. The rest of the core talks to other people.
DIRECTORIES = ["src/commands", "src/files", "src/input", "src/page"]
INSTRUCTIONS = "rust/t1000-mcp/src/instructions.txt"
# About the schemas themselves, for those who write plugins.
OTHERS = {"schema.cc", "registry.cc"}

# In quotes, but no names of ours.
EXAMPLES = {
    # Keys, and texts on pages.
    "ArrowDown", "Control", "Control+Shift", "Control+Shift+ArrowLeft", "Control+a",
    "Control+c", "Control+x", "Copy", "Enter", "Escape", "F5", "Tab", "button", "e12",
    # Files.
    "/", "photo.png", "photos/2026/photo.png", "photos/a.png", "photos/b.png",
    # What an answer says.
    "+", "~", "x", "Done", "copied", "events", "file", "given", "withdrawn",
}
NO_COMMANDS = {"a.png", "b.png", "example.com", "photo.png", "libcef.so", "sessions.max"}

LITERAL = r'"((?:[^"\\\n]|\\.)*)"'
CHARACTER = r"'(?:[^'\\\n]|\\.)+'"


def without_comments(code):
    """C++ without // comments, but with everything inside of its strings."""
    return re.sub(rf"{LITERAL}|{CHARACTER}|//.*",
                  lambda part: "" if part[0].startswith("//") else part[0], code)


def sentences():
    """Pairs of a file and a text in it. Literals that follow each other are one."""
    for directory in DIRECTORIES:
        for file in sorted((SOURCES / directory).glob("*.cc")):
            if file.name in OTHERS:
                continue
            code = re.sub(r"^\s*#include.*$", "", without_comments(file.read_text()),
                          flags=re.MULTILINE)
            for literals in re.finditer(rf"{LITERAL}(?:\s*{LITERAL})*", code):
                text = "".join(re.findall(LITERAL, literals[0]))
                if " " in text:
                    yield file.name, text.replace(r"\"", '"').replace(r"\n", "\n")


def names_in(text):
    """The parameters and values, and the commands and events, that |text| mentions."""
    names = set(re.findall(r'"([^" ]+)"', text))
    names |= set(re.findall(r"\b[a-z]+(?:_[a-z]+)+\b", text))
    names |= set(re.findall(r"\b(?!it:)([a-z_]+): (?:true|false|\d)", text))
    names |= set(re.findall(r"\b(?:[Rr]aise|reference as) ([a-z_]+)\b(?!\.[a-z])", text))
    names |= set(re.findall(r'\bwith (?:its |an? |the )?(?!larger)([a-z_]+) "', text))
    dotted = set(re.findall(r"\b[a-z]+\.[a-z][a-z-]*\b", text))
    return names - EXAMPLES - dotted, dotted - NO_COMMANDS


def use_clauses(text, commands):
    """The with/and clause owned by an immediately named command or tool."""
    either = "|".join(re.escape(name) for name in sorted(commands, key=len, reverse=True))
    for use in re.finditer(rf"\b({either}) (?:with|and) ((?:[^.,;]|\.(?=\w))*)", text):
        yield use[1], use[2]


def uses_in(text, commands):
    """Each named command's parameters/values, retaining the native extraction rules.

    Finds `page.act with "press"`, `wait with until "gone"` and the like.
    """
    for name, clause in use_clauses(text, commands):
        yield name, names_in("with " + clause)[0]


def names_of(commands):
    """All parameters and their values, in |commands| from command.list."""
    names = set()

    def add(schema):
        names.update(schema.get("enum", []))
        for name, inside in schema.get("properties", {}).items():
            names.add(name)
            add(inside)
        if "items" in schema:
            add(schema["items"])

    for command in commands:
        add(command["schema"])
    return names


def is_native_word(name):
    """Native command words and generated aliases use only lowercase word separators."""
    return re.fullmatch(r"[a-z]+(?:[._-][a-z]+)*", name) is not None


def check_core(text, commands, document):
    """Native prose names native commands, never their MCP adapter aliases."""
    by_name = {command["name"]: command for command in commands}
    parameters = names_of(commands)
    names, dotted = names_in(text)
    assert not names - parameters, f"unknown native names: {names - parameters}"
    assert not {name for name in dotted - by_name.keys() if f"`{name}`" not in document}, text
    # An explicit operational role belongs to the command owner even when its
    # name also happens to be a parameter. Source call fragments remain valid.
    for _, _, name in operational_references(text):
        if is_native_word(name):
            assert name in by_name, f"not a native command: {name}"
    for name in re.findall(r"`([a-z][a-z_]*)`", text):
        assert name in by_name or name in parameters, f"not a native command: {name}"
    for name, used in uses_in(text, by_name):
        assert not used - names_of([by_name[name]]), (name, used)


# Only the merged surface and selector names, not a second copy of resolver rules.
MERGED = {
    "page_mouse": "action", "page_act": "action", "page_inspect": "what",
    "tab_go": "action", "tab_emulate": "action", "page_answer": "action",
    "help": "action", "download": "action", "clipboard": "action",
}
PROBE = "__guidance_reject_probe"
OUTPUT_KEYS = {"ad_problem", "largest_paint", "still_open"}
IDENTIFIER = r"[a-zA-Z_$][\w$]*"
NAME_PATH = rf"{IDENTIFIER}(?:\.{IDENTIFIER})*"
STRING = r"""(?:"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|`(?:\\.|[^`\\])*`)"""
EXPRESSION = object()


def call_matches(text):
    """Call starts, including incomplete native fragments, not English parentheses."""
    for match in re.finditer(rf"(?<![\w.])(?P<name>{NAME_PATH})(?P<gap>\s*)\(", text):
        if (not match["gap"] or "." in match["name"]
                or re.match(r"\s*(?:\{|\))", text[match.end():])):
            yield match


def operational_references(text):
    """Explicit calls and Call/Use code names have an operational, never data, role."""
    for match in call_matches(text):
        yield *match.span("name"), match["name"]
    for match in re.finditer(rf"\b(?:call|use)\s+`(?P<name>{NAME_PATH})`", text,
                             flags=re.IGNORECASE):
        yield *match.span("name"), match["name"]


def listed_tools(agent):
    """Read the actual catalog, including every advertised page."""
    tools, cursors, parameters = [], set(), {}
    while True:
        answer = agent.send("tools/list", **parameters)
        tools.extend(answer["tools"])
        cursor = answer.get("nextCursor")
        if cursor is None:
            break
        assert cursor not in cursors, "tools/list repeated a cursor"
        cursors.add(cursor)
        parameters = {"cursor": cursor}
    assert len({tool["name"] for tool in tools}) == len(tools), "duplicate listed tools"
    return tools


def hidden_aliases(commands, tools):
    """Retired names are agent-command aliases absent from the real listed catalog."""
    aliases = {command["name"].replace(".", "_") for command in commands
               if command["audience"] == "agent"}
    return aliases - {tool["name"] for tool in tools}


def resolver_fields(agent, tools):
    """Ask resolve for branch fields, always refusing before underlying dispatch."""
    branches = {}
    for tool in tools:
        name = tool["name"]
        if name not in MERGED:
            continue
        selector = MERGED[name]
        properties = tool["inputSchema"]["properties"]
        assert PROBE not in properties, "reserved refusal key became a real parameter"
        choices = properties[selector]["enum"]
        assert choices and all(isinstance(choice, str) for choice in choices), name
        branches[name] = {}
        for choice in choices:
            arguments = dict.fromkeys(properties)
            arguments.update({selector: choice, PROBE: None})
            text, refused = agent.call(name, **arguments)
            prefix = (rf'{re.escape(name)} "{re.escape(choice)}" does not take ([^;]+); '
                      rf'takes ([^.]*)\. \(error: bad-parameters\)')
            match = re.fullmatch(prefix, text)
            assert refused and match, f"unexpected resolver refusal for {name}/{choice}: {text}"
            extras = set(match[1].split(", "))
            fields = set(match[2].split(", ")) if match[2] else set()
            assert PROBE in extras and fields <= properties.keys(), (name, choice, text)
            allowed = fields | {selector}
            assert extras == arguments.keys() - allowed, (name, choice, text)
            branches[name][choice] = allowed
    assert branches.keys() == MERGED.keys(), "missing merged tool in live catalog"
    return branches


def split_object(text, separator=","):
    """Split only at the outer JS/object level, retaining nested values and strings."""
    parts, start, stack, position = [], 0, [], 0
    while position < len(text):
        string = re.match(STRING, text[position:], re.DOTALL)
        if string:
            position += string.end()
            continue
        character = text[position]
        if character in "\"'`":
            raise AssertionError("unterminated documented string")
        if character in "{[(":
            stack.append(character)
        elif character in "}])":
            assert stack and stack.pop() == {"}": "{", "]": "[", ")": "("}[character], \
                "unbalanced documented object"
        elif character == separator and not stack:
            parts.append(text[start:position].strip())
            start = position + 1
        position += 1
    assert not stack, "unbalanced documented object"
    parts.append(text[start:].strip())
    return parts


def literal_value(text):
    """Distinguish literals, named placeholders, and opaque expressions without eval."""
    if re.fullmatch(STRING, text, re.DOTALL):
        if text.startswith("`"):
            return EXPRESSION
        return ast.literal_eval(text)
    if text in ("true", "false", "null") or re.fullmatch(r"-?\d+(?:\.\d+)?", text):
        return False  # A non-string literal cannot name an action; it is not symbolic.
    if re.fullmatch(NAME_PATH, text):
        return None
    return EXPRESSION  # Allowed as opaque data, never as a selector placeholder.


def object_fields(text):
    """Top-level keys, including shorthand; no evaluation of document JavaScript."""
    fields = {}
    for entry in split_object(text):
        if not entry:
            continue
        pair = split_object(entry, ":")
        key = pair[0]
        if re.fullmatch(STRING, key):
            key = ast.literal_eval(key)
        assert re.fullmatch(IDENTIFIER, key), f"unsupported documented key: {key}"
        assert key not in fields, f"duplicate documented key: {key}"
        fields[key] = literal_value(":".join(pair[1:]).strip()) if len(pair) > 1 else None
    return fields


def call_spans(text):
    """Balanced calls; ordinary JS methods and nested script contents stay opaque."""
    position = 0
    for match in call_matches(text):
        if match.start() < position:
            continue
        opening = match.end() - 1
        stack, end = ["("], opening + 1
        while end < len(text) and stack:
            string = re.match(STRING, text[end:], re.DOTALL)
            if string:
                end += string.end()
                continue
            character = text[end]
            assert character not in "\"'`", "unterminated documented string"
            if character in "{[(":
                stack.append(character)
            elif character in "}])":
                assert stack.pop() == {"}": "{", "]": "[", ")": "("}[character], \
                    "unbalanced documented call"
                if not stack:
                    break
            end += 1
        assert not stack, "unbalanced documented call"
        name = match["name"]
        arguments = text[opening + 1:end].strip()
        fields = None
        if "." not in name or name.startswith("tools.t1000."):
            if arguments:
                assert (len(split_object(arguments)) == 1 and arguments.startswith("{")
                        and arguments.endswith("}")), \
                    "documented tool call needs an object or empty arguments"
                fields = object_fields(arguments[1:-1])
            else:
                fields = {}
        yield match.start(), end + 1, name, fields
        position = end + 1


def object_calls(text):
    """Tool names/fields from the supported object-or-empty written call subset."""
    for _, _, name, fields in call_spans(text):
        if fields is not None:
            yield name.removeprefix("tools.t1000."), fields


def tool_mentions(text, parameters, output_keys):
    """Tool references, not parameter/output keys or quoted non-tool page examples."""
    # Ownership comes from the role first. A Call/Use code name cannot become
    # data just because another schema uses the same token as a property.
    found = {start: name.removeprefix("tools.t1000.")
             for start, _, name in operational_references(text)}
    # All underscore names, not an alternation of known tools: typos must be seen.
    pattern = (r"(?<![\w.])[a-z][a-z0-9]*(?:_[a-z0-9]+)+(?![\w.])"
               r"|`(?:help|download|clipboard|wait)`"
               r"|\b(?:help|download|clipboard)\b(?=\s+(?:action|with))")
    for match in re.finditer(pattern, text):
        name = match[0].strip("`")
        if name in MERGED or name == "wait" or name not in parameters | output_keys:
            found[match.start() + match[0].startswith("`")] = name
    yield from sorted(found.items())


class McpGuidance:
    """The listed MCP contract owns both instructions and the operational guide."""

    def __init__(self, tools, branches, hidden=()):
        self.tools = {tool["name"]: tool["inputSchema"] for tool in tools}
        self.branches = branches
        self.hidden = set(hidden)
        assert branches.keys() == self.tools.keys() & MERGED.keys(), \
            "every listed merged tool needs resolver branch fields"
        self.parameters = set().union(*(schema.get("properties", {}).keys()
                                        for schema in self.tools.values()))
        for name, choices in branches.items():
            selector = MERGED[name]
            assert set(choices) == set(self.tools[name]["properties"][selector]["enum"]), name
            assert all(fields <= self.tools[name]["properties"].keys()
                       and selector in fields for fields in choices.values()), name

    def check_fields(self, name, fields):
        assert name in self.tools, f"unknown tool: {name}"
        schema = self.tools[name]
        assert fields.keys() <= schema.get("properties", {}).keys(), \
            f"{name} fields not in tool: {fields.keys() - schema.get('properties', {}).keys()}"
        for selector in ("action", "what"):
            assert fields.get(selector) is not EXPRESSION, \
                f"{name} unsupported selector expression for {selector}"
            if selector in fields and fields[selector] is not None:
                choices = schema.get("properties", {}).get(selector, {}).get("enum")
                assert choices is not None and fields[selector] in choices, \
                    f"{name} invalid {selector}: {fields[selector]}"
        if name not in self.branches:
            return
        selector = MERGED[name]
        choices = self.branches[name]
        value = fields.get(selector, schema["properties"][selector].get("default"))
        if value is not None:
            assert value in choices, f"{name} invalid {selector}: {value}"
            candidates = [choices[value]]
        else:
            candidates = choices.values()
        assert any(fields.keys() <= allowed for allowed in candidates), \
            f"{name} fields do not fit {selector} {value}: {sorted(fields)}"

    def check_prose(self, name, segment):
        """Explicit selectors and old with/and idioms share this tool's own contract."""
        segment = segment.replace("`", "")
        for selector, value in re.findall(
                r'\b(action|what)["\']?\s*:?\s*["\']([^"\']+)["\']', segment,
                flags=re.IGNORECASE):
            self.check_fields(name, {selector.lower(): value})
        schema = self.tools[name]
        own_names = names_of([{"schema": schema}])
        for _, clause in use_clauses(segment, [name]):
            for value in re.findall(r'\b(?:with|and)\s+["\']([^"\']+)["\'](?!\s*:)',
                                    "with " + clause, flags=re.IGNORECASE):
                selector = MERGED.get(name)
                assert value in own_names, \
                    f"{name} invalid {selector or 'use'} or parameter: {value}"
                # A quoted property is a parameter reference, not a selector value.
                if value not in schema.get("properties", {}) and selector is not None:
                    choices = schema["properties"][selector]["enum"]
                    if value in choices:
                        self.check_fields(name, {selector: value})

    def check(self, text, document, output_keys=OUTPUT_KEYS):
        """Validate calls and prose through the same tool/selector/field checks."""
        # Retired MCP names are forbidden anywhere, before opaque call/script
        # bodies are masked. Unknown application functions are not retired names.
        if self.hidden:
            either = "|".join(re.escape(name) for name in sorted(self.hidden))
            match = re.search(rf"(?<![\w$])(?:{either})(?![\w$])", text)
            assert match is None, f"{document}: unknown tool (hidden alias): {match[0]}"
        prose = list(text)
        for start, end, name, fields in call_spans(text):
            if fields is not None:
                self.check_fields(name.removeprefix("tools.t1000."), fields)
            prose[start:end] = " " * (end - start)
        prose = "".join(prose)
        mentions = list(tool_mentions(prose, self.parameters, output_keys))
        for index, (position, name) in enumerate(mentions):
            assert name in self.tools, f"{document}: unknown tool: {name}"
            end = mentions[index + 1][0] if index + 1 < len(mentions) else len(prose)
            self.check_prose(name, prose[position:end])
