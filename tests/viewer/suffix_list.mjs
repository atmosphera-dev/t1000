// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
// The rules that the tests use, in the form of the Public Suffix List.
export const LIST = `
// A comment.
before
// ===BEGIN ICANN DOMAINS===
com
de
uk
co.uk

// Every name below is a suffix, but one.
*.ck
!www.ck
\u4e2d\u56fd
// ===END ICANN DOMAINS===
// ===BEGIN PRIVATE DOMAINS===
github.io
// ===END PRIVATE DOMAINS===
`;
