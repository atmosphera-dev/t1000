# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Finds the names that our answers, errors and descriptions mention.

An agent does what they say, so each name must exist. For that they are written so that
they can be found: a parameter or a value in quotes, or as `with until "event"` or
`read: true`.
"""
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
    "+", "~", "x", "Done", "copied", "events", "file", "given-back", "withdrawn",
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
    for line in (SOURCES / INSTRUCTIONS).read_text().splitlines():
        yield "instructions.txt", line


def names_in(text):
    """The parameters and values, and the commands and events, that |text| mentions."""
    names = set(re.findall(r'"([^" ]+)"', text))
    names |= set(re.findall(r"\b[a-z]+(?:_[a-z]+)+\b", text))
    names |= set(re.findall(r"\b(?!it:)([a-z_]+): (?:true|false|\d)", text))
    names |= set(re.findall(r"\b(?:[Rr]aise|reference as) ([a-z_]+)\b(?!\.[a-z])", text))
    names |= set(re.findall(r'\bwith (?:its |an? |the )?(?!larger)([a-z_]+) "', text))
    dotted = set(re.findall(r"\b[a-z]+\.[a-z][a-z-]*\b", text))
    return names - EXAMPLES - dotted, dotted - NO_COMMANDS


def uses_in(text, commands):
    """Each of |commands| that |text| says to call with something, and the names of that.

    Finds `page.act with "press"`, `wait with until "gone"` and the like.
    """
    either = "|".join(re.escape(name) for name in sorted(commands, key=len, reverse=True))
    for use in re.finditer(rf"\b({either}) (?:with|and) ((?:[^.,;]|\.(?=\w))*)", text):
        yield use[1], names_in("with " + use[2])[0]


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
