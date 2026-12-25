// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The C interface for T1000 plugins, made by bindgen from
//! `include/t1000/plugin.h`. The comments there explain everything. Use the
//! crate `t1000-plugin` to write a plugin in safe Rust.
#![no_std]
#![allow(non_camel_case_types)]

mod bindings;

pub use bindings::*;

#[cfg(test)]
mod tests {
    use super::*;
    use core::mem::{offset_of, size_of};

    /// The same numbers as in `tests/unit/plugin_layout.h`, which checks the
    /// header itself. If they differ, run `update-bindings`.
    #[test]
    fn has_the_layout_of_the_header() {
        assert_eq!(size_of::<t1000_status>(), 4);

        assert_eq!(size_of::<t1000_string>(), 16);
        assert_eq!(offset_of!(t1000_string, data), 0);
        assert_eq!(offset_of!(t1000_string, size), 8);

        assert_eq!(size_of::<t1000_caller>(), 24);
        assert_eq!(offset_of!(t1000_caller, label), 0);
        assert_eq!(offset_of!(t1000_caller, kind), 16);
        assert_eq!(offset_of!(t1000_caller, reserved), 20);

        assert_eq!(size_of::<t1000_host_api>(), 72);
        assert_eq!(offset_of!(t1000_host_api, struct_size), 0);
        assert_eq!(offset_of!(t1000_host_api, interface_version), 4);
        assert_eq!(offset_of!(t1000_host_api, log), 8);
        assert_eq!(offset_of!(t1000_host_api, set_error), 16);
        assert_eq!(offset_of!(t1000_host_api, get_api), 24);
        assert_eq!(offset_of!(t1000_host_api, subscribe), 32);
        assert_eq!(offset_of!(t1000_host_api, register_command), 40);
        assert_eq!(offset_of!(t1000_host_api, call), 48);
        assert_eq!(offset_of!(t1000_host_api, cancel), 56);
        assert_eq!(offset_of!(t1000_host_api, reply), 64);

        assert_eq!(size_of::<t1000_plugin_api>(), 48);
        assert_eq!(offset_of!(t1000_plugin_api, struct_size), 0);
        assert_eq!(offset_of!(t1000_plugin_api, reserved), 4);
        assert_eq!(offset_of!(t1000_plugin_api, start), 8);
        assert_eq!(offset_of!(t1000_plugin_api, stop), 16);
        assert_eq!(offset_of!(t1000_plugin_api, on_event), 24);
        assert_eq!(offset_of!(t1000_plugin_api, on_command), 32);
        assert_eq!(offset_of!(t1000_plugin_api, get_extension), 40);

        assert_eq!(size_of::<t1000_entry>(), 56);
        assert_eq!(offset_of!(t1000_entry, struct_size), 0);
        assert_eq!(offset_of!(t1000_entry, interface_min), 4);
        assert_eq!(offset_of!(t1000_entry, interface_max), 8);
        assert_eq!(offset_of!(t1000_entry, reserved), 12);
        assert_eq!(offset_of!(t1000_entry, id), 16);
        assert_eq!(offset_of!(t1000_entry, version), 32);
        assert_eq!(offset_of!(t1000_entry, create), 48);
    }
}
