// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! A real T1000 with guests, and agents that use it over MCP. Needs `$T1000` and
//! `$T1000_MCP_STDIO`, so it only runs through ctest, as `integration.mcp`.

mod support;

use rmcp::service::ClientLifecycleMode;
use serde_json::{Value, json};
use support::{
    Home, Pages, SECRET, Video, current, guests, has_recorder, read_files, read_video, reference,
    wait_for_video, within,
};

const TOOLS: [&str; 23] = [
    "certificate_accept",
    "clipboard",
    "download",
    "element_read",
    "events_read",
    "help",
    "login_answer",
    "page_act",
    "page_answer",
    "page_inspect",
    "page_mouse",
    "page_read",
    "page_run",
    "page_screenshot",
    "session_close",
    "session_list",
    "session_open",
    "tab_close",
    "tab_emulate",
    "tab_go",
    "tab_goto",
    "tab_open",
    "wait",
];

/// Those of the recorder.
const RECORDER_TOOLS: [&str; 9] = [
    "recording_compare",
    "recording_delete",
    "recording_list",
    "recording_picture",
    "recording_search",
    "recording_start",
    "recording_step",
    "recording_steps",
    "recording_stop",
];

fn all_tools() -> Vec<&'static str> {
    let mut tools = TOOLS.to_vec();
    if has_recorder() {
        tools.extend(RECORDER_TOOLS);
        tools.sort_unstable();
    }
    tools
}

/// Independent expected exposure of the real command inventory, not adapter data.
const MERGED_COMMANDS: &[(&str, &str, &str, &str)] = &[
    ("page.act", "page_act", "action", ""),
    ("page.press", "page_act", "action", "press-keys"),
    ("page.type", "page_act", "action", "type"),
    ("page.scroll", "page_act", "action", "scroll"),
    ("page.click", "page_mouse", "action", "click"),
    ("page.move", "page_mouse", "action", "move"),
    ("page.drag", "page_mouse", "action", "drag"),
    ("page.measure", "page_inspect", "what", "measure"),
    ("console.read", "page_inspect", "what", "console"),
    ("network.list", "page_inspect", "what", "network-list"),
    ("network.read", "page_inspect", "what", "network-read"),
    ("tab.back", "tab_go", "action", "back"),
    ("tab.forward", "tab_go", "action", "forward"),
    ("tab.reload", "tab_go", "action", "reload"),
    ("tab.stop", "tab_go", "action", "stop"),
    ("tab.emulate", "tab_emulate", "action", "settings"),
    ("tab.resize", "tab_emulate", "action", "resize"),
    ("dialog.answer", "page_answer", "action", "dialog"),
    ("popup.accept", "page_answer", "action", "popup-accept"),
    ("popup.refuse", "page_answer", "action", "popup-refuse"),
    ("files.answer", "page_answer", "action", "files"),
    ("files.refuse", "page_answer", "action", "files-refuse"),
    ("help.ask", "help", "action", "ask"),
    ("help.status", "help", "action", "status"),
    ("help.withdraw", "help", "action", "withdraw"),
    ("blindfold.on", "help", "action", "blindfold-on"),
    ("blindfold.off", "help", "action", "blindfold-off"),
    ("download.list", "download", "action", "list"),
    ("download.read", "download", "action", "read"),
    ("download.remove", "download", "action", "remove"),
    ("clipboard.read", "clipboard", "action", "read"),
    ("clipboard.write", "clipboard", "action", "write"),
];

fn hidden_names() -> Vec<String> {
    MERGED_COMMANDS
        .iter()
        .filter(|(command, tool, _, _)| command.replace('.', "_") != *tool)
        .flat_map(|(command, _, _, _)| [command.to_string(), command.replace('.', "_")])
        .collect()
}

fn assert_public_prose(text: &str, hidden: &[String]) {
    for name in hidden {
        assert!(!text.contains(name), "hidden name {name:?} in {text:?}");
    }
}

/// Visit schema positions only: a literal object may itself have a description.
fn assert_schema_prose(schema: &Value, hidden: &[String]) {
    if let Some(text) = schema.get("description").and_then(Value::as_str) {
        assert_public_prose(text, hidden);
    }
    for key in [
        "properties",
        "$defs",
        "definitions",
        "patternProperties",
        "dependentSchemas",
    ] {
        if let Some(children) = schema.get(key).and_then(Value::as_object) {
            for child in children.values() {
                assert_schema_prose(child, hidden);
            }
        }
    }
    for key in [
        "items",
        "additionalProperties",
        "not",
        "if",
        "then",
        "else",
        "contains",
        "propertyNames",
        "unevaluatedProperties",
        "unevaluatedItems",
    ] {
        if let Some(child) = schema.get(key) {
            assert_schema_prose(child, hidden);
        }
    }
    for key in ["allOf", "anyOf", "oneOf", "prefixItems"] {
        if let Some(children) = schema.get(key).and_then(Value::as_array) {
            for child in children {
                assert_schema_prose(child, hidden);
            }
        }
    }
}

#[test]
fn schema_prose_scan_skips_literals_but_checks_nested_descriptions() {
    let hidden = hidden_names();
    assert_schema_prose(
        &json!({"default": {"description": "page_click"},
        "enum": ["page.click"], "examples": [{"description": "page_click"}],
        "properties": {"text": {"description": "Visible text."}}}),
        &hidden,
    );
    for schema in [
        json!({"properties": {"path": {"items": {"description": "page_click"}}}}),
        json!({"allOf": [{"$defs": {"x": {"description": "page.click"}}}]}),
    ] {
        assert!(std::panic::catch_unwind(|| assert_schema_prose(&schema, &hidden)).is_err());
    }
}

#[test]
fn instructions_only_name_current_tools() {
    let instructions = include_str!("../src/instructions.txt");
    assert!(instructions.lines().count() <= 15);
    assert_public_prose(instructions, &hidden_names());
    assert!(!instructions.contains("page_act/press"));
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn real_command_inventory_has_public_tools_actions_and_prose() {
    let home = Home::new();
    let t1000 = home.start_t1000_with_person().await;
    let agent = home.connect("inventory").await;
    let inventory = agent.as_person("command.list", json!({})).await;
    let tools = agent.tools().await;
    let mut mapped = std::collections::BTreeSet::new();
    let mut seen_merged = std::collections::BTreeSet::new();
    let mut seen_recording = std::collections::BTreeSet::new();
    for command in inventory["commands"].as_array().expect("real command.list") {
        if command["audience"] != "agent" {
            continue;
        }
        let name = command["name"].as_str().unwrap();
        let alias = name.replace('.', "_");
        let mapping = MERGED_COMMANDS.iter().find(|(old, _, _, _)| *old == name);
        let public = mapping.map_or(alias.as_str(), |(_, tool, _, _)| *tool);
        assert!(
            TOOLS.contains(&public)
                || RECORDER_TOOLS.contains(&public)
                || ["person_call", "person_heard"].contains(&public),
            "unmapped agent command {name}"
        );
        let tool = tools
            .iter()
            .find(|tool| tool.name == public)
            .unwrap_or_else(|| panic!("{name} has no listed tool {public}"));
        mapped.insert(public.to_owned());
        if name.starts_with("recording.") {
            seen_recording.insert(alias.clone());
        }
        if let Some((_, _, selector, fixed)) = mapping {
            seen_merged.insert(name);
            let actions: Vec<&str> = if fixed.is_empty() {
                command["schema"]["properties"]["action"]["enum"]
                    .as_array()
                    .unwrap()
                    .iter()
                    .map(|value| value.as_str().unwrap())
                    .collect()
            } else {
                vec![fixed]
            };
            let description = tool.description.as_deref().unwrap();
            let required: Vec<_> = command["schema"]["required"]
                .as_array()
                .unwrap()
                .iter()
                .map(|value| value.as_str().unwrap())
                .filter(|field| field != selector)
                .collect();
            for action in actions {
                assert!(
                    tool.input_schema["properties"][selector]["enum"]
                        .as_array()
                        .unwrap()
                        .contains(&json!(action)),
                    "{name}: missing {action}"
                );
                let line = description
                    .lines()
                    .find(|line| {
                        line.split(": needs ").next().is_some_and(|labels| {
                            labels
                                .split('/')
                                .any(|label| label == format!("{action:?}"))
                        })
                    })
                    .unwrap_or_else(|| {
                        panic!("{name}: no requirements for {action} in {description}")
                    });
                let needs = line
                    .split_once(": needs ")
                    .unwrap()
                    .1
                    .split('.')
                    .next()
                    .unwrap();
                let expected = if required.is_empty() {
                    "no parameters".to_owned()
                } else {
                    required.join(", ")
                };
                assert_eq!(needs, expected, "{name}: {action}");
            }
            if alias != public {
                assert!(
                    tools.iter().all(|tool| tool.name != alias),
                    "{alias} still listed"
                );
            }
        }
    }
    assert_eq!(seen_merged.len(), MERGED_COMMANDS.len());
    if has_recorder() {
        assert_eq!(
            seen_recording,
            RECORDER_TOOLS.iter().map(|name| name.to_string()).collect()
        );
    }
    assert_eq!(
        mapped,
        tools.iter().map(|tool| tool.name.to_string()).collect()
    );
    let hidden = hidden_names();
    for tool in tools {
        assert_public_prose(tool.description.as_deref().unwrap_or(""), &hidden);
        assert_schema_prose(&Value::Object((*tool.input_schema).clone()), &hidden);
    }
    instructions_only_name_current_tools();
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn merged_and_legacy_clipboard_routes_read_back_the_written_text() {
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("clipboard").await;
    let (session, _) = agent.open_tab().await;
    for legacy in [false, true] {
        let text = if legacy {
            "Legacy clipboard text"
        } else {
            "Merged clipboard text"
        };
        let mut write = json!({"session": session, "text": text, "html": format!("<b>{text}</b>")});
        let mut read = json!({"session": session});
        let (write_tool, read_tool) = if legacy {
            ("clipboard_write", "clipboard_read")
        } else {
            write["action"] = "write".into();
            read["action"] = "read".into();
            ("clipboard", "clipboard")
        };
        agent.result(write_tool, write).await;
        // Text is a content block, not structuredContent, just like page text.
        let copied = agent.call(read_tool, read).await;
        assert_eq!(copied.is_error, Some(false), "{copied:?}");
        assert_eq!(copied.content.last().unwrap().as_text().unwrap().text, text);
        let metadata: Value =
            serde_json::from_str(&copied.content[0].as_text().unwrap().text).unwrap();
        assert_eq!(metadata["html"], format!("<b>{text}</b>"), "{copied:?}");
    }
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn merged_mouse_and_legacy_calls_reach_the_page() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("mouse").await;
    let (_, tab) = agent.open_tab().await;
    agent
        .result("tab_goto", json!({"tab": tab, "url": pages.url("/")}))
        .await;
    for legacy in [false, true] {
        let observe = r#"globalThis.mouseLog = [];
          for (const kind of ['click', 'mousemove', 'mousedown', 'mouseup']) {
            document.addEventListener(kind, e => mouseLog.push(`${e.type}:${e.clientX},${e.clientY}`));
          }
          true"#;
        agent
            .result("page_run", json!({"tab": tab, "script": observe}))
            .await;
        for (action, mut arguments) in [
            ("click", json!({"tab": tab, "x": 12, "y": 12})),
            ("move", json!({"tab": tab, "x": 22, "y": 22})),
            (
                "drag",
                json!({"tab": tab, "x": 32, "y": 32, "to_x": 42, "to_y": 42}),
            ),
        ] {
            let tool = if legacy {
                format!("page_{action}")
            } else {
                arguments["action"] = action.into();
                "page_mouse".to_owned()
            };
            agent.result(&tool, arguments).await;
        }
        let observed = agent
            .result("page_run", json!({"tab": tab, "script": "mouseLog"}))
            .await;
        for event in [
            "click:12,12",
            "mousemove:22,22",
            "mousedown:32,32",
            "mouseup:42,42",
        ] {
            assert!(
                observed["value"]
                    .as_array()
                    .unwrap()
                    .contains(&json!(event)),
                "{observed}"
            );
        }
    }
    let missing = agent
        .error(
            "page_mouse",
            json!({"action": "drag", "tab": tab, "x": 1, "y": 2}),
        )
        .await;
    assert_eq!(
        missing,
        "page_mouse \"drag\" needs to_x and to_y. (error: bad-parameters)"
    );
    let extra = agent
        .error(
            "page_mouse",
            json!({"action": "move", "tab": tab, "x": 1, "y": 2, "count": 2}),
        )
        .await;
    assert!(extra.contains("does not take count; takes "), "{extra}");
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn merged_keyboard_and_scroll_keep_their_page_effects() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("input").await;
    let (_, tab) = agent.open_tab().await;
    for legacy in [false, true] {
        let page = agent
            .page(
                "tab_goto",
                json!({"tab": tab, "url": pages.url("/form"), "read": true}),
            )
            .await;
        let name = reference(&page, "textbox \"Name\"");
        agent
            .result(
                "page_act",
                json!({"tab": tab, "ref": name, "action": "set-value", "value": ""}),
            )
            .await;
        agent
            .result(
                "page_act",
                json!({"tab": tab, "ref": name, "action": "focus"}),
            )
            .await;
        for (action, mut given) in [
            ("type", json!({"tab": tab, "text": "tea"})),
            ("press-keys", json!({"tab": tab, "keys": "Control+a"})),
            ("type", json!({"tab": tab, "text": "Ann"})),
        ] {
            let tool = if legacy {
                if action == "type" {
                    "page_type"
                } else {
                    "page_press"
                }
            } else {
                given["action"] = action.into();
                "page_act"
            };
            agent.result(tool, given).await;
        }
        agent
            .page(
                "wait",
                json!({"tab": tab, "until": "element", "role": "textbox", "text": "Ann"}),
            )
            .await;
        let shown = agent
            .page("page_read", json!({"tab": tab, "full": true}))
            .await;
        assert!(
            shown.contains("textbox \"Name\"") && shown.contains(": \"Ann\""),
            "{shown}"
        );
        agent
            .page(
                "tab_goto",
                json!({"tab": tab, "url": pages.url("/scroll"), "read": true}),
            )
            .await;
        let mut given = json!({"tab": tab, "down": 400});
        let tool = if legacy {
            "page_scroll"
        } else {
            given["action"] = "scroll".into();
            "page_act"
        };
        let scrolled = agent.result(tool, given).await;
        agent
            .page(
                "wait",
                json!({"tab": tab, "until": "element", "role": "status", "text": "scrolled"}),
            )
            .await;
        let shown = agent
            .result(
                "page_run",
                json!({"tab": tab, "script": "window.scrollY > 0"}),
            )
            .await;
        assert_eq!(
            shown["value"], true,
            "legacy={legacy}, scroll={scrolled}, observed={shown}"
        );
    }
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn merged_help_preserves_privacy_status_and_withdrawal() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("help").await;
    let (session, tab) = agent.open_tab().await;
    agent
        .page(
            "tab_goto",
            json!({"tab": tab, "url": pages.url("/"), "read": true}),
        )
        .await;
    agent
        .result(
            "help",
            json!({"action": "blindfold-on", "session": session}),
        )
        .await;
    assert!(
        agent
            .error("page_read", json!({"tab": tab}))
            .await
            .ends_with("(error: blindfolded)")
    );
    agent
        .result(
            "help",
            json!({"action": "blindfold-off", "session": session}),
        )
        .await;
    assert!(
        agent
            .page("page_read", json!({"tab": tab, "full": true}))
            .await
            .contains("Hello")
    );
    let request = json!({"action": "ask", "session": session, "reason": "Sign in", "private": true, "seconds": 0});
    assert_eq!(agent.result("help", request).await["state"], "waiting");
    assert!(
        agent
            .error("page_read", json!({"tab": tab}))
            .await
            .ends_with("(error: blindfolded)")
    );
    let status = agent
        .result("help", json!({"action": "status", "session": session}))
        .await;
    assert_eq!(status["state"], "waiting");
    let withdrawn = agent
        .result("help", json!({"action": "withdraw", "session": session}))
        .await;
    assert_eq!(withdrawn["state"], "withdrawn");
    agent
        .result("session_close", json!({"session": session}))
        .await;
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn merged_and_legacy_dialog_answers_unblock_the_page() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("dialogs").await;
    let (_, tab) = agent.open_tab().await;
    let page = agent
        .page(
            "tab_goto",
            json!({"tab": tab, "url": pages.url("/order"), "read": true}),
        )
        .await;
    let order = reference(&page, "button \"Order\"");
    for (legacy, accept, shown) in [(false, false, "Kept"), (true, true, "Ordered")] {
        let opened = agent
            .result(
                "page_act",
                json!({"tab": tab, "ref": order, "action": "press"}),
            )
            .await;
        assert_eq!(opened["dialog"]["text"], "Go on?");
        let mut given = json!({"tab": tab, "accept": accept, "dialog": opened["dialog"]["dialog"]});
        let tool = if legacy {
            "dialog_answer"
        } else {
            given["action"] = "dialog".into();
            "page_answer"
        };
        agent.result(tool, given).await;
        let page = agent
            .page(
                "wait",
                json!({"tab": tab, "until": "element", "text": shown}),
            )
            .await;
        assert!(page.contains(shown), "{page}");
    }
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn merged_emulation_keeps_settings_resize_and_reset_effects() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("emulation").await;
    let (_, tab) = agent.open_tab().await;
    agent
        .page(
            "tab_goto",
            json!({"tab": tab, "url": pages.url("/"), "read": true}),
        )
        .await;
    let script =
        json!({"tab": tab, "script": "matchMedia('(prefers-color-scheme: dark)').matches"});
    let original = agent.result("page_run", script.clone()).await["value"].clone();
    for (color, dark) in [("dark", true), ("light", false)] {
        agent
            .result(
                "tab_emulate",
                json!({"action": "settings", "tab": tab, "color_scheme": color}),
            )
            .await;
        assert_eq!(
            agent.result("page_run", script.clone()).await["value"],
            dark
        );
    }
    agent.result("tab_emulate", json!({"tab": tab})).await;
    assert_eq!(agent.result("page_run", script).await["value"], original);
    for (legacy, width, height) in [(false, 390, 844), (true, 640, 480)] {
        let mut arguments = json!({"tab": tab, "width": width, "height": height, "scale": 2});
        let tool = if legacy {
            "tab_resize"
        } else {
            arguments["action"] = "resize".into();
            "tab_emulate"
        };
        agent.result(tool, arguments).await;
        let actual = agent
            .result(
                "page_run",
                json!({"tab": tab, "script": "[innerWidth, innerHeight]"}),
            )
            .await;
        assert_eq!(actual["value"], json!([width, height]), "{actual}");
        // AX root bounds are optional in an incremental resize update. A reload
        // gives a fresh root while keeping the resized viewport.
        let page = agent
            .page(
                "tab_go",
                json!({"tab": tab, "action": "reload", "read": true}),
            )
            .await;
        assert!(
            page.contains(&format!("viewport {width}x{height}")),
            "{page}"
        );
    }
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn advertised_limits_do_not_weaken_command_validation() {
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("schema").await;
    let tools = agent.tools().await;
    assert_eq!(agent.tool_names().await, all_tools());
    let resize = tools
        .iter()
        .find(|tool| tool.name == "tab_emulate")
        .unwrap();
    let width = &resize.input_schema["properties"]["width"];
    assert_eq!(width["minimum"], 1);
    assert!(width.get("maximum").is_none(), "{width}");
    assert_eq!(resize.input_schema["properties"]["scale"]["maximum"], 8);
    for name in [
        "page_inspect",
        "page_read",
        "element_read",
        "page_screenshot",
    ] {
        let tool = tools.iter().find(|tool| tool.name == name).unwrap();
        assert_eq!(
            tool.annotations.as_ref().unwrap().read_only_hint,
            Some(true)
        );
    }
    let (session, tab) = agent.open_tab().await;
    for width in [0_i64, 2147483648_i64] {
        let error = agent
            .error(
                "tab_emulate",
                json!({"action": "resize", "tab": tab, "width": width, "height": 800}),
            )
            .await;
        assert!(error.ends_with("(error: bad-parameters)"), "{error}");
        assert!(error.starts_with("tab_emulate \"resize\":"), "{error}");
    }
    agent
        .result("session_close", json!({"session": session}))
        .await;
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_opens_a_page() {
    let before = guests();
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("agent").await;
    assert_eq!(agent.tool_names().await, all_tools());

    let (session, tab) = agent.open_tab().await;
    let page = json!({"tab": tab, "url": pages.url("/")});
    let result = agent.result("tab_goto", page).await;
    assert_eq!(result, json!({"status": 200, "title": "A page"}));
    let list = agent.result("session_list", json!({})).await;
    assert_eq!(list["sessions"][0]["tabs"][0]["title"], "A page");
    // A new tab can go to a page at once. It is there also if nothing comes.
    let there = json!({"session": session, "url": pages.url("/"), "read": true});
    let page = agent.page("tab_open", there).await;
    assert!(page.starts_with("Page: \"A page\""), "{page}");
    let nowhere = json!({"session": session, "url": "http://127.0.0.1:1/"});
    let error = agent.error("tab_open", nowhere).await;
    let told = "The tab is open all the same: t-";
    assert!(error.contains(told), "{error}");
    // Every agent reads this at each start, so it has to be short.
    assert_eq!(list["sessions"][0]["protected"], true);
    let opened = agent.result("session_open", json!({})).await;
    let other = json!({"session": opened["session"]});
    assert!(opened["seed"].as_u64() > Some(0));
    assert_eq!(
        opened,
        json!({"session": opened["session"], "seed": opened["seed"], "protected": true})
    );
    agent.result("session_close", other).await;

    let error = agent.error("tab_goto", json!({"tab": tab})).await;
    assert_eq!(
        error,
        "The parameter \"url\" is missing. (error: bad-parameters)"
    );
    let error = agent.error("tab_close", json!({"tab": "t-none"})).await;
    assert!(error.contains("session_list"), "{error}");
    assert!(error.ends_with("(error: unknown-tab)"), "{error}");

    agent
        .result("session_close", json!({"session": session}))
        .await;
    t1000.stop().await;
    assert!(!home.access_file().exists());
    assert_eq!(guests(), before);
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_gets_a_translated_hint_but_unchanged_page_words() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("agent").await;
    let (session, tab) = agent.open_tab().await;
    agent
        .result("tab_goto", json!({"tab": tab, "url": pages.url("/words")}))
        .await;
    let page = agent
        .page("page_read", json!({"tab": tab, "characters": 60}))
        .await;
    assert!(
        page.matches("page.read session.open").count() >= 2,
        "{page}"
    );
    assert!(!page.contains("page_read session_open"), "{page}");
    let hint = format!("page_read({{tab: {}, from: ", json!(tab));
    let from_at = page.find(&hint).expect("translated continuation hint") + hint.len();
    let from = page[from_at..]
        .split('}')
        .next()
        .unwrap()
        .parse::<usize>()
        .unwrap();
    assert_eq!(from, 3, "{page}");
    assert!(!page.contains("Read on with page.read"), "{page}");
    let following = agent
        .page(
            "page_read",
            json!({"tab": tab, "from": from, "characters": 60}),
        )
        .await;
    assert!(following.contains("- text: Paragraph 1"), "{following}");
    assert!(!following.contains("cannot be continued"), "{following}");
    agent
        .result("session_close", json!({"session": session}))
        .await;
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn two_agents_work_at_the_same_time() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let one = home.connect("one").await;
    let two = home.connect_through_stdio("two", current()).await;
    let ((session, tab), (other_session, other_tab)) = tokio::join!(one.open_tab(), two.open_tab());
    assert_ne!(session, other_session);

    let held = one.error("tab_goto", json!({"tab": tab, "url": pages.url("/held")}));
    let meanwhile = async {
        pages.wait_until_held().await;
        let page = json!({"tab": other_tab, "url": pages.url("/")});
        assert_eq!(two.result("tab_goto", page).await["title"], "A page");
        // The other agent can use the first one's tab, too.
        let page = json!({"tab": tab, "url": pages.url("/")});
        assert_eq!(two.result("tab_goto", page).await["title"], "A page");
    };
    let (error, ()) = tokio::join!(held, meanwhile);
    assert!(error.contains("tab_goto"), "{error}");
    assert!(error.ends_with("(error: superseded)"), "{error}");
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn open_calls_are_answered_when_t1000_stops() {
    let before = guests();
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let direct = home.connect("direct").await;
    let wrapped = home.connect_through_stdio("wrapped", current()).await;
    let (_, tab) = direct.open_tab().await;
    let (_, other_tab) = wrapped.open_tab().await;
    let stop = async {
        pages.wait_until_held().await;
        pages.wait_until_held().await;
        t1000.ask_to_stop().await;
    };
    let url = pages.url("/held");
    let (error, other_error, ()) = tokio::join!(
        direct.error("tab_goto", json!({"tab": tab, "url": url})),
        wrapped.error("tab_goto", json!({"tab": other_tab, "url": url})),
        stop,
    );
    assert!(error.ends_with("(error: shutting-down)"), "{error}");
    assert_eq!(error, other_error);
    t1000.finish().await;
    assert_eq!(guests(), before);
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn wrapper_goes_on_when_t1000_starts_again() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let mut agents = Vec::new();
    for lifecycle in [current(), ClientLifecycleMode::Initialize] {
        let agent = home.connect_through_stdio("agent", lifecycle).await;
        assert_eq!(agent.tool_names().await, all_tools());
        agents.push(agent);
    }
    let old = (home.access("url"), home.access("token"));
    // Keeps the new T1000 from getting the same port.
    t1000.stop().await;
    let address = old.0.strip_prefix("http://").unwrap().strip_suffix("/mcp");
    let _taken = tokio::net::TcpListener::bind(address.unwrap())
        .await
        .unwrap();

    let t1000 = home.start_t1000().await;
    assert_ne!(home.access("url"), old.0);
    assert_ne!(home.access("token"), old.1);
    for agent in &agents {
        let (_, tab) = agent.open_tab().await;
        let page = json!({"tab": tab, "url": pages.url("/")});
        assert_eq!(agent.result("tab_goto", page).await["title"], "A page");
    }
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn a_person_helps_and_takes_control() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000_with_person().await;
    let agent = home.connect_through_stdio("agent", current()).await;
    let (session, tab) = agent.open_tab().await;
    let in_session = json!({"session": session});

    let help = json!({"action": "ask", "session": session, "reason": "Open the page you like.", "seconds": 0});
    assert_eq!(agent.result("help", help).await["state"], "waiting");
    let page = json!({"tab": tab, "url": pages.url("/")});
    let error = agent.error("tab_goto", page.clone()).await;
    assert!(error.contains("help with \"withdraw\""), "{error}");
    assert!(error.ends_with("(error: not-in-control)"), "{error}");
    let until_ended = json!({"tab": tab, "until": "help-ended"});
    let work = async {
        agent.as_person("control.take", in_session.clone()).await;
        assert_eq!(
            agent.as_person("tab.goto", page.clone()).await["title"],
            "A page"
        );
        agent.as_person("control.give", in_session.clone()).await;
    };
    let (ended, ()) = tokio::join!(agent.result("wait", until_ended), work);
    assert_eq!(ended["state"], "given");
    assert_eq!(ended["holder"], "Ann");
    assert_eq!(ended["actions"][0]["event"], "page.loaded");
    // The agent has control again.
    assert_eq!(
        agent.result("tab_goto", page.clone()).await["title"],
        "A page"
    );

    // Nobody has asked this time.
    agent.as_person("control.take", in_session.clone()).await;
    let error = agent.error("tab_goto", page.clone()).await;
    assert!(
        error.starts_with("A person has control. Wait with until \"help-ended\"."),
        "{error}"
    );
    agent.as_person("control.give", in_session.clone()).await;
    let status = agent
        .result("help", json!({"action": "status", "session": session}))
        .await;
    assert_eq!(status["state"], "given");
    assert_eq!(agent.result("tab_goto", page).await["title"], "A page");
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn only_a_person_pastes_what_they_copied_in_private() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000_with_person().await;
    let agent = home.connect("agent").await;
    let (session, tab) = agent.open_tab().await;
    let in_session = json!({"session": session});
    let to_paste = json!({"tab": tab, "url": pages.url("/paste"), "read": true});
    let page = agent.page("tab_goto", to_paste).await;
    let act =
        |name: &str, action| json!({"tab": tab, "ref": reference(&page, name), "action": action});
    let field = act("\"Field\"", "focus");
    let button = act("button \"Paste here", "press");
    let paste = json!({"tab": tab, "keys": "Control+v"});
    let opened = agent.result("tab_open", in_session.clone()).await;
    let private_tab = &opened["tab"];
    agent.result("blindfold_on", in_session.clone()).await;

    agent.as_person("control.take", in_session.clone()).await;
    let private = json!({"tab": private_tab, "url": pages.url("/private"), "read": true});
    let private = agent.text_as_person("tab.goto", private).await;
    let copy = reference(&private, "button \"Copy it");
    let copy = json!({"tab": private_tab, "ref": copy, "action": "press"});
    let copy_it = async || {
        let other = json!({"session": session, "text": "something else"});
        agent.as_person("clipboard.write", other).await;
        agent.as_person("page.act", copy.clone()).await;
        for attempt in 0.. {
            let copied = agent
                .text_as_person("clipboard.read", in_session.clone())
                .await;
            if copied == SECRET {
                break;
            }
            assert!(attempt < 100, "{copied}");
            tokio::time::sleep(std::time::Duration::from_millis(100)).await;
        }
    };
    copy_it().await;
    let mut told = Vec::new();
    for (tool, arguments) in [
        ("page_act", field.clone()),
        ("page_press", paste.clone()),
        ("page_act", button.clone()),
    ] {
        told.push(agent.call(tool, arguments).await);
    }
    for refused in &told {
        assert_eq!(refused.is_error, Some(true), "{refused:?}");
    }
    let see = json!({"tab": tab});
    let page = agent.text_as_person("page.read", see.clone()).await;
    assert!(!page.contains(SECRET), "{page}");

    // The person gets it both ways, after copying it again. One after the other:
    // the button takes the focus, and a busy page gets to the keys only later.
    copy_it().await;
    agent.as_person("page.act", field).await;
    let typed = format!("]: \"{SECRET}\"");
    let read = format!("Got <{SECRET}>");
    for (command, arguments, shown) in [("page.press", paste, typed), ("page.act", button, read)] {
        agent.as_person(command, arguments).await;
        for attempt in 0.. {
            let page = agent.text_as_person("page.read", see.clone()).await;
            if page.contains(&shown) {
                break;
            }
            assert!(attempt < 100, "{page}");
            tokio::time::sleep(std::time::Duration::from_millis(100)).await;
        }
    }
    for tab in [&tab, private_tab] {
        let home_page = json!({"tab": tab, "url": pages.url("/")});
        agent.as_person("tab.goto", home_page).await;
    }
    agent.as_person("control.give", in_session.clone()).await;
    told.push(agent.call("events_read", in_session).await);
    told.push(agent.call("page_read", see).await);
    let told = serde_json::to_string(&told).unwrap();
    assert!(!told.contains(SECRET), "{told}");
    let heard = agent.heard().await;
    assert!(!heard.contains(SECRET), "{heard}");
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_finds_what_is_wrong_with_a_page() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("agent").await;
    let (_, tab) = agent.open_tab().await;
    let in_tab = json!({"tab": tab});
    let goto = json!({"tab": tab, "url": pages.url("/stock-page")});
    agent.result("tab_goto", goto).await;
    // Waits until the page has its answer.
    let look = json!({"tab": tab, "script": "stock.catch(() => 'nothing')"});
    let nothing = agent.result("page_run", look.clone()).await;
    assert_eq!(nothing["value"], "nothing");

    // The error is from before the first question. Requests are not told then.
    let errors = json!({"tab": tab, "what": "console", "level": "error"});
    let said = agent.result("page_inspect", errors.clone()).await;
    let error = said["messages"].to_string();
    assert!(error.contains("no stock"), "{said}");
    assert!(error.contains("/stock-page:3:"), "it says where: {said}");
    let color = async || {
        let page = agent.page("page_read", in_tab.clone()).await;
        let heading = json!({"tab": tab, "ref": reference(&page, "heading \"Stock"),
            "styles": "color"});
        let read = agent.result("element_read", heading).await;
        read["styles"]["color"].clone()
    };
    let wrong = color().await;
    let where_it_is = pages.url("/stock.css:2");
    assert_eq!(
        wrong,
        json!({"value": "rgb(255, 0, 0)", "rule": "h1", "at": where_it_is})
    );
    let first = agent
        .result("page_inspect", json!({"tab": tab, "what": "network-list"}))
        .await;
    assert!(
        first["note"]
            .as_str()
            .unwrap()
            .contains("tab_go with \"reload\""),
        "{first}"
    );

    agent.result("tab_reload", in_tab.clone()).await;
    agent.result("page_run", look.clone()).await;
    let measured = agent
        .result("page_inspect", json!({"tab": tab, "what": "measure"}))
        .await;
    assert!(measured["times"]["loaded"].is_u64(), "{measured}");
    let failed = json!({"tab": tab, "what": "network-list", "failed": true, "text": "/stock"});
    let list = agent.result("page_inspect", failed.clone()).await;
    assert_eq!(list["requests"][0]["status"], 500, "{list}");
    let request = &list["requests"][0]["request"];
    let headers = json!({"tab": tab, "what": "network-read", "request": request});
    let headers = agent.result("page_inspect", headers).await;
    assert_eq!(headers["received"]["content-length"], "17", "{headers}");
    let ask = "return await (await fetch('/stock')).text()";
    let ask = json!({"tab": tab, "script": ask});
    let told = agent.result("page_run", ask).await;
    assert_eq!(told["value"], "The shelf is gone");

    pages.repair();
    agent.result("tab_reload", in_tab.clone()).await;
    assert_eq!(agent.result("page_run", look).await["value"], 3);
    assert_eq!(color().await["value"], "rgb(0, 128, 0)");
    let list = agent.result("page_inspect", failed).await;
    assert_eq!(list["requests"], json!([]));
    let said = agent.result("page_inspect", errors).await;
    assert_eq!(said["messages"], json!([]));
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_finds_its_way() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000_with_person().await;
    let agent = home.connect("agent").await;
    let (session, tab) = agent.open_tab().await;
    // The text of all that a call returns, which has to work.
    let all_of = async |tool: &str, arguments: Value| {
        let result = agent.call(tool, arguments).await;
        assert_eq!(result.is_error, Some(false), "{tool}: {result:?}");
        serde_json::to_string(&result.content).unwrap()
    };
    let in_tab = json!({"tab": tab});
    let back = agent
        .error("tab_go", json!({"tab": tab, "action": "back"}))
        .await;
    assert!(back.ends_with("(error: no-such-page)"), "{back}");

    let (links, welcome) = (pages.url("/links"), pages.url("/welcome?you"));
    let start = json!({"tab": tab, "url": links, "read": true});
    let page = agent.page("tab_goto", start).await;
    let link = json!({"tab": tab, "ref": reference(&page, "link \"Go in"),
        "action": "press", "read": true});
    let arrived = all_of("page_act", link).await;
    assert!(
        arrived.contains("you") && arrived.contains(&welcome),
        "{arrived}"
    );
    let again = all_of("page_read", in_tab.clone()).await;
    assert!(!again.contains(&welcome), "told already: {again}");
    let read = |action| json!({"tab": tab, "read": true, "action": action});
    let before = all_of("tab_go", read("back")).await;
    assert!(
        before.contains("Go in") && before.contains(&links),
        "{before}"
    );
    let after = all_of("tab_go", read("forward")).await;
    assert!(
        after.contains("Welcome") && after.contains(&welcome),
        "{after}"
    );
    let reloaded = agent
        .result("tab_go", json!({"tab": tab, "action": "reload"}))
        .await;
    assert_eq!(
        reloaded,
        json!({"status": 200, "title": "Welcome",
        "note": "The references from before are gone. Use read: true, or read the page again with page_read."})
    );

    let held = agent.error("tab_goto", json!({"tab": tab, "url": pages.url("/held")}));
    let stop = async {
        pages.wait_until_held().await;
        agent
            .result("tab_go", json!({"tab": tab, "action": "stop"}))
            .await
    };
    let (held, stopped) = tokio::join!(held, stop);
    assert!(held.ends_with("(error: stopped)"), "{held}");
    assert_eq!(stopped["was_loading"], true);

    // A person goes elsewhere in private. The agent hears where they end.
    let in_session = json!({"session": session});
    agent.result("blindfold_on", in_session.clone()).await;
    agent.as_person("control.take", in_session.clone()).await;
    let goto = |path| agent.as_person("tab.goto", json!({"tab": tab, "url": pages.url(path)}));
    goto("/account").await;
    let private = agent.as_person("session.list", json!({})).await;
    let there = &private["sessions"][0]["tabs"][0];
    assert_eq!(
        (&there["url"], &there["asked"]),
        (&json!(pages.url("/account")), &json!(false))
    );
    goto("/shop").await;
    let refused = agent.error("page_read", in_tab.clone()).await;
    assert!(refused.ends_with("(error: blindfolded)"), "{refused}");
    let mut told = vec![refused];
    agent.as_person("control.give", in_session.clone()).await;
    let hidden = agent.result("help_status", in_session.clone()).await;
    told.push(hidden.to_string());
    let now = all_of("page_read", in_tab).await;
    assert!(now.contains(&pages.url("/shop")), "{now}");
    told.push(now);
    told.push(all_of("session_list", json!({})).await);
    told.push(all_of("events_read", in_session).await);
    told.push(agent.heard().await);
    let told = told.join("\n");
    assert!(
        !told.contains("/account") && !told.contains(SECRET),
        "{told}"
    );
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn what_a_session_kept_under_a_blindfold_stays_hidden() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000_with_person().await;
    let agent = home.connect("agent").await;
    let (session, tab) = agent.open_tab().await;
    let in_session = json!({"session": session});
    agent.result("blindfold_on", in_session.clone()).await;
    let help = json!({"session": session, "reason": "Get the statement.", "seconds": 0});
    agent.result("help_ask", help).await;
    agent.as_person("control.take", in_session.clone()).await;
    let private = json!({"tab": tab, "url": pages.url("/private"), "read": true});
    let page = agent.text_as_person("tab.goto", private).await;
    let press = |name| {
        let press = json!({"tab": tab, "ref": reference(&page, name), "action": "press"});
        agent.as_person("page.act", press)
    };
    press("button \"Copy it").await;
    // Alloy gives up a copy that is on its way when the page starts to load
    // something else, which the link does.
    for attempt in 0.. {
        let copied = agent
            .text_as_person("clipboard.read", in_session.clone())
            .await;
        if copied == SECRET {
            break;
        }
        assert!(attempt < 100, "{copied}");
        tokio::time::sleep(std::time::Duration::from_millis(100)).await;
    }
    press("link \"Statement").await;
    for attempt in 0.. {
        let list = agent.as_person("download.list", in_session.clone()).await;
        if list["downloads"][0]["state"] == "complete" {
            break;
        }
        assert!(attempt < 100, "{list}");
        tokio::time::sleep(std::time::Duration::from_millis(100)).await;
    }
    let form = json!({"tab": tab, "url": pages.url("/form")});
    agent.as_person("tab.goto", form).await;
    agent.as_person("control.give", in_session.clone()).await;

    let download = json!({"session": session, "download": 1});
    let mut told = Vec::new();
    for (tool, arguments) in [
        ("session_list", json!({})),
        ("events_read", in_session.clone()),
        ("help_status", in_session.clone()),
        ("page_read", json!({"tab": tab})),
        ("download_list", in_session.clone()),
        ("download_read", download.clone()),
        ("download_remove", download.clone()),
        (
            "wait",
            json!({"tab": tab, "until": "event", "event": "download.ended", "after": 0, "seconds": 1}),
        ),
        ("clipboard_read", in_session.clone()),
    ] {
        told.push(agent.call(tool, arguments).await);
    }
    assert_eq!(told[4].structured_content, Some(json!({"downloads": []})));
    for failed in [5, 6, 7] {
        assert_eq!(told[failed].is_error, Some(true), "{:?}", told[failed]);
    }
    assert_eq!(told[8].structured_content, Some(json!({"empty": true})));
    // It cannot paste the text into a page to read it there, either.
    let page = agent
        .page("page_read", json!({"tab": tab, "full": true}))
        .await;
    let field = json!({"tab": tab, "ref": reference(&page, "\"Name\""), "action": "focus"});
    agent.result("page_act", field).await;
    let paste = json!({"tab": tab, "keys": "Control+v", "read": true});
    let pasted = agent.page("page_press", paste.clone()).await;
    assert!(!pasted.contains(SECRET), "{pasted}");
    // It would have worked.
    let mine = json!({"session": session, "text": "my own text"});
    let written = agent.call("clipboard_write", mine).await;
    assert_eq!(written.is_error, Some(false), "{written:?}");
    let pasted = agent.page("page_press", paste).await;
    assert!(pasted.contains("my own text"), "{pasted}");
    let told = serde_json::to_string(&told).unwrap();
    let heard = agent.heard().await;
    for secret in [SECRET, "statement.csv", "private.csv"] {
        assert!(!told.contains(secret), "{told}");
        assert!(!heard.contains(secret), "{heard}");
    }
    // As an event. A description of a command names it, too.
    let copied = ":\"clipboard.written\"";
    assert!(!told.contains("clipboard.written"), "{told}");
    assert!(!heard.contains(copied), "{heard}");
    // It is still there for people.
    let read = agent.text_as_person("download.read", download).await;
    assert_eq!(read, SECRET);
    t1000.stop().await;
    assert!(!home.log().contains(SECRET), "{}", home.log());
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn a_blindfold_hides_what_the_person_does() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000_with_person().await;
    let agent = home.connect("agent").await;
    let (session, tab) = agent.open_tab().await;
    let in_session = json!({"session": session});
    agent.result("blindfold_on", in_session.clone()).await;
    let help = json!({"session": session, "reason": "Log in.", "seconds": 0});
    agent.result("help_ask", help).await;
    agent.as_person("control.take", in_session.clone()).await;
    let account = json!({"tab": tab, "url": pages.url("/account")});
    let seen = agent.as_person("tab.goto", account).await;
    assert_eq!(seen["title"], SECRET);

    // All that the agent gets, while the blindfold is on and afterwards.
    let mut told = Vec::new();
    let element = json!({"tab": tab, "until": "element", "text": "hunter", "seconds": 1});
    let looks = [
        ("session_list", json!({})),
        ("events_read", in_session.clone()),
        ("help_status", in_session.clone()),
        ("wait", element),
        ("wait", json!({"tab": tab, "until": "loaded"})),
        ("page_read", json!({"tab": tab})),
        ("page_screenshot", json!({"tab": tab})),
        ("clipboard_read", in_session.clone()),
        ("download_list", in_session.clone()),
    ];
    for (tool, arguments) in looks.clone() {
        told.push(agent.call(tool, arguments).await);
    }
    let looks_count = looks.len();
    assert_eq!(told[3].is_error, Some(true));
    for (result, (tool, _)) in told.iter().zip(&looks) {
        // Nothing can be read out of a picture here, so there must be none.
        assert!(
            result.content.iter().all(|part| part.as_text().is_some()),
            "{tool}: {result:?}"
        );
        if [
            "page_read",
            "page_screenshot",
            "clipboard_read",
            "download_list",
        ]
        .contains(tool)
        {
            let text = &result.content[0].as_text().unwrap().text;
            assert!(text.ends_with("(error: blindfolded)"), "{tool}: {text}");
        }
    }
    let home_page = json!({"tab": tab, "url": pages.url("/")});
    agent.as_person("tab.goto", home_page).await;
    agent.as_person("control.give", in_session.clone()).await;
    // Waits until it is certain what the page shows now. The list does not.
    agent.page("page_read", json!({"tab": tab})).await;
    for (tool, arguments) in looks {
        told.push(agent.call(tool, arguments).await);
    }
    // It sees the page again, but not what was there before.
    assert_eq!(
        told[looks_count].structured_content.as_ref().unwrap()["sessions"][0]["tabs"][0]["title"],
        "A page"
    );
    let told = serde_json::to_string(&told).unwrap();
    for secret in [SECRET, "account"] {
        assert!(!told.contains(secret), "{told}");
    }
    let heard = agent.heard().await;
    assert!(!heard.contains(SECRET), "{heard}");
    assert!(!heard.contains("account"), "{heard}");
    assert!(heard.contains("control.given"), "{heard}");
    // The plugin does not hear its own answers, which hold all the others.
    let again = agent.heard().await;
    assert!(!again.contains("\"command\":\"person.heard\""), "{again}");
    assert!(!again.contains("\"result\":{\"heard\""), "{again}");
    t1000.stop().await;
    let log = home.log();
    assert!(log.contains("agents can connect"), "{log}");
    assert!(!log.contains(SECRET) && !log.contains("account"), "{log}");
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn a_wait_that_nobody_wants_any_more_ends() {
    let home = Home::new();
    let t1000 = home.start_t1000_with_person().await;
    let agents = [
        home.connect("direct").await,
        home.connect_through_stdio("wrapped", current()).await,
    ];
    for agent in agents {
        let (session, _) = agent.open_tab().await;
        let wait = json!({"session": session, "until": "event", "event": "no.such",
            "seconds": 100_000});
        // The one event of this name about this very wait.
        let hears = async |name: &str, is_it: &dyn Fn(&Value) -> bool| {
            loop {
                if let Some(found) = agent.heard_of(name).await.into_iter().find(is_it) {
                    return found;
                }
                tokio::time::sleep(std::time::Duration::from_millis(20)).await;
            }
        };
        let is_wait =
            |event: &Value| event["command"] == "wait" && event["parameters"]["session"] == session;
        let started = async {
            hears("call.started", &is_wait).await;
        };
        agent.give_up("wait", wait, started).await;
        let call = hears("call.started", &is_wait).await["call"].clone();
        let is_its_end = |event: &Value| event["call"] == call;
        let ended = support::within(hears("call.finished", &is_its_end)).await;
        assert_eq!(ended["error"]["code"], "cancelled");
        agent
            .result("session_close", json!({"session": session}))
            .await;
    }
    t1000.stop().await;
}

/// The proof that an agent can do its work with nothing but the wrapper.
#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_fills_in_a_form() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect_through_stdio("agent", current()).await;
    let (_, tab) = agent.open_tab().await;
    let form = json!({"tab": tab, "url": pages.url("/form"), "read": true});
    let page = agent.page("tab_goto", form).await;
    let act = async |element: &str, action: &str, value: Option<&str>| {
        let mut call = json!({"tab": tab, "ref": reference(&page, element), "action": action});
        if let Some(value) = value {
            call["value"] = value.into();
        }
        agent.result("page_act", call).await;
    };
    act("textbox \"Name\"", "set-value", Some("Ann")).await;
    act("checkbox", "press", None).await;
    let plan = reference(&page, "combobox \"Plan\"");
    let plans = agent
        .page("page_read", json!({"tab": tab, "ref": plan}))
        .await;
    let team = json!({"tab": tab, "ref": reference(&plans, "\"Team\""), "action": "press"});
    agent.result("page_act", team).await;
    let send = json!({"tab": tab, "ref": reference(&page, "button \"Create account\""),
        "action": "press", "read": true});
    let page = agent.page("page_act", send).await;
    assert!(page.contains("heading \"Welcome\""), "{page}");
    assert!(page.contains("name=Ann&plan=Team&terms=on"), "{page}");
    t1000.stop().await;
}

/// It has the page once, and then only what its own actions have changed.
#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_works_from_changes_alone() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect_through_stdio("agent", current()).await;
    let (_, tab) = agent.open_tab().await;
    let join = json!({"tab": tab, "url": pages.url("/join"), "read": true});
    let page = agent.page("tab_goto", join).await;
    assert!(page.contains("link \"Topic 40\""), "{page}");
    // What has changed by the action, on the lines that have a mark.
    let act = async |page: &str, element: &str, action: &str, value: Option<&str>| {
        let mut call = json!({"tab": tab, "ref": reference(page, element), "action": action,
            "read": true});
        if let Some(value) = value {
            call["value"] = value.into();
        }
        let answer = agent.page("page_act", call).await;
        println!("{element} {action}:\n{answer}");
        assert!(
            answer.contains("\nChanged since you last read it"),
            "{answer}"
        );
        assert!(!answer.contains("Topic"), "{answer}");
        let marked = |line: &&str| ["+ ", "~ ", "x "].iter().any(|mark| line.starts_with(mark));
        answer.lines().filter(marked).collect::<Vec<_>>().join("\n")
    };
    let named = act(&page, "textbox \"Name\"", "set-value", Some("Ann")).await;
    assert!(
        named.starts_with("~ ") && named.contains(": \"Ann\""),
        "{named}"
    );
    let refused = act(&page, "button \"Join\"", "press", None).await;
    assert!(refused.contains("Your email is missing"), "{refused}");
    act(
        &page,
        "textbox \"Email\"",
        "set-value",
        Some("ann@example.com"),
    )
    .await;
    let joined = act(&page, "button \"Join\"", "press", None).await;
    let gone = |line: &str| line.starts_with("x ") && line.contains("Your email is missing");
    assert!(joined.lines().any(gone), "{joined}");
    assert!(joined.contains("Welcome, Ann"), "{joined}");
    let done = act(&joined, "+   - button \"Get your number\"", "press", None).await;
    assert!(done.contains("Your number is 4711"), "{done}");

    let nothing = agent.page("page_read", json!({"tab": tab})).await;
    assert!(nothing.contains("No line has changed"), "{nothing}");
    let whole = agent
        .page("page_read", json!({"tab": tab, "full": true}))
        .await;
    assert!(whole.contains("link \"Topic 40\""), "{whole}");
    assert!(whole.contains("Your number is 4711"), "{whole}");
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_buys_something() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("agent").await;
    let (session, tab) = agent.open_tab().await;
    let shop = json!({"tab": tab, "url": pages.url("/shop"), "read": true});
    let page = agent.page("tab_goto", shop).await;
    for tea in ["Add green tea", "Add black tea"] {
        let press = json!({"tab": tab, "ref": reference(&page, tea), "action": "press"});
        agent.result("page_act", press).await;
    }
    let total = json!({"tab": tab, "until": "element", "text": "Total: 7"});
    agent.page("wait", total).await;
    let page = agent.page("page_read", json!({"tab": tab})).await;
    let pay = json!({"tab": tab, "ref": reference(&page, "button \"Pay\""), "action": "press"});
    agent.result("page_act", pay).await;
    let thanks = json!({"tab": tab, "until": "element", "role": "heading", "text": "Thank"});
    agent.page("wait", thanks).await;
    let page = agent.page("page_read", json!({"tab": tab})).await;
    assert!(page.contains("Paid 7"), "{page}");

    // Another agent sees the same page, and a picture of it.
    let other = home.connect_through_stdio("other", current()).await;
    let list = other.result("session_list", json!({})).await;
    assert_eq!(list["sessions"][0]["session"], session);
    let picture = other.call("page_screenshot", json!({"tab": tab})).await;
    assert_eq!(picture.is_error, Some(false), "{picture:?}");
    let image = picture.content.last().unwrap().as_image().unwrap();
    assert_eq!(image.mime_type, "image/png");
    assert!(image.data.starts_with("iVBOR"));
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_starts_the_server_after_the_page_was_refused() {
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("agent").await;
    let (session, tab) = agent.open_tab().await;
    for round in 0..20 {
        let port = Pages::free_port().await;
        let page = json!({"tab": tab, "url": format!("http://127.0.0.1:{port}/")});
        let refused = agent.error("tab_goto", page.clone()).await;
        assert!(refused.ends_with("(error: network-error)"), "{refused}");
        let pages = Pages::start_at(port).await;
        // Alloy 0.2.0 loaded its error page again about now, and dropped our request.
        tokio::time::sleep(std::time::Duration::from_millis(970 + 3 * round)).await;
        assert_eq!(page["url"], pages.url("/"));
        let loaded = agent.call("tab_goto", page).await;
        let loaded = loaded.structured_content.unwrap();
        assert_eq!(loaded["title"], "A page", "round {round}: {loaded}");
    }
    let in_session = json!({"session": session});
    agent.result("session_close", in_session).await;
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_downloads_and_uploads() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("agent").await;
    let (session, tab) = agent.open_tab().await;
    let files = json!({"tab": tab, "url": pages.url("/files"), "read": true});
    let page = agent.page("tab_goto", files).await;
    let press = async |page: &str, element: &str| {
        let press = json!({"tab": tab, "ref": reference(page, element), "action": "press"});
        agent.result("page_act", press).await;
    };
    press(&page, "link \"Download the report\"").await;
    let ended = json!({"tab": tab, "until": "event", "event": "download.ended"});
    let ended = agent.result("wait", ended).await;
    assert_eq!(ended["state"], "complete");
    assert_eq!(ended["name"], "report.csv");
    let list = json!({"session": session});
    let list = agent.result("download_list", list).await;
    let report = json!({"session": session, "download": list["downloads"][0]["download"]});
    let report = agent.page("download_read", report).await;
    assert_eq!(report, "month,sum\njune,7\n");

    let merged = agent
        .result("download", json!({"action": "list", "session": session}))
        .await;
    assert_eq!(merged, list);
    let download = merged["downloads"][0]["download"].clone();
    let report = agent
        .page(
            "download",
            json!({"action": "read", "session": session, "download": download,
                "offset": 0, "size": 30000}),
        )
        .await;
    assert_eq!(report, "month,sum\njune,7\n");
    agent
        .result(
            "download",
            json!({"action": "remove", "session": session, "download": download}),
        )
        .await;
    let empty = agent
        .result("download", json!({"action": "list", "session": session}))
        .await;
    assert_eq!(empty, json!({"downloads": []}));
    let missing = agent
        .error(
            "download",
            json!({"action": "read", "session": session, "download": download}),
        )
        .await;
    assert!(missing.ends_with("(error: unknown-download)"), "{missing}");
    let missing = agent
        .error(
            "download_remove",
            json!({"session": session, "download": download}),
        )
        .await;
    assert!(missing.ends_with("(error: unknown-download)"), "{missing}");

    // The page is still the same one, with its title and its references.
    let after = json!({"tab": tab, "full": true});
    let after = agent.page("page_read", after).await;
    assert!(after.starts_with("Page: \"Files\""), "{after}");
    let photo = "button \"Your photo";
    assert_eq!(reference(&after, photo), reference(&page, photo));
    press(&page, "Your photo").await;
    let opened = json!({"tab": tab, "until": "event", "event": "filepicker.opened"});
    let opened = agent.result("wait", opened).await;
    let photo = json!([{"name": "photo.txt", "base64": "Y2hlZXNl"}]);
    let answer =
        json!({"action": "files", "session": session, "picker": opened["picker"], "files": photo});
    agent.result("page_answer", answer).await;
    let got = json!({"tab": tab, "until": "element", "text": "Got photo.txt with cheese"});
    agent.page("wait", got).await;
    press(&page, "Your photo").await;
    let opened = agent
        .result(
            "wait",
            json!({"tab": tab, "until": "event", "event": "filepicker.opened"}),
        )
        .await;
    let refuse = json!({"action": "files-refuse", "session": session, "picker": opened["picker"]});
    agent.result("page_answer", refuse.clone()).await;
    let closed = agent.error("page_answer", refuse).await;
    assert!(closed.ends_with("(error: unknown-picker)"), "{closed}");
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn a_page_that_never_settles_is_read_all_the_same() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("agent").await;
    let (_, tab) = agent.open_tab().await;
    let ticker = json!({"tab": tab, "url": pages.url("/ticker"), "read": true});
    let page = agent.page("tab_goto", ticker).await;
    assert!(page.contains("Tick "), "{page}");
    let picture = agent.call("page_screenshot", json!({"tab": tab})).await;
    assert_eq!(picture.is_error, Some(false), "{picture:?}");
    let element = json!({"tab": tab, "until": "element", "text": "never", "seconds": 1});
    let error = agent.error("wait", element).await;
    assert!(error.contains("page_read"), "{error}");
    assert!(error.ends_with("(error: timeout)"), "{error}");
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_decides_about_popups() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("agent").await;
    let (_, tab) = agent.open_tab().await;
    let opener = json!({"tab": tab, "url": pages.url("/opener"), "read": true});
    let page = agent.page("tab_goto", opener).await;
    let press = json!({"tab": tab, "ref": reference(&page, "button \"Open\""), "action": "press"});
    let offered = json!({"tab": tab, "until": "event", "event": "popup.offered"});

    agent.result("page_act", press.clone()).await;
    let popup = agent.result("wait", offered.clone()).await;
    assert!(popup["url"].as_str().unwrap().ends_with("/welcome?you"));
    let accept = json!({"action": "popup-accept", "popup": popup["popup"]});
    let child = agent.result("page_answer", accept.clone()).await["tab"].clone();
    let page = agent.page("page_read", json!({"tab": child})).await;
    assert!(page.contains("heading \"Welcome\""), "{page}");
    let error = agent.error("page_answer", accept).await;
    assert!(error.ends_with("(error: closed)"), "{error}");

    agent.result("page_act", press).await;
    let popup = agent.result("wait", offered).await;
    let refuse = json!({"action": "popup-refuse", "popup": popup["popup"]});
    assert_eq!(agent.page("page_answer", refuse).await, "Done.");
    let list = agent.result("session_list", json!({})).await;
    assert_eq!(list["sessions"][0]["tabs"].as_array().unwrap().len(), 2);
    t1000.stop().await;
}

/// The proof that an agent can record itself, and that nothing of a blindfolded
/// time gets into a recording.
#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_records_itself() {
    if !has_recorder() {
        return;
    }
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000_with_person().await;
    let agent = home.connect_through_stdio("agent", current()).await;
    let (session, tab) = agent.open_tab().await;
    let in_session = json!({"session": session});
    let start = json!({"session": session, "name": "Sign up"});
    let started = agent.result("recording_start", start).await;
    let form = json!({"tab": tab, "url": pages.url("/form"), "read": true});
    let page = agent.page("tab_goto", form).await;
    let act = |page: &str, element: &str, action: &str, value: Option<&str>| {
        let mut call = json!({"tab": tab, "ref": reference(page, element), "action": action});
        if let Some(value) = value {
            call["value"] = value.into();
        }
        call
    };
    let name = "textbox \"Name\"";
    let bob = act(&page, name, "set-value", Some("Bob"));
    agent.result("page_act", bob).await;
    let a_moment = std::time::Duration::from_secs(1);
    tokio::time::sleep(a_moment).await;

    // A person types something private where everybody could read it, and takes
    // it away again.
    agent.result("blindfold_on", in_session.clone()).await;
    let help = json!({"session": session, "reason": "Your real name, please.", "seconds": 0});
    agent.result("help_ask", help).await;
    agent.as_person("control.take", in_session.clone()).await;
    let secret = act(&page, name, "set-value", Some(SECRET));
    agent.as_person("page.act", secret).await;
    tokio::time::sleep(a_moment).await;
    let read = json!({"tab": tab}).to_string();
    let read = json!({"command": "page.read", "parameters": read});
    let seen = agent.page("person_call", read).await;
    assert!(seen.contains(SECRET), "{seen}");
    let ann = act(&page, name, "set-value", Some("Ann"));
    agent.as_person("page.act", ann).await;
    tokio::time::sleep(a_moment).await;
    agent.as_person("control.give", in_session.clone()).await;

    let page = agent
        .page("page_read", json!({"tab": tab, "full": true}))
        .await;
    assert!(page.contains("Ann"), "{page}");
    let agree = act(&page, "checkbox", "press", None);
    agent.result("page_act", agree).await;
    let mut send = act(&page, "button \"Create account\"", "press", None);
    send["read"] = true.into();
    let page = agent.page("page_act", send).await;
    assert!(page.contains("heading \"Welcome\""), "{page}");
    let stopped = agent.result("recording_stop", in_session.clone()).await;
    assert_eq!(stopped["recording"], started["recording"]);
    assert_eq!(stopped.get("problems"), None, "{stopped}");

    let recording = stopped["recording"].clone();
    let all = json!({"recording": recording});
    let steps = agent.result("recording_steps", all).await;
    let steps = steps["steps"].as_array().unwrap().clone();
    let commands: Vec<_> = steps
        .iter()
        .filter_map(|line| line["command"].as_str().or(line["kind"].as_str()))
        .filter(|name| *name != "event")
        .collect();
    let expected = [
        "tab.goto",
        "page.act",
        "paused",
        "blindfold.on",
        "resumed",
        "page.read",
        "page.act",
        "page.act",
    ];
    assert_eq!(commands, expected, "{steps:?}");
    let filled_in = json!({"recording": recording, "step": 2, "when": "after"});
    let filled_in = agent.call("recording_picture", filled_in).await.content;
    let empty = json!({"recording": recording, "step": 2, "when": "before"});
    let empty = agent.call("recording_picture", empty).await.content;
    let picture = |content: &[rmcp::model::ContentBlock]| {
        content.last().unwrap().as_image().unwrap().data.clone()
    };
    assert_ne!(picture(&empty), picture(&filled_in));
    let last = json!({"recording": recording, "step": stopped["steps"]});
    let step = agent.page("recording_step", last.clone()).await;
    assert!(step.contains("Welcome"), "{step}");
    let picture = agent.call("recording_picture", last).await;
    assert_eq!(picture.is_error, Some(false), "{picture:?}");
    let image = picture.content.last().unwrap().as_image().unwrap();
    assert!(image.data.starts_with("iVBOR"));

    let folder = home.recordings().join(recording.as_str().unwrap());
    assert_eq!(stopped["folder"], folder.to_str().unwrap());
    keep(&folder);
    let files = read_files(&folder);
    assert!(files.len() >= 5, "{}", files.len());
    let has = |text: &str| {
        let text = text.as_bytes();
        let within = |content: &[u8]| content.windows(text.len()).any(|part| part == text);
        files.iter().any(|(_, content)| within(content))
    };
    assert!(!has(SECRET));
    assert!(has("Bob") && has("Ann"));
    let video = read_video(&folder.join("video-1.webm")).await.pictures;
    let not_recorded: Vec<_> = (0..video.len())
        .filter(|at| video[*at].not_recorded)
        .collect();
    let [pause] = not_recorded[..] else {
        panic!("{video:?}");
    };
    // Nothing for all of that time, and then it goes on.
    assert!(pause > 0 && pause + 1 < video.len(), "{video:?}");
    assert!(
        video[pause + 1].time - video[pause].time >= 2000,
        "{video:?}"
    );
    assert!(video.is_sorted_by(|a, b| a.time < b.time), "{video:?}");
    let seconds = stopped["seconds"].as_f64().unwrap();
    let end = video.last().unwrap().time as f64 / 1000.0;
    assert!(end <= seconds && end > seconds - 5.0, "{end} of {seconds}");
    t1000.stop().await;
}

/// An agent looks back at a run and finds the error next to the click that caused it.
#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn a_recording_tells_what_went_wrong() {
    if !has_recorder() {
        return;
    }
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000_with_person().await;
    let agent = home.connect_through_stdio("agent", current()).await;
    let (session, tab) = agent.open_tab().await;
    let in_session = json!({"session": session});
    let started = agent.result("recording_start", in_session.clone()).await;
    let goto = json!({"tab": tab, "url": pages.url("/order"), "read": true});
    let page = agent.page("tab_goto", goto).await;
    let press = |page: &str, name: &str| {
        let button = reference(page, &format!("button \"{name}\""));
        json!({"tab": tab, "ref": button, "action": "press"})
    };
    let yes = json!({"tab": tab, "accept": true});
    let pressed = agent.result("page_act", press(&page, "Order")).await;
    assert_eq!(pressed["dialog"]["text"], "Go on?", "{pressed}");
    agent.result("dialog_answer", yes.clone()).await;
    // A request that is still open when the blindfold comes on is withheld, and
    // rightly so. This one has to have failed before that.
    let failed = json!({"tab": tab, "failed": true});
    within(async {
        let mut list = Value::Null;
        while !list.to_string().contains("/stock") {
            tokio::time::sleep(std::time::Duration::from_millis(50)).await;
            list = agent.result("network_list", failed.clone()).await;
        }
    })
    .await;

    // The same for a person, who has something to hide.
    agent.result("blindfold_on", in_session.clone()).await;
    agent.as_person("control.take", in_session.clone()).await;
    let pay = press(&page, "Pay");
    agent.as_person("page.act", pay).await;
    // What a person does returns before the page has dealt with it.
    within(async {
        let mut list = Value::Null;
        while !list.to_string().contains(SECRET) {
            tokio::time::sleep(std::time::Duration::from_millis(50)).await;
            list = agent.as_person("session.list", json!({})).await;
        }
    })
    .await;
    agent.as_person("dialog.answer", yes).await;
    tokio::time::sleep(std::time::Duration::from_secs(1)).await;
    agent.as_person("control.give", in_session.clone()).await;

    // Where a link and the way back lead.
    let links = json!({"tab": tab, "url": pages.url("/links"), "read": true});
    let page = agent.page("tab_goto", links).await;
    let link = json!({"tab": tab, "ref": reference(&page, "link \"Go in\""),
                      "action": "press", "read": true});
    let page = agent.page("page_act", link).await;
    assert!(page.contains("Welcome"), "{page}");
    agent.result("tab_back", json!({"tab": tab})).await;
    let stopped = agent.result("recording_stop", in_session).await;
    assert_eq!(stopped.get("problems"), None, "{stopped}");
    let folder = home
        .recordings()
        .join(started["recording"].as_str().unwrap());
    keep(&folder);

    let recording = &started["recording"];
    let steps = agent
        .result("recording_steps", json!({"recording": recording}))
        .await;
    let step = |number: u64| {
        let mut steps = steps["steps"].as_array().unwrap().iter();
        steps.find(|step| step["step"] == number).unwrap()
    };
    let notes = step(2)["notes"].as_str().unwrap();
    assert_eq!(step(2)["command"], "page.act", "{steps}");
    assert!(notes.contains("error"), "{steps}");
    assert!(notes.ends_with("1 failed request, 1 dialog"), "{steps}");
    let mut last = steps["steps"].as_array().unwrap().iter().rev();
    let mut last_page = |command: &str| {
        let step = last.find(|step| step["command"] == command).unwrap();
        step["page"]["url"].clone()
    };
    assert_eq!(last_page("tab.back"), pages.url("/links"), "{steps}");
    assert_eq!(last_page("page.act"), pages.url("/welcome?you"), "{steps}");

    let looked = json!({"recording": recording, "step": 2});
    let looked = agent.result("recording_step", looked).await;
    let console = looked["console"].as_array().unwrap();
    let error = console.iter().find(|said| {
        let text = said["text"].as_str().unwrap();
        text.contains("no price") && said["level"] == "error"
    });
    let place = error.unwrap()["place"].as_str().unwrap();
    assert!(place.contains("/order:"), "{looked}");
    let requests = looked["requests"].as_array().unwrap();
    let mut stock = requests.iter().filter(|request| request["status"] == 500);
    assert_eq!(
        stock.next().unwrap()["url"],
        pages.url("/stock?"),
        "{looked}"
    );
    assert_eq!(looked["dialogs"][0]["text"], "Go on?", "{looked}");
    assert_eq!(looked["dialogs"][0]["answer"], "ok", "{looked}");

    let search = json!({"recording": recording, "text": "NO PRICE"});
    let found = agent.result("recording_search", search).await;
    assert_eq!(found["found"].as_array().unwrap().len(), 1, "{found}");
    assert_eq!(found["found"][0]["step"], 2, "{found}");

    let files = read_files(&folder);
    for text in [SECRET, "eferer", "ookie", "uthorization"] {
        let has = |content: &[u8]| {
            let mut parts = content.windows(text.len());
            parts.any(|part| part == text.as_bytes())
        };
        assert!(!files.iter().any(|(_, content)| has(content)), "{text}");
    }
    t1000.stop().await;
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn a_recording_has_the_sound_of_the_page() {
    if !has_recorder() {
        return;
    }
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect_through_stdio("agent", current()).await;
    let (session, tab) = agent.open_tab().await;
    let in_session = json!({"session": session});
    let beeper = json!({"tab": tab, "url": pages.url("/beeper"), "read": true});
    let page = agent.page("tab_goto", beeper).await;
    let started = agent.result("recording_start", in_session.clone()).await;
    let play = json!({"tab": tab, "ref": reference(&page, "button \"Play\""), "action": "press"});
    agent.result("page_act", play).await;
    let folder = home
        .recordings()
        .join(started["recording"].as_str().unwrap());
    let file = folder.join("video-1.webm");
    // However long that takes.
    wait_for_video(&file, |video| !video.beeping_flashes().is_empty()).await;
    // It goes on beeping under the blindfold.
    agent.result("blindfold_on", in_session.clone()).await;
    tokio::time::sleep(std::time::Duration::from_secs(2)).await;
    agent.result("blindfold_off", in_session.clone()).await;
    let goes_on = |video: &Video| {
        let flashes = video.beeping_flashes();
        let pause = video.pause();
        pause.is_some_and(|pause| flashes.iter().any(|two| two.start >= pause.end))
    };
    wait_for_video(&file, goes_on).await;
    let stopped = agent.result("recording_stop", in_session).await;
    assert_eq!(stopped.get("problems"), None, "{stopped}");
    keep(&folder);
    let video = read_video(&file).await;
    let pause = video.pause().expect("no pause");
    assert!(pause.end - pause.start >= 1900, "{pause:?}");
    // Sound starts again 0.2 seconds after the blindfold, which may be before the
    // page has drawn anything. The history knows when that was.
    let recording = json!({"recording": started["recording"]});
    let steps = agent.result("recording_steps", recording).await;
    let steps = steps["steps"].as_array().unwrap();
    let at = |entry: &Value| (entry["at"].as_f64().unwrap() * 1000.0).round() as i64;
    let resumed = steps.iter().find(|line| line["kind"] == "resumed").unwrap();
    let step = steps.iter().find(|line| line["video"].is_object()).unwrap();
    let start_of_video = at(step) - at(&step["video"]);
    let quiet_until = u64::try_from(at(resumed) - start_of_video).unwrap() + 150;
    assert!(quiet_until > pause.start + 1900, "{quiet_until} {pause:?}");
    // What came just before the pause may be for a moment after it began.
    let secret: Vec<_> = video
        .sounds
        .iter()
        .filter(|(_, loudness)| *loudness > 10)
        .filter(|(time, _)| (pause.start + 50..quiet_until).contains(time))
        .collect();
    assert!(
        secret.is_empty(),
        "{secret:?} in {pause:?}, until {quiet_until}"
    );
    let flashes = video.beeping_flashes();
    assert!(
        flashes.iter().any(|two| two.end <= pause.start),
        "{video:?}"
    );
    assert!(goes_on(&video), "{video:?}");
    t1000.stop().await;
}

/// For people who want to see it.
fn keep(folder: &std::path::Path) {
    if let Some(place) = std::env::var_os("T1000_KEEP_RECORDING") {
        let mut copy = std::process::Command::new("cp");
        let status = copy.arg("-r").arg(folder).arg(place).status();
        assert!(status.unwrap().success());
    }
}

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn two_agents_of_one_name_both_hear_the_news() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let one = home.connect_through_stdio("twin", current()).await;
    let two = home
        .connect_through_stdio("twin", ClientLifecycleMode::Initialize)
        .await;
    let (session, tab) = one.open_tab().await;
    let look = json!({"session": session});
    for agent in [&one, &two] {
        agent.result("help_status", look.clone()).await;
    }
    let files = json!({"tab": tab, "url": pages.url("/files"), "read": true});
    let page = one.page("tab_goto", files).await;
    let link = reference(&page, "Download the report");
    let press = json!({"tab": tab, "ref": link, "action": "press"});
    one.result("page_act", press).await;
    let ended = json!({"tab": tab, "until": "event", "event": "download.ended"});
    one.result("wait", ended).await;
    let news = two.result("help_status", look).await["events"].to_string();
    for event in ["page.loaded", "download.started", "download.ended"] {
        assert!(news.contains(event), "{news}");
    }
    t1000.stop().await;
}
