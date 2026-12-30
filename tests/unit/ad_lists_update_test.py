# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Tests tools/ad-lists/ without a network."""
import base64
import contextlib
import copy
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/ad-lists"))
import brave_lists  # noqa: E402
import ublock_resources  # noqa: E402
import update  # noqa: E402


def text_of(resource):
    return base64.b64decode(resource["content"]).decode()


class ConditionsTest(unittest.TestCase):
    def kept(self, *lines):
        return " ".join(brave_lists.evaluate_conditions(lines, "x"))

    def test_keeps_what_is_for_brave(self):
        self.assertEqual(self.kept("a", "!#if env_firefox", "b", "!#else", "c", "!#endif", "d"),
                         "a c d")
        self.assertEqual(self.kept("!#if env_chromium", "a", "!#else", "b", "!#endif"), "a")
        self.assertEqual(self.kept("!#if !cap_html_filtering \r", "a", "!#endif\r"), "a")

    def test_keeps_both_sides_of_what_it_does_not_know(self):
        for condition in ("env_mobile", "!env_mobile", "(ext_ublock || adguard)"):
            with self.subTest(condition):
                self.assertEqual(self.kept(f"!#if {condition}", "a", "!#else", "b", "!#endif"),
                                 "a b")

    def test_nests_as_brave_does(self):
        self.assertEqual(self.kept("!#if env_firefox", "!#if env_chromium", "a", "!#endif", "b",
                                   "!#endif"), "")
        self.assertEqual(self.kept("!#if env_chromium", "!#if false", "a", "!#endif", "b",
                                   "!#endif"), "b")
        # Not what one would expect, but it is so there.
        self.assertEqual(self.kept("!#if false", "!#if false", "a", "!#else", "b", "!#endif",
                                   "!#endif"), "b")

    def test_refuses_unbalanced_lists(self):
        for lines in (["!#endif"], ["!#else"], ["!#if false"], ["!#if false", "!#endif", "!#endif"]):
            with self.subTest(lines), self.assertRaises(brave_lists.BrokenList):
                self.kept(*lines)


class RulesTest(unittest.TestCase):
    def test_knows_what_crashes_old_engines(self):
        for arguments, crashes in (
                (r"rmnt, script, window\,", True), (r"aeld, , '\'", True), ("a, '", True),
                (r"a\\\,", True), (r"a\\,", False), (r"a\, b", False), (r'"a\,", b', False),
                (r'"a" b, c\,', False), ("", False), ('a, ""', False)):
            with self.subTest(arguments):
                self.assertEqual(brave_lists.crashes_old_engines(f"a.com##+js({arguments})"),
                                 crashes)
        self.assertFalse(brave_lists.crashes_old_engines("a.com##+js(a\\,) "))
        self.assertFalse(brave_lists.crashes_old_engines("||a.com^$x=+js(a\\,)"))

    def test_filters_and_joins_sources(self):
        source = ("\ufeff! Title\r\na.com##+js(brave-x)\n \n/^dizipal\\d+\\.com$/##.ad\n"
                  "a##b\\,\n").encode()
        self.assertEqual(brave_lists.assemble([("Other", source), ("Brave x", source)]),
                         b"! Title\r\n \na##b\\,\n\n! Title\r\na.com##+js(brave-x)\n \na##b\\,\n")
        with self.assertRaises(UnicodeDecodeError):
            brave_lists.assemble([("Other", b"\xff")])


SCRIPTLETS = "src/js/resources/scriptlets.js"
REDIRECTS = "src/js/redirect-resources.js"
UBLOCK_FILES = {
    "src/js/resources/base.js": "export const registerScriptlet = (fn, details) => {\n};\n",
    "src/js/names.js": "export class Names {\n    get() {\n        return '}';\n    }\n}\n",
    "src/js/resources/shared.js": """\
import { Names as __Names__ } from '../names.js';
import { registerScriptlet } from './base.js';
export const Names = __Names__;
registerScriptlet(Names, {
    name: 'names.fn',
});
""",
    SCRIPTLETS: """\
import {
    Names,
} from './shared.js';
import { registerScriptlet } from './base.js';
builtinScriptlets.push({
    name: 'first.js',
    aliases: [
        'f.js',
    ],
    fn: first,
    dependencies: [
        'names.fn',
    ],
});
// Text of its own.
function first(a = '', b = '') {
    new Names(a, b);
}
export async function second() {
}
registerScriptlet(second, {
    name: 'second.js',
    requiresTrust: true,
    dependencies: [
        first,
        Names, // For the names.
    ],
});
""",
    REDIRECTS: """\
// Not this one.
export default new Map([
    [ 'noop.txt', {
        alias: [ 'nooptext' ],
        data: 'text',
    } ],
    [ 'empty', {
        alias: 'none',
    } ],
    [ 'click.html', {
        params: [ 'url' ],
    } ],
    [ 'google-ima-dai.js', {
    } ],
]);
""",
    "src/web_accessible_resources/noop.txt": "a\r\nb",
    "src/web_accessible_resources/empty": "",
}


class ResourcesTest(unittest.TestCase):
    def scriptlets(self, old="", new=""):
        files = dict(UBLOCK_FILES)
        self.assertIn(old, files[SCRIPTLETS])
        files[SCRIPTLETS] = files[SCRIPTLETS].replace(old, new) if old else files[SCRIPTLETS]
        return ublock_resources.scriptlets(lambda path: files[path].encode())

    def test_takes_functions_with_their_names(self):
        names, first, second = self.scriptlets()
        self.assertEqual(names["name"], "names.fn")
        self.assertTrue(text_of(names).startswith("class Names {"))
        self.assertTrue(text_of(names).endswith("\n}"))
        self.assertEqual((first["name"], first["aliases"]), ("first.js", ["f.js"]))
        self.assertEqual(text_of(first), "function first(a = '', b = '') {\n    new Names(a, b);\n}")
        self.assertEqual(first["dependencies"], ["names.fn"])
        self.assertEqual(text_of(second), "async function second() {\n}")
        self.assertEqual(second["dependencies"], ["first.js", "names.fn"])

    def test_refuses_what_it_does_not_know(self):
        for old, new in (("registerScriptlet(second, {", "registerScriptlet(second, details, {"),
                         ("'second.js'", "'second' + '.js'"),
                         ("'second.js'", "`second.js`"),
                         ("function second() {\n}", "function second() {}"),
                         ("Names, // For", "Other, // For"),
                         ("'names.fn'", "'other.fn'")):
            with self.subTest(new), self.assertRaises(ublock_resources.UnknownForm):
                self.scriptlets(old, new)

    def test_takes_redirects_as_brave_does(self):
        text, empty = ublock_resources.redirects(lambda path: UBLOCK_FILES[path].encode())
        self.assertEqual((text["name"], text["aliases"]), ("noop.txt", ["nooptext"]))
        self.assertEqual((text["kind"], text_of(text)), ({"mime": "text/plain"}, "a\nb"))
        self.assertEqual(empty, {"name": "empty", "aliases": ["none"], "content": "",
                                 "kind": {"mime": "application/octet-stream"}})
        with self.assertRaises(ublock_resources.UnknownForm):
            ublock_resources.redirect_table("export default new Map([\n    [ 'a', b() ],\n]);\n")


LIST = "https://lists.example/one.txt"
BAD_LIST = "https://lists.example/no-license.txt"
COMPONENT = "component"
CATALOG = [
    {"title": "One", "default_enabled": True,
     "list_text_component": {"component_id": COMPONENT},
     "sources": [{"url": LIST, "title": "One", "format": "Standard"},
                 {"url": BAD_LIST, "title": "Bad", "format": "Standard"}]},
    {"title": "Optional", "list_text_component": {"component_id": "other"}, "sources": []},
]
OWN = [ublock_resources.resource("brave-own.js", [], "application/javascript", b"own()"),
       ublock_resources.resource("built.js", [], "application/javascript", b"built()"),
       ublock_resources.resource("copied.js", [], "application/javascript", b"not ours")]
FILES = {
    ("brave/adblock-lists-mirror", update.mirror_path(LIST)):
        b"! License: https://lists.example/license\na.com##+js(first, 1)\n!#if false\nb\n!#endif\n",
    ("brave/adblock-resources", "dist/resources.json"): json.dumps(OWN).encode(),
    ("brave/adblock-resources", "filter_lists/list_catalog.json"): json.dumps(CATALOG).encode(),
    ("brave/adblock-resources", "resources/brave-own.js"): b"own()",
    ("consent", "src/built.js"): b"// @include lib/core.js\nbuilt()",
    ("consent", "src/lib/core.js"): b"core()",
    ("consent", "AGENTS.md"): b"Do this",
    **{("brave/uBlock", path): text.encode() for path, text in UBLOCK_FILES.items()},
}
LICENSE_PAGE = b"<title>Terms</title><script>visit(17)</script><p>Use  it</p>"


def make_pins():
    def repository(name, into, license_, **more):
        return {"commit": f"commit-of-{name}", "into": into, "license": license_, "copyright": name,
                "files": {path: update.sha256(content) for (where, path), content in FILES.items()
                          if where == name}, **more}

    return {
        "changed": "2026-01-02",
        "left_out": {"sources": {BAD_LIST: "no license"}, "resources": {"copied.js": "not ours"}},
        "lists": [{"title": "One", "component": COMPONENT, "sources": [
            {"url": LIST, "license": "GPL-3.0-only", "copyright": "Ann",
             "license_line": "https://lists.example/license",
             "sha256": update.sha256(FILES["brave/adblock-lists-mirror",
                                           update.mirror_path(LIST)])}]}],
        "repositories": {
            "brave/adblock-lists-mirror": {"commit": "commit-of-mirror"},
            "brave/adblock-lists": {"commit": "commit-of-lists", "into": "lists/local-data/1",
                                    "license": "MPL-2.0", "copyright": "B", "files": {}},
            "brave/adblock-resources": repository(
                "brave/adblock-resources", "resource-sources/brave", "MPL-2.0",
                **{"from": "resources/",
                   "inputs": ["dist/resources.json", "filter_lists/list_catalog.json"]}),
            "brave/uBlock": repository("brave/uBlock", "resource-sources/ublock", "GPL-3.0-or-later"),
            "consent": repository("consent", "resource-sources/consent-rr", "GPL-3.0-or-later",
                                  renamed={"AGENTS.md": "AGENTS.md.upstream"}),
        },
        "resources": {"license": "MPL-2.0", "compared_with": "x", "sha256": "",
                      "least_percent": {"scripts": 100, "redirects": 100}},
        "licenses": [{"url": "https://lists.example/license", "page": True,
                      "sha256": update.sha256(b"Terms Use it")}],
    }


ANNOTATIONS = [
    {"path": "lists/lists/components/component/list.txt", "SPDX-License-Identifier": "GPL-3.0-only"},
    {"path": ["lists/lists/resources/resources.json", "lists/lists/local-data/1/**",
              "lists/resource-sources/brave/**"], "SPDX-License-Identifier": "MPL-2.0"},
    {"path": ["lists/resource-sources/ublock/**", "lists/resource-sources/consent-rr/**"],
     "SPDX-License-Identifier": "GPL-3.0-or-later"},
]


class UpdateTest(unittest.TestCase):
    def setUp(self):
        self.pins = make_pins()
        self.annotations = copy.deepcopy(ANNOTATIONS)
        self.web = {"https://lists.example/license": LICENSE_PAGE}
        for (name, path), content in FILES.items():
            commit = self.pins["repositories"][name]["commit"]
            self.web[update.file_url(name, commit, path)] = content
        self.output = io.StringIO()
        redirected = contextlib.redirect_stdout(self.output)
        redirected.__enter__()
        self.addCleanup(redirected.__exit__, None, None, None)
        self.make(record=True)

    def make(self, record=False):
        return update.make_files(self.pins, record, self.annotations, self.web.__getitem__)

    def serve(self, name, path, content):
        """Another content, as if that had been pinned."""
        self.web[update.file_url(name, self.pins["repositories"][name]["commit"], path)] = content

    def assert_refuses(self, words, record=True):
        with self.assertRaisesRegex(update.Refused, words):
            self.make(record)

    def test_makes_all_files_from_the_pins(self):
        files = self.make()
        self.assertEqual(files["lists/components/component/list.txt"],
                         b"! License: https://lists.example/license\na.com##+js(first, 1)\n")
        (entry,) = json.loads(files["lists/catalog/list_catalog.json"])
        self.assertEqual([source["url"] for source in entry["sources"]], [LIST])
        names = [resource["name"] for resource in json.loads(files["lists/resources/resources.json"])]
        self.assertEqual(names, ["noop.txt", "empty", "brave-own.js", "built.js", "names.fn",
                                 "first.js", "second.js"])
        self.assertEqual(files["resource-sources/brave/brave-own.js"], b"own()")
        self.assertEqual(files["resource-sources/ublock/src/web_accessible_resources/empty"], b"")
        # Agents that work here would take it for theirs.
        self.assertEqual(files["resource-sources/consent-rr/AGENTS.md.upstream"], b"Do this")
        self.assertFalse(any(path.endswith("AGENTS.md") or "dist" in path for path in files))
        notices = files["NOTICES.md"].decode()
        for words in (f"{LIST}: GPL-3.0-only, Ann", "changed on 2026-01-02", "commit-of-mirror"):
            self.assertIn(words, notices)
        self.assertNotIn(BAD_LIST, notices)
        self.assertEqual(self.make(), files)

    def test_refuses_what_is_not_pinned(self):
        self.serve("brave/adblock-resources", "resources/brave-own.js", b"other()")
        self.assert_refuses("brave-own.js is not what was pinned", record=False)
        self.pins["resources"]["sha256"] = ""
        self.serve("brave/adblock-resources", "resources/brave-own.js", b"own()")
        self.assert_refuses("not what was compared", record=False)

    def test_refuses_changed_terms_even_to_record_them(self):
        self.web["https://lists.example/license"] = LICENSE_PAGE.replace(b"17", b"18")
        self.make()
        self.web["https://lists.example/license"] = LICENSE_PAGE.replace(b"Use", b"Buy")
        self.assert_refuses("has changed: read it")

    def test_refuses_a_list_that_names_another_license(self):
        path = update.mirror_path(LIST)
        for text in (b"! License: mine\n", b"a.com##.ad\n"):
            with self.subTest(text):
                self.serve("brave/adblock-lists-mirror", path, text)
                self.assert_refuses("names another license")

    def test_refuses_a_catalog_that_nobody_has_looked_at(self):
        def change(function):
            catalog = copy.deepcopy(CATALOG)
            function(catalog)
            self.serve("brave/adblock-resources", "filter_lists/list_catalog.json",
                       json.dumps(catalog).encode())

        change(lambda catalog: catalog[1].update(default_enabled=True, sources=[
            {"url": "https://lists.example/new.txt", "format": "Standard"}]))
        self.assert_refuses('The sources of "Optional"')
        change(lambda catalog: catalog[0]["sources"].append(
            {"url": "https://lists.example/new.txt", "format": "Standard"}))
        self.assert_refuses('The sources of "One"')
        change(lambda catalog: catalog[0]["sources"][0].update(format="Hosts"))
        self.assert_refuses("another format")
        change(lambda catalog: catalog[0].update(default_enabled=False))
        self.assert_refuses("No longer on by default: component")

    def test_refuses_scripts_without_their_source(self):
        new = ublock_resources.resource("new.js", [], "application/javascript", b"new()")
        self.serve("brave/adblock-resources", "dist/resources.json", json.dumps([*OWN, new]).encode())
        self.assert_refuses("The source of new.js")
        self.serve("brave/adblock-resources", "dist/resources.json", json.dumps(OWN[:2]).encode())
        self.assert_refuses("nothing to leave out: copied.js")
        self.serve("brave/adblock-resources", "dist/resources.json", json.dumps(OWN).encode())
        self.serve("consent", "src/built.js", b"// @include lib/other.js\n")
        self.assert_refuses("lib/other.js, which is not in pins.json")
        self.serve("consent", "src/built.js", b"")
        del self.pins["repositories"]["brave/uBlock"]["files"]["src/js/names.js"]
        self.assert_refuses("needs src/js/names.js")

    def test_refuses_other_licenses_than_reuse_tells(self):
        self.annotations[0]["SPDX-License-Identifier"] = "MIT"
        self.assert_refuses("REUSE.toml has to say GPL-3.0-only for .*list.txt")
        del self.annotations[0]
        self.assert_refuses("REUSE.toml has to say GPL-3.0-only for .*list.txt")

    def test_refuses_rules_without_their_scripts(self):
        self.serve("brave/adblock-lists-mirror", update.mirror_path(LIST),
                   b"! License: https://lists.example/license\na.com##+js(gone)\n")
        self.assert_refuses("Too many rules without their scripts")
        self.assertIn("missing: gone.js, 1 rules", self.output.getvalue())

    def test_counts_rules_that_want_scripts_and_redirects(self):
        text = "\n".join(("! a##+js(comment)", "a.com##+js(first, 1)", "a.com,b.com##+js(f)",
                          'a.com##+js("second.js", x)', "a.com##+js(gone)", "a.com#@#+js(gone)",
                          "||ads.com/x.js$script,redirect=noop.txt:5",
                          "||ads.com^$redirect-rule=lost", "@@||ads.com^$redirect-rule=lost",
                          "||ads.com^$script"))
        self.assertEqual(
            update.missing_resources(text, {"first.js", "f.js", "second.js", "noop.txt"}),
            {"scripts": (4, {"gone.js": 1}), "redirects": (2, {"lost": 1})})

    def test_writes_expressions(self):
        self.assertEqual(update.expression(["MIT", "MIT"]), "MIT")
        self.assertEqual(update.expression(["MPL-2.0", "GPL-3.0-or-later OR CC-BY-SA-3.0"]),
                         "(GPL-3.0-or-later OR CC-BY-SA-3.0) AND MPL-2.0")

    def test_leaves_exactly_the_new_files(self):
        with tempfile.TemporaryDirectory() as name:
            directory = Path(name)
            (directory / "old").mkdir()
            (directory / "old/file").write_text("a\n")
            (directory / "same").write_text("same")
            (directory / "list").write_text("a\nb\n")
            files = {"same": b"same", "list": b"a\nc\nd\n", "new/empty": b""}
            self.assertEqual(update.publish(files, directory), ["list", "new/empty", "old/file"])
            self.assertIn("list: +2 -1\nnew/empty: new, +0 -0\nold/file: removed\n",
                          self.output.getvalue())
            self.assertEqual({str(path.relative_to(directory)): path.read_bytes()
                              for path in directory.rglob("*") if path.is_file()}, files)
            self.assertEqual(update.publish(files, directory), [])


if __name__ == "__main__":
    unittest.main()
