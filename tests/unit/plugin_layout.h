/* SPDX-FileCopyrightText: 2026 Alex Indigo */
/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef T1000_TESTS_UNIT_PLUGIN_LAYOUT_H_
#define T1000_TESTS_UNIT_PLUGIN_LAYOUT_H_

/*
 * Every struct of the plugin interface, for C and C++ to check at build time.
 * SIZE(type, bytes) and OFFSET(type, member, bytes) are macros. No struct has
 * padding, so that a member added later cannot hide in the size of an old one.
 */
#define T1000_CHECK_LAYOUT(SIZE, OFFSET)        \
  SIZE(t1000_status, 4);                        \
  SIZE(t1000_string, 16);                       \
  OFFSET(t1000_string, data, 0);                \
  OFFSET(t1000_string, size, 8);                \
  SIZE(t1000_caller, 24);                       \
  OFFSET(t1000_caller, label, 0);               \
  OFFSET(t1000_caller, kind, 16);               \
  OFFSET(t1000_caller, reserved, 20);           \
  SIZE(t1000_host_api, 72);                     \
  OFFSET(t1000_host_api, struct_size, 0);       \
  OFFSET(t1000_host_api, interface_version, 4); \
  OFFSET(t1000_host_api, log, 8);               \
  OFFSET(t1000_host_api, set_error, 16);        \
  OFFSET(t1000_host_api, get_api, 24);          \
  OFFSET(t1000_host_api, subscribe, 32);        \
  OFFSET(t1000_host_api, register_command, 40); \
  OFFSET(t1000_host_api, call, 48);             \
  OFFSET(t1000_host_api, cancel, 56);           \
  OFFSET(t1000_host_api, reply, 64);            \
  SIZE(t1000_plugin_api, 48);                   \
  OFFSET(t1000_plugin_api, struct_size, 0);     \
  OFFSET(t1000_plugin_api, reserved, 4);        \
  OFFSET(t1000_plugin_api, start, 8);           \
  OFFSET(t1000_plugin_api, stop, 16);           \
  OFFSET(t1000_plugin_api, on_event, 24);       \
  OFFSET(t1000_plugin_api, on_command, 32);     \
  OFFSET(t1000_plugin_api, get_extension, 40);  \
  SIZE(t1000_entry, 56);                        \
  OFFSET(t1000_entry, struct_size, 0);          \
  OFFSET(t1000_entry, interface_min, 4);        \
  OFFSET(t1000_entry, interface_max, 8);        \
  OFFSET(t1000_entry, reserved, 12);            \
  OFFSET(t1000_entry, id, 16);                  \
  OFFSET(t1000_entry, version, 32);             \
  OFFSET(t1000_entry, create, 48);              \
  SIZE(t1000_pixels, 24);                       \
  OFFSET(t1000_pixels, data, 0);                \
  OFFSET(t1000_pixels, stride, 8);              \
  OFFSET(t1000_pixels, width, 16);              \
  OFFSET(t1000_pixels, height, 20);             \
  SIZE(t1000_picture, 72);                      \
  OFFSET(t1000_picture, time_us, 0);            \
  OFFSET(t1000_picture, page, 8);               \
  OFFSET(t1000_picture, scale, 32);             \
  OFFSET(t1000_picture, list, 40);              \
  OFFSET(t1000_picture, list_x, 64);            \
  OFFSET(t1000_picture, list_y, 68);            \
  SIZE(t1000_picture_notice, 24);               \
  OFFSET(t1000_picture_notice, kind, 0);        \
  OFFSET(t1000_picture_notice, reserved, 4);    \
  OFFSET(t1000_picture_notice, time_us, 8);     \
  OFFSET(t1000_picture_notice, width, 16);      \
  OFFSET(t1000_picture_notice, height, 20);     \
  SIZE(t1000_pictures_api, 40);                 \
  OFFSET(t1000_pictures_api, struct_size, 0);   \
  OFFSET(t1000_pictures_api, reserved, 4);      \
  OFFSET(t1000_pictures_api, follow, 8);        \
  OFFSET(t1000_pictures_api, unfollow, 16);     \
  OFFSET(t1000_pictures_api, take, 24);         \
  OFFSET(t1000_pictures_api, release, 32);      \
  SIZE(t1000_sound, 32);                        \
  OFFSET(t1000_sound, time_us, 0);              \
  OFFSET(t1000_sound, samples, 8);              \
  OFFSET(t1000_sound, rate, 16);                \
  OFFSET(t1000_sound, channels, 20);            \
  OFFSET(t1000_sound, frames, 24);              \
  OFFSET(t1000_sound, reserved, 28);            \
  SIZE(t1000_sound_api, 24);                    \
  OFFSET(t1000_sound_api, struct_size, 0);      \
  OFFSET(t1000_sound_api, reserved, 4);         \
  OFFSET(t1000_sound_api, listen, 8);           \
  OFFSET(t1000_sound_api, unlisten, 16);        \
  SIZE(t1000_page_log_api, 24);                 \
  OFFSET(t1000_page_log_api, struct_size, 0);   \
  OFFSET(t1000_page_log_api, reserved, 4);      \
  OFFSET(t1000_page_log_api, follow, 8);        \
  OFFSET(t1000_page_log_api, unfollow, 16);

#endif /* T1000_TESTS_UNIT_PLUGIN_LAYOUT_H_ */
