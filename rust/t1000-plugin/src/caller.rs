// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
use t1000_plugin_sys as sys;

use crate::text::{borrow, view};

/// For whom a command is called. Two callers with the same label and kind are the
/// same one.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Caller {
    /// A name for people to read. Must not be empty.
    pub label: String,
    /// What the caller is.
    pub kind: CallerKind,
}

/// What a [`Caller`] is.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CallerKind {
    /// A program that works by itself.
    Agent,
    /// Somebody who watches a session, and may take control.
    Person,
}

/// Who a command is for. T1000 does not refuse calls of the others.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Audience {
    /// Agents, and people as well.
    Agents,
    /// People only.
    People,
    /// Plugins and other programs.
    Plugins,
}

/// What a command has to do with a page, see `T1000_PAGE_NONE` in `plugin.h`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PageUse {
    /// Its results never tell of a page.
    None,
    /// Its results tell of a page.
    See,
    /// It does something to a page.
    Act,
}

impl Caller {
    /// # Safety
    ///
    /// The label must be valid as described at `t1000_string`.
    pub(crate) unsafe fn read(caller: &sys::t1000_caller) -> Self {
        Self {
            // SAFETY: the caller of this promises it.
            label: unsafe { view(caller.label) }.into_owned(),
            kind: if caller.kind == sys::T1000_PERSON {
                CallerKind::Person
            } else {
                CallerKind::Agent
            },
        }
    }

    /// Lends this to T1000 for one call.
    pub(crate) fn lend(&self) -> sys::t1000_caller {
        sys::t1000_caller {
            label: borrow(&self.label),
            kind: match self.kind {
                CallerKind::Agent => sys::T1000_AGENT,
                CallerKind::Person => sys::T1000_PERSON,
            },
            reserved: 0,
        }
    }
}

impl Audience {
    pub(crate) fn code(self) -> i32 {
        match self {
            Self::Agents => sys::T1000_FOR_AGENTS,
            Self::People => sys::T1000_FOR_PEOPLE,
            Self::Plugins => sys::T1000_FOR_PLUGINS,
        }
    }
}

impl PageUse {
    pub(crate) fn code(self) -> i32 {
        match self {
            Self::None => sys::T1000_PAGE_NONE,
            Self::See => sys::T1000_PAGE_SEE,
            Self::Act => sys::T1000_PAGE_ACT,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn caller_goes_to_c_and_back() {
        for kind in [CallerKind::Agent, CallerKind::Person] {
            let caller = Caller {
                label: "caf\u{e9}".to_owned(),
                kind,
            };
            // SAFETY: the label outlives this.
            assert_eq!(unsafe { Caller::read(&caller.lend()) }, caller);
        }
    }

    #[test]
    fn audiences_have_the_codes_of_the_header() {
        let codes = [Audience::Agents, Audience::People, Audience::Plugins].map(Audience::code);
        assert_eq!(codes, [0, 1, 2]);
        let codes = [PageUse::None, PageUse::See, PageUse::Act].map(PageUse::code);
        assert_eq!(codes, [0, 1, 2]);
    }
}
