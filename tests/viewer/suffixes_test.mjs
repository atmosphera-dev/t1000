// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";

import { readSuffixes, registrableDomain } from "../../viewer/suffixes.js";
import { LIST } from "./suffix_list.mjs";

test("finds what somebody has registered", () => {
  const suffixes = readSuffixes(LIST);
  const cases = {
    "example.com": "example.com",
    "a.b.example.com": "example.com",
    "example.com.": "example.com",
    "www.example.co.uk": "example.co.uk",
    "co.uk": "",
    com: "",
    "a.b.c.ck": "b.c.ck",
    "b.ck": "",
    "a.www.ck": "www.ck",
    ck: "",
    "a.example.xn--fiqs8s": "example.xn--fiqs8s",
    // Without a rule, the last part is the suffix.
    "a.b.unknown": "b.unknown",
    localhost: "",
    // Not of a registry, but of a company.
    "me.github.io": "github.io",
    "a.before": "a.before",
    "127.0.0.1": "",
    "[::1]": "",
  };
  for (const [host, domain] of Object.entries(cases)) {
    assert.equal(registrableDomain(host, suffixes), domain, host);
  }
});

test("reads a list with other line ends", () => {
  const suffixes = readSuffixes(LIST.replaceAll("\n", "\r\n"));
  assert.equal(registrableDomain("a.b.co.uk", suffixes), "b.co.uk");
});

test("refuses something that is not the list", () => {
  assert.throws(() => readSuffixes("<!doctype html>"), /not the Public Suffix/);
});
