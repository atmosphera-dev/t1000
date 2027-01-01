// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Turns commands into MCP tools.

use std::collections::BTreeMap;

use rmcp::model::{JsonObject, Tool, ToolAnnotations};
use serde::Deserialize;
use serde_json::{Value, json};

/// The tools there are: all commands for agents.
#[derive(Debug, Default)]
pub struct Tools {
    /// By the name of the tool.
    tools: BTreeMap<String, Tool>,
    /// Full command schemas remain the source of validation and legacy calls.
    commands: BTreeMap<String, Command>,
}

/// What `command.list` returns.
#[derive(Deserialize)]
struct CommandList {
    commands: Vec<Command>,
}

#[derive(Debug, Deserialize)]
struct Command {
    name: String,
    description: String,
    schema: JsonObject,
    audience: String,
}

struct Group {
    name: &'static str,
    selector: &'static str,
    commands: &'static [(&'static str, &'static str)],
}

const GROUPS: &[Group] = &[
    Group {
        name: "page_mouse",
        selector: "action",
        commands: &[
            ("page.click", "click"),
            ("page.move", "move"),
            ("page.drag", "drag"),
        ],
    },
    Group {
        name: "page_act",
        selector: "action",
        commands: &[
            ("page.act", ""),
            ("page.press", "press-keys"),
            ("page.type", "type"),
            ("page.scroll", "scroll"),
        ],
    },
    Group {
        name: "page_inspect",
        selector: "what",
        commands: &[
            ("page.measure", "measure"),
            ("console.read", "console"),
            ("network.list", "network-list"),
            ("network.read", "network-read"),
        ],
    },
    Group {
        name: "tab_go",
        selector: "action",
        commands: &[
            ("tab.back", "back"),
            ("tab.forward", "forward"),
            ("tab.reload", "reload"),
            ("tab.stop", "stop"),
        ],
    },
    Group {
        name: "tab_emulate",
        selector: "action",
        commands: &[("tab.emulate", "settings"), ("tab.resize", "resize")],
    },
    Group {
        name: "page_answer",
        selector: "action",
        commands: &[
            ("dialog.answer", "dialog"),
            ("popup.accept", "popup-accept"),
            ("popup.refuse", "popup-refuse"),
            ("files.answer", "files"),
            ("files.refuse", "files-refuse"),
        ],
    },
    Group {
        name: "help",
        selector: "action",
        commands: &[
            ("help.ask", "ask"),
            ("help.status", "status"),
            ("help.withdraw", "withdraw"),
            ("blindfold.on", "blindfold-on"),
            ("blindfold.off", "blindfold-off"),
        ],
    },
    Group {
        name: "download",
        selector: "action",
        commands: &[
            ("download.list", "list"),
            ("download.read", "read"),
            ("download.remove", "remove"),
        ],
    },
    Group {
        name: "clipboard",
        selector: "action",
        commands: &[("clipboard.read", "read"), ("clipboard.write", "write")],
    },
];

fn group_for(command: &str) -> Option<(&'static Group, &'static str)> {
    GROUPS.iter().find_map(|group| {
        group
            .commands
            .iter()
            .find_map(|(name, action)| (*name == command).then_some((group, *action)))
    })
}

/// An empty action takes the element-action enum of the underlying command.
fn actions(command: &Command, action: &str) -> Vec<String> {
    if !action.is_empty() {
        return vec![action.to_owned()];
    }
    command.schema["properties"]["action"]["enum"]
        .as_array()
        .into_iter()
        .flatten()
        .filter_map(Value::as_str)
        .map(str::to_owned)
        .collect()
}

fn required(command: &Command) -> Vec<String> {
    command
        .schema
        .get("required")
        .and_then(Value::as_array)
        .into_iter()
        .flatten()
        .filter_map(Value::as_str)
        .map(str::to_owned)
        .collect()
}

fn properties(command: &Command) -> JsonObject {
    command
        .schema
        .get("properties")
        .and_then(Value::as_object)
        .cloned()
        .unwrap_or_default()
}

/// A shared field has one schema, but distinct action-specific guidance must
/// survive too (for example, ref defaults to the viewport center for scrolling).
fn merge_property(combined: &mut JsonObject, name: String, property: Value, action: &str) {
    if let Some(existing) = combined.get_mut(&name) {
        if let Some(text) = property.get("description").and_then(Value::as_str) {
            let previous = existing
                .get("description")
                .and_then(Value::as_str)
                .unwrap_or("");
            if !previous.contains(text) {
                let description = format!("{previous} {action}: {text}");
                if let Some(object) = existing.as_object_mut() {
                    object.insert("description".to_owned(), description.trim().into());
                }
            }
        }
    } else {
        combined.insert(name, property);
    }
}

/// Conditional shapes not expressible in a flat advertised object. The core
/// still checks its complete schema and all the command's behavioral conditions.
fn check_shape(command: &str, given: &JsonObject) -> Result<(), String> {
    if command == "page.act" && given["action"] == "set-value" && !given.contains_key("value") {
        return Err("needs value".to_owned());
    }
    if command == "page.scroll" && !given.contains_key("down") && !given.contains_key("right") {
        return Err("needs down or right".to_owned());
    }
    if command == "page.move" {
        if given.contains_key("path") {
            if given.contains_key("x") || given.contains_key("y") {
                return Err("takes x and y, or path, not both".to_owned());
            }
            if given["path"].as_array().is_some_and(Vec::is_empty) {
                return Err("needs a nonempty path".to_owned());
            }
        } else if !given.contains_key("x") || !given.contains_key("y") {
            return Err("needs x and y, or path".to_owned());
        }
    }
    Ok(())
}

/// The tool `session_open` is the command `session.open`. MCP allows dots, but
/// many clients and models do not. The words of a command have no `_`, so no two
/// commands can get the same name.
fn tool_name(command: &str) -> String {
    command.replace('.', "_")
}

pub fn command_name(tool: &str) -> String {
    tool.replace('_', ".")
}

impl Tools {
    pub fn from_command_list(list: Value) -> serde_json::Result<Self> {
        let commands = serde_json::from_value::<CommandList>(list)?.commands;
        let mut result = Self {
            commands: commands
                .into_iter()
                .filter(|command| command.audience == "agent")
                .map(|command| (command.name.clone(), command))
                .collect(),
            ..Self::default()
        };
        for command in result.commands.values() {
            if group_for(&command.name).is_none() {
                let (name, tool) = result.describe(command);
                result.tools.insert(name, tool);
            }
        }
        for group in GROUPS {
            if let Some(tool) = result.describe_group(group) {
                result.tools.insert(group.name.to_owned(), tool);
            }
        }
        Ok(result)
    }

    pub fn contains(&self, tool: &str) -> bool {
        self.tools.contains_key(tool)
            || (tool_name(&command_name(tool)) == tool
                && self.commands.contains_key(&command_name(tool)))
    }

    pub fn list(&self) -> Vec<Tool> {
        self.tools.values().cloned().collect()
    }

    /// The selected operation, also when a hidden legacy name was used.
    pub fn call_context(&self, command: &str, parameters: &JsonObject) -> Option<String> {
        self.commands.get(command)?;
        let (group, fixed) = group_for(command)?;
        let action = if fixed.is_empty() {
            parameters.get("action")?.as_str()?
        } else {
            fixed
        };
        Some(format!("{} {action:?}", group.name))
    }

    /// Select before dispatch. Never drop parameters belonging to another action.
    /// Hidden old names keep their original schemas and parameters.
    pub fn resolve(
        &self,
        tool: &str,
        mut given: JsonObject,
    ) -> Result<(String, JsonObject), String> {
        let Some(group) = GROUPS.iter().find(|group| group.name == tool) else {
            return Ok((command_name(tool), given));
        };
        // This name already existed. Omission still means settings/reset, and
        // goes through the same branch validation as an explicit settings call.
        if tool == "tab_emulate" && !given.contains_key(group.selector) {
            given.insert(group.selector.to_owned(), "settings".into());
        }
        let choices: Vec<_> = group
            .commands
            .iter()
            .filter_map(|(name, action)| self.commands.get(*name).map(|command| (command, *action)))
            .collect();
        let names: Vec<_> = choices
            .iter()
            .flat_map(|(command, action)| actions(command, action))
            .collect();
        let action = given
            .get(group.selector)
            .and_then(Value::as_str)
            .filter(|action| names.iter().any(|name| name == action))
            .ok_or_else(|| format!("{tool} needs {}: {}.", group.selector, names.join(", ")))?
            .to_owned();
        let (command, mapped) = choices
            .into_iter()
            .find(|(command, mapped)| actions(command, mapped).contains(&action))
            .unwrap();
        if !mapped.is_empty() {
            given.remove(group.selector);
        }
        let prefix = format!("{tool} {action:?}");
        let missing: Vec<_> = required(command)
            .into_iter()
            .filter(|name| !given.contains_key(name))
            .collect();
        if !missing.is_empty() {
            return Err(format!("{prefix} needs {}.", missing.join(" and ")));
        }
        let mut allowed = properties(command);
        if command.name == "page.act" && action != "set-value" {
            allowed.remove("value");
        }
        let extra: Vec<_> = given
            .keys()
            .filter(|name| !allowed.contains_key(*name))
            .cloned()
            .collect();
        if !extra.is_empty() {
            return Err(format!(
                "{prefix} does not take {}; takes {}.",
                extra.join(", "),
                allowed.keys().cloned().collect::<Vec<_>>().join(", ")
            ));
        }
        check_shape(&command.name, &given).map_err(|why| format!("{prefix} {why}."))?;
        Ok((command.name.clone(), given))
    }

    fn words_for(&self, command: &str) -> Option<String> {
        self.commands.get(command)?;
        Some(match group_for(command) {
            Some((group, "")) => format!("{} with a ref and element action", group.name),
            Some((group, action)) => format!("{} with {action:?}", group.name),
            None => tool_name(command),
        })
    }

    /// Replaces the names of commands in a text for agents by those of the tools:
    /// `Open one with session.open.` Leaves everything else alone, like a URL that
    /// has such a name in it.
    pub fn in_words_of_tools(&self, text: &str) -> String {
        let is_part_of_name =
            |character: char| !character.is_whitespace() && !"()[]{}<>,;:'\"`".contains(character);
        let mut result = String::new();
        let mut rest = text;
        while let Some(start) = rest.find(is_part_of_name) {
            let (before, word) = rest.split_at(start);
            let end = word.find(|character| !is_part_of_name(character));
            let (word, after) = word.split_at(end.unwrap_or(word.len()));
            let name = word.trim_end_matches(['.', '!', '?']);
            result.push_str(before);
            if let Some(words) = self.words_for(name) {
                result.push_str(&words);
                result.push_str(&word[name.len()..]);
            } else {
                result.push_str(word);
            }
            rest = after;
        }
        result + rest
    }

    fn describe(&self, command: &Command) -> (String, Tool) {
        let name = tool_name(&command.name);
        let description = self.in_words_of_tools(&command.description);
        let mut schema = Value::Object(command.schema.clone());
        self.advertise_schema(&mut schema);
        let schema = schema.as_object().unwrap().clone();
        let mut tool = Tool::new(name.clone(), description, schema);
        if matches!(
            name.as_str(),
            "page_read" | "element_read" | "page_screenshot"
        ) {
            tool.annotations = Some(ToolAnnotations::new().read_only(true));
        }
        (name, tool)
    }

    fn describe_group(&self, group: &Group) -> Option<Tool> {
        let commands: Vec<_> = group
            .commands
            .iter()
            .filter_map(|(name, action)| self.commands.get(*name).map(|command| (command, *action)))
            .collect();
        if commands.is_empty() {
            return None;
        }
        let mut combined = JsonObject::new();
        let mut common = required(commands[0].0);
        let mut names = Vec::new();
        let mut lines = Vec::new();
        for (command, action) in commands {
            let mut needs = required(command);
            needs.retain(|name| name != group.selector);
            common.retain(|name| needs.contains(name));
            let choices = actions(command, action);
            let labels = choices
                .iter()
                .map(|name| format!("{name:?}"))
                .collect::<Vec<_>>()
                .join("/");
            names.extend(choices);
            lines.push(format!(
                "{labels}: needs {}. {}",
                if needs.is_empty() {
                    "no parameters".to_owned()
                } else {
                    needs.join(", ")
                },
                command.description
            ));
            if command.name == "page.act" {
                lines.push(
                    "set-value also needs value; other element actions do not take value."
                        .to_owned(),
                );
            }
            if command.name == "page.scroll" {
                lines.push("scroll also needs down or right, or both.".to_owned());
            }
            for (name, property) in properties(command) {
                if name == group.selector {
                    // Keep the original element-action guidance once.
                    if let Some(text) = property.get("description").and_then(Value::as_str) {
                        lines.push(text.to_owned());
                    }
                } else {
                    merge_property(&mut combined, name, property, &labels);
                }
            }
        }
        combined.insert(
            group.selector.to_owned(),
            json!({"type": "string", "enum": names}),
        );
        if group.name == "tab_emulate" {
            combined.get_mut(group.selector).unwrap()["default"] = "settings".into();
        } else {
            common.push(group.selector.to_owned());
        }
        let mut schema = json!({"type": "object", "properties": combined,
            "required": common, "additionalProperties": false});
        self.advertise_schema(&mut schema);
        let mut tool = Tool::new(
            group.name,
            self.in_words_of_tools(&lines.join("\n")),
            schema.as_object().unwrap().clone(),
        );
        if group.name == "page_inspect" {
            tool.annotations = Some(ToolAnnotations::new().read_only(true));
        }
        Some(tool)
    }

    /// Only presentation changes. The command keeps its full validation schema.
    /// Visit schema positions, never literals such as defaults or enum values.
    fn advertise_schema(&self, schema: &mut Value) {
        let Some(object) = schema.as_object_mut() else {
            return;
        };
        if object.get("type").and_then(Value::as_str) == Some("integer")
            && object.get("maximum").and_then(Value::as_i64) == Some(i64::from(i32::MAX))
        {
            object.remove("maximum");
        }
        if let Some(Value::String(text)) = object.get_mut("description") {
            *text = self.in_words_of_tools(text);
        }
        for key in ["properties", "$defs", "definitions", "patternProperties"] {
            if let Some(Value::Object(children)) = object.get_mut(key) {
                for child in children.values_mut() {
                    self.advertise_schema(child);
                }
            }
        }
        for key in ["items", "additionalProperties", "not"] {
            if let Some(child) = object.get_mut(key) {
                self.advertise_schema(child);
            }
        }
        for key in ["allOf", "anyOf", "oneOf", "prefixItems"] {
            if let Some(Value::Array(children)) = object.get_mut(key) {
                for child in children {
                    self.advertise_schema(child);
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn command(name: &str, audience: &str) -> Value {
        json!({
            "name": name,
            "description": format!("Does {name}. Then use tab.open."),
            "schema": {
                "type": "object",
                "properties": {"tab": {"type": "string", "description": "As tab.open returned it."}},
                "additionalProperties": false,
            },
            "audience": audience,
        })
    }

    fn tools() -> Tools {
        Tools::from_command_list(json!({"commands": [
            command("command.list", "internal"),
            command("page.look-up", "agent"),
            command("control.take", "person"),
            command("tab.open", "agent"),
        ]}))
        .unwrap()
    }

    #[test]
    fn only_commands_for_agents_become_tools() {
        let list = tools().list();
        let names: Vec<_> = list.iter().map(|tool| tool.name.as_ref()).collect();
        assert_eq!(names, ["page_look-up", "tab_open"]);
        assert_eq!(command_name(names[0]), "page.look-up");
        assert!(!tools().contains("control_take"));
        assert!(!tools().contains("tab.open"));
    }

    #[test]
    fn tools_have_the_schema_and_name_other_tools() {
        let tool = &tools().list()[0];
        assert_eq!(
            tool.description.as_deref(),
            Some("Does page_look-up. Then use tab_open.")
        );
        let schema = Value::Object((*tool.input_schema).clone());
        assert_eq!(
            schema["properties"]["tab"],
            json!({"type": "string", "description": "As tab_open returned it."})
        );
        assert_eq!(schema["additionalProperties"], false);
    }

    #[test]
    fn text_keeps_what_is_not_the_name_of_a_tool() {
        let tools = tools();
        for (text, expected) in [
            ("tab.open", "tab_open"),
            (
                "\"tab.open\" (tab.open), tab.open?",
                "\"tab_open\" (tab_open), tab_open?",
            ),
            ("  a\n tab.open  ", "  a\n tab_open  "),
            (
                "http://tab.open/ or x/tab.open",
                "http://tab.open/ or x/tab.open",
            ),
            (
                "tab.opened my.tab.open tab.open.now",
                "tab.opened my.tab.open tab.open.now",
            ),
            ("control.take command.list", "control.take command.list"),
            ("caf\u{e9} \u{2026}", "caf\u{e9} \u{2026}"),
            ("", ""),
        ] {
            assert_eq!(tools.in_words_of_tools(text), expected);
        }
    }

    #[test]
    fn list_of_another_form_is_an_error() {
        assert!(Tools::from_command_list(json!({"commands": [{"name": "a.b"}]})).is_err());
    }

    #[test]
    fn advertised_schema_hides_only_the_integer_implementation_limit() {
        let original = json!({
            "type": "object",
            "properties": {
                "width": {"type": "integer", "minimum": 1, "maximum": 2147483647_i64},
                "seconds": {"type": "integer", "minimum": 1, "maximum": 300},
                "scale": {"type": "integer", "minimum": 1, "maximum": 8},
                "signed": {"type": "integer", "minimum": -1000000, "maximum": 1000000},
                "nullable": {"anyOf": [{"type": "string"}, {"type": "null"}]},
                "literal": {"type": "object", "default": {
                    "type": "integer", "maximum": 2147483647_i64,
                    "description": "tab.open"
                }},
                "points": {"type": "array", "items": {
                    "type": "object", "properties": {
                        "x": {"type": "integer", "minimum": 0, "maximum": 2147483647_i64}
                    }, "required": ["x"], "additionalProperties": false
                }}
            },
            "required": ["width"], "additionalProperties": false
        });
        let mut advertised = original.clone();
        tools().advertise_schema(&mut advertised);
        let mut expected = original.clone();
        expected["properties"]["width"]
            .as_object_mut()
            .unwrap()
            .remove("maximum");
        expected["properties"]["points"]["items"]["properties"]["x"]
            .as_object_mut()
            .unwrap()
            .remove("maximum");
        assert_eq!(advertised, expected);
        assert_eq!(original["properties"]["width"]["maximum"], 2147483647_i64);
    }

    #[test]
    fn nested_schema_descriptions_name_tools_but_literals_stay_unchanged() {
        let mut schema = json!({
            "type": "array", "items": {
                "type": "object", "properties": {
                    "file": {"type": "string", "description": "Use tab.open.",
                        "enum": ["tab.open"]}
                }
            }
        });
        tools().advertise_schema(&mut schema);
        assert_eq!(
            schema["items"]["properties"]["file"]["description"],
            "Use tab_open."
        );
        assert_eq!(
            schema["items"]["properties"]["file"]["enum"],
            json!(["tab.open"])
        );
    }

    #[test]
    fn read_only_views_are_marked_but_actions_are_not() {
        let tools = Tools::from_command_list(json!({"commands": [
            command("page.read", "agent"),
            command("element.read", "agent"),
            command("page.screenshot", "agent"),
            command("page.run", "agent"),
            command("page.act", "agent")
        ]}))
        .unwrap();
        for tool in tools.list() {
            let marked = tool
                .annotations
                .and_then(|annotation| annotation.read_only_hint);
            if matches!(tool.name.as_ref(), "page_run" | "page_act") {
                assert_eq!(marked, None);
            } else {
                assert_eq!(marked, Some(true));
            }
        }
    }

    #[test]
    fn mouse_actions_are_one_flat_tool_with_hidden_legacy_names() {
        let tools = Tools::from_command_list(json!({"commands": [
            command("page.click", "agent"),
            command("page.move", "agent"),
            command("page.drag", "agent"),
        ]}))
        .unwrap();
        let list = tools.list();
        assert_eq!(list.len(), 1);
        assert_eq!(list[0].name, "page_mouse");
        assert_eq!(
            list[0].input_schema["properties"]["action"]["enum"],
            json!(["click", "move", "drag"])
        );
        for old in ["page_click", "page_move", "page_drag"] {
            assert!(tools.contains(old));
            assert!(list.iter().all(|tool| tool.name != old));
        }
    }

    fn mouse_tools() -> Tools {
        let commands: Vec<_> = [
            (
                "page.click",
                vec!["tab", "x", "y"],
                vec!["button", "count", "held", "read"],
            ),
            (
                "page.move",
                vec!["tab"],
                vec!["x", "y", "path", "held", "read"],
            ),
            (
                "page.drag",
                vec!["tab", "x", "y", "to_x", "to_y"],
                vec!["held", "read"],
            ),
        ]
        .into_iter()
        .map(|(name, needs, optional)| {
            let props: JsonObject = needs
                .iter()
                .chain(&optional)
                .map(|name| ((*name).to_owned(), json!({"type": "string"})))
                .collect();
            json!({"name": name, "description": format!("Use {name}."),
                "schema": {"type": "object", "properties": props, "required": needs,
                    "additionalProperties": false}, "audience": "agent"})
        })
        .collect();
        Tools::from_command_list(json!({"commands": commands})).unwrap()
    }

    #[test]
    fn mouse_dispatch_preserves_each_action_and_each_old_call() {
        let tools = mouse_tools();
        for (action, command, arguments) in [
            (
                "click",
                "page.click",
                json!({"tab": "t", "x": 1, "y": 2, "button": "right", "count": 2}),
            ),
            (
                "move",
                "page.move",
                json!({"tab": "t", "path": [{"x": 1, "y": 2}], "held": "Control"}),
            ),
            (
                "drag",
                "page.drag",
                json!({"tab": "t", "x": 1, "y": 2, "to_x": 3, "to_y": 4, "read": true}),
            ),
        ] {
            let mut merged = arguments.as_object().unwrap().clone();
            merged.insert("action".to_owned(), action.into());
            let expected = (command.to_owned(), arguments.as_object().unwrap().clone());
            assert_eq!(tools.resolve("page_mouse", merged).unwrap(), expected);
            assert_eq!(
                tools
                    .resolve(&tool_name(command), expected.1.clone())
                    .unwrap(),
                expected
            );
            assert_eq!(
                tools.in_words_of_tools(command),
                format!("page_mouse with {action:?}")
            );
        }
    }

    #[test]
    fn mouse_checks_missing_and_foreign_fields_before_dispatch() {
        let tools = mouse_tools();
        let move_without_tab = json!({"action": "move", "x": 1, "y": 2});
        assert_eq!(
            tools
                .resolve("page_mouse", move_without_tab.as_object().unwrap().clone())
                .unwrap_err(),
            "page_mouse \"move\" needs tab."
        );
        for (action, good) in [
            ("click", json!({"tab": "t", "x": 1, "y": 2})),
            (
                "drag",
                json!({"tab": "t", "x": 1, "y": 2, "to_x": 3, "to_y": 4}),
            ),
        ] {
            for missing in good.as_object().unwrap().keys() {
                let mut given = good.as_object().unwrap().clone();
                given.remove(missing);
                given.insert("action".to_owned(), action.into());
                assert_eq!(
                    tools.resolve("page_mouse", given).unwrap_err(),
                    format!("page_mouse {action:?} needs {missing}.")
                );
            }
        }
        let both = json!({"action": "drag", "tab": "t", "x": 1, "y": 2});
        assert_eq!(
            tools
                .resolve("page_mouse", both.as_object().unwrap().clone())
                .unwrap_err(),
            "page_mouse \"drag\" needs to_x and to_y."
        );
        for given in [
            json!({"action": "move", "tab": "t"}),
            json!({"action": "move", "tab": "t", "x": 1}),
            json!({"action": "move", "tab": "t", "path": []}),
            json!({"action": "move", "tab": "t", "path": [{"x": 1, "y": 2}], "x": 1, "y": 2}),
        ] {
            let error = tools
                .resolve("page_mouse", given.as_object().unwrap().clone())
                .unwrap_err();
            assert!(error.starts_with("page_mouse \"move\" "), "{error}");
        }
        for given in [
            json!({"action": "drag", "tab": "t", "x": 1, "y": 2, "to_x": 3, "to_y": 4, "count": 2}),
            json!({"action": "click", "tab": "t", "x": 1, "y": 2, "to_x": 3}),
        ] {
            let error = tools
                .resolve("page_mouse", given.as_object().unwrap().clone())
                .unwrap_err();
            assert!(
                error.contains("does not take") && error.contains("takes "),
                "{error}"
            );
        }
        for given in [json!({}), json!({"action": "fly"}), json!({"action": 1})] {
            assert!(
                tools
                    .resolve("page_mouse", given.as_object().unwrap().clone())
                    .unwrap_err()
                    .starts_with("page_mouse needs action: click, move, drag.")
            );
        }
        let listed = tools.list();
        let schema = &listed[0].input_schema;
        assert!(schema.get("oneOf").is_none());
        assert_eq!(schema["required"], json!(["tab", "action"]));
        assert_eq!(schema["additionalProperties"], false);
    }

    fn input_tools() -> Tools {
        let mut act = command("page.act", "agent");
        act["schema"] = json!({"type": "object", "properties": {
            "tab": {"type": "string"}, "ref": {"type": "string"},
            "action": {"type": "string", "enum": ["press", "focus", "set-value", "select-text",
                "expand", "collapse", "increment", "decrement", "scroll-into-view", "hover",
                "click", "double-click"]},
            "value": {"type": "string"}, "read": {"type": "boolean"}
        }, "required": ["tab", "ref", "action"], "additionalProperties": false});
        let mut commands = vec![act];
        for (name, needs, fields) in [
            (
                "page.press",
                vec!["tab", "keys"],
                vec!["tab", "keys", "read"],
            ),
            (
                "page.type",
                vec!["tab", "text"],
                vec!["tab", "text", "read"],
            ),
            (
                "page.scroll",
                vec!["tab"],
                vec!["tab", "ref", "down", "right", "read"],
            ),
        ] {
            let props: JsonObject = fields
                .into_iter()
                .map(|field| (field.to_owned(), json!({"type": "string"})))
                .collect();
            commands.push(
                json!({"name": name, "description": name, "audience": "agent",
                "schema": {"type": "object", "properties": props, "required": needs,
                    "additionalProperties": false}}),
            );
        }
        Tools::from_command_list(json!({"commands": commands})).unwrap()
    }

    #[test]
    fn input_actions_and_keyboard_share_one_flat_tool() {
        let tools = input_tools();
        assert_eq!(tools.list().len(), 1);
        let listed = tools.list();
        let tool = &listed[0];
        assert_eq!(tool.name, "page_act");
        assert_eq!(tool.input_schema["required"], json!(["tab", "action"]));
        assert_eq!(
            tool.input_schema["properties"]["action"]["enum"]
                .as_array()
                .unwrap()
                .len(),
            15
        );
        for old in ["page_type", "page_press", "page_scroll"] {
            assert!(tools.contains(old));
            assert!(listed.iter().all(|tool| tool.name != old));
        }
    }

    #[test]
    fn each_input_action_routes_without_losing_parameters() {
        let tools = input_tools();
        let mut calls = vec![
            (
                "press-keys",
                "page.press",
                json!({"tab": "t", "keys": "Control+c", "read": true}),
            ),
            ("type", "page.type", json!({"tab": "t", "text": "tea"})),
            (
                "scroll",
                "page.scroll",
                json!({"tab": "t", "down": 400, "right": -10, "ref": "e2"}),
            ),
        ];
        for action in [
            "press",
            "focus",
            "set-value",
            "select-text",
            "expand",
            "collapse",
            "increment",
            "decrement",
            "scroll-into-view",
            "hover",
            "click",
            "double-click",
        ] {
            let mut given = json!({"tab": "t", "ref": "e1", "action": action});
            if action == "set-value" {
                given["value"] = "tea".into();
            }
            calls.push((action, "page.act", given));
        }
        for (action, command, expected) in calls {
            let mut given = expected.as_object().unwrap().clone();
            given.insert("action".to_owned(), action.into());
            assert_eq!(
                tools.resolve("page_act", given.clone()).unwrap(),
                (command.to_owned(), expected.as_object().unwrap().clone())
            );
            assert_eq!(
                tools
                    .resolve(&tool_name(command), expected.as_object().unwrap().clone())
                    .unwrap(),
                (command.to_owned(), expected.as_object().unwrap().clone())
            );
            for field in required(tools.commands.get(command).unwrap())
                .into_iter()
                .filter(|field| field != "action")
            {
                let mut missing = given.clone();
                missing.remove(&field);
                let error = tools.resolve("page_act", missing).unwrap_err();
                assert_eq!(error, format!("page_act {action:?} needs {field}."));
            }
        }
        for (given, expected) in [
            (
                json!({"action": "set-value", "tab": "t", "ref": "e1"}),
                "page_act \"set-value\" needs value.",
            ),
            (
                json!({"action": "scroll", "tab": "t"}),
                "page_act \"scroll\" needs down or right.",
            ),
        ] {
            assert_eq!(
                tools
                    .resolve("page_act", given.as_object().unwrap().clone())
                    .unwrap_err(),
                expected
            );
        }
        for given in [
            json!({"action": "press", "tab": "t", "ref": "e1", "keys": "Enter"}),
            json!({"action": "press-keys", "tab": "t", "keys": "Enter", "ref": "e1"}),
            json!({"action": "press", "tab": "t", "ref": "e1", "value": "tea"}),
            json!({"action": "type", "tab": "t", "text": "tea", "ref": "e1"}),
            json!({"action": "scroll", "tab": "t", "down": 2, "text": "tea"}),
        ] {
            let error = tools
                .resolve("page_act", given.as_object().unwrap().clone())
                .unwrap_err();
            assert!(
                error.contains("does not take") && error.contains("takes "),
                "{error}"
            );
        }
    }

    type VariantCase = (&'static str, &'static str, &'static [&'static str], Value);

    fn contract_tools(cases: &[VariantCase]) -> Tools {
        let commands: Vec<_> = cases.iter().map(|(command, _, needs, given)| {
            let props: JsonObject = given.as_object().unwrap().keys()
                .map(|key| (key.clone(), json!({"description": format!("For {command}.")}))).collect();
            json!({"name": command, "description": format!("Does {command}."), "audience": "agent",
                "schema": {"type": "object", "properties": props, "required": needs,
                    "additionalProperties": false}})
        }).collect();
        Tools::from_command_list(json!({"commands": commands})).unwrap()
    }

    fn assert_group_contract(group: &str, selector: &str, cases: &[VariantCase]) -> Tools {
        let tools = contract_tools(cases);
        let listed = tools.list();
        assert_eq!(listed.len(), 1, "{group}");
        let tool = &listed[0];
        assert_eq!(tool.name, group);
        assert!(tool.input_schema.get("oneOf").is_none());
        assert_eq!(tool.input_schema["additionalProperties"], false);
        let names: Vec<_> = cases.iter().map(|(_, action, _, _)| *action).collect();
        assert_eq!(
            tool.input_schema["properties"][selector]["enum"],
            json!(names)
        );
        for (command, action, needs, expected) in cases {
            let mut given = expected.as_object().unwrap().clone();
            given.insert(selector.to_owned(), (*action).into());
            assert_eq!(
                tools.resolve(group, given.clone()).unwrap(),
                ((*command).to_owned(), expected.as_object().unwrap().clone())
            );
            let old = tool_name(command);
            assert!(tools.contains(&old), "{old}");
            assert_eq!(
                tools
                    .resolve(&old, expected.as_object().unwrap().clone())
                    .unwrap(),
                ((*command).to_owned(), expected.as_object().unwrap().clone())
            );
            if old != group {
                assert!(listed.iter().all(|tool| tool.name != old));
            }
            assert_eq!(
                tools.in_words_of_tools(command),
                format!("{group} with {action:?}")
            );
            let description = tool.description.as_deref().unwrap();
            assert!(
                description.contains(&format!("{action:?}: needs ")),
                "{description}"
            );
            for field in *needs {
                let mut missing = given.clone();
                missing.remove(*field);
                assert_eq!(
                    tools.resolve(group, missing).unwrap_err(),
                    format!("{group} {action:?} needs {field}.")
                );
            }
            given.insert("foreign_field".to_owned(), true.into());
            let error = tools.resolve(group, given).unwrap_err();
            assert!(
                error.starts_with(&format!(
                    "{group} {action:?} does not take foreign_field; takes "
                )),
                "{error}"
            );
            for field in expected.as_object().unwrap().keys() {
                assert!(error.contains(field), "{error}");
                assert!(
                    tool.input_schema["properties"].get(field).is_some(),
                    "{field}"
                );
            }
            for (_, _, _, other) in cases {
                for (field, value) in other.as_object().unwrap() {
                    if !expected.as_object().unwrap().contains_key(field) {
                        let mut wrong = expected.as_object().unwrap().clone();
                        wrong.insert(selector.to_owned(), (*action).into());
                        wrong.insert(field.clone(), value.clone());
                        let error = tools.resolve(group, wrong).unwrap_err();
                        assert!(
                            error.contains(&format!("does not take {field}; takes ")),
                            "{error}"
                        );
                    }
                }
            }
        }
        tools
    }

    #[test]
    fn inspect_contract_covers_all_read_only_actions() {
        let tools = assert_group_contract(
            "page_inspect",
            "what",
            &[
                ("page.measure", "measure", &["tab"], json!({"tab": "t"})),
                (
                    "console.read",
                    "console",
                    &["tab"],
                    json!({"tab": "t", "level": "error", "after": 2}),
                ),
                (
                    "network.list",
                    "network-list",
                    &["tab"],
                    json!({"tab": "t", "failed": true, "kind": "fetch", "text": "stock", "after": 2}),
                ),
                (
                    "network.read",
                    "network-read",
                    &["tab", "request"],
                    json!({"tab": "t", "request": "r1", "part": "received", "characters": 100}),
                ),
            ],
        );
        assert_eq!(
            tools.list()[0].annotations.as_ref().unwrap().read_only_hint,
            Some(true)
        );
    }

    #[test]
    fn a_shared_field_keeps_each_distinct_condition_and_default_once() {
        let mut combined = JsonObject::new();
        let original = json!({"type": "string", "description": "Element ref."});
        merge_property(&mut combined, "ref".to_owned(), original.clone(), "press");
        let scroll = json!({"type": "string", "description": "Box ref. Default: viewport center."});
        merge_property(&mut combined, "ref".to_owned(), scroll.clone(), "scroll");
        merge_property(&mut combined, "ref".to_owned(), scroll, "scroll");
        assert_eq!(
            combined["ref"]["description"],
            "Element ref. scroll: Box ref. Default: viewport center."
        );
        assert_eq!(combined["ref"]["type"], "string");
        assert_eq!(original["description"], "Element ref.");
    }

    #[test]
    fn emulation_contract_keeps_resize_and_the_legacy_reset_default() {
        let tools = assert_group_contract(
            "tab_emulate",
            "action",
            &[
                (
                    "tab.emulate",
                    "settings",
                    &["tab"],
                    json!({"tab": "t", "color_scheme": "dark",
                "reduced_motion": true, "touch": true, "network": "slow", "language": "de",
                "locale": "de-DE", "timezone": "Europe/Berlin"}),
                ),
                (
                    "tab.resize",
                    "resize",
                    &["tab", "width", "height"],
                    json!({"tab": "t", "width": 390, "height": 844, "scale": 2}),
                ),
            ],
        );
        assert_eq!(
            tools
                .resolve(
                    "tab_emulate",
                    json!({"tab": "t"}).as_object().unwrap().clone()
                )
                .unwrap(),
            (
                "tab.emulate".to_owned(),
                json!({"tab": "t"}).as_object().unwrap().clone()
            )
        );
        let listed = tools.list();
        assert_eq!(
            listed[0].input_schema["properties"]["action"]["default"],
            "settings"
        );
        assert_eq!(listed[0].input_schema["required"], json!(["tab"]));
        let error = tools
            .resolve("tab_emulate", json!({}).as_object().unwrap().clone())
            .unwrap_err();
        assert_eq!(error, "tab_emulate \"settings\" needs tab.");
        let error = tools
            .resolve(
                "tab_emulate",
                json!({"tab": "t", "width": 390})
                    .as_object()
                    .unwrap()
                    .clone(),
            )
            .unwrap_err();
        assert!(
            error.contains("\"settings\" does not take width; takes "),
            "{error}"
        );
    }

    #[test]
    fn answer_contract_covers_dialogs_popups_and_file_pickers() {
        assert_group_contract(
            "page_answer",
            "action",
            &[
                (
                    "dialog.answer",
                    "dialog",
                    &["tab", "accept"],
                    json!({"tab": "t", "accept": false, "text": "tea", "dialog": "d1"}),
                ),
                (
                    "popup.accept",
                    "popup-accept",
                    &["popup"],
                    json!({"popup": "p1", "width": 640, "height": 480}),
                ),
                (
                    "popup.refuse",
                    "popup-refuse",
                    &["popup"],
                    json!({"popup": "p1"}),
                ),
                (
                    "files.answer",
                    "files",
                    &["session", "picker", "files"],
                    json!({"session": "s", "picker": 1, "files": [{"name": "tea.txt", "text": "tea"}]}),
                ),
                (
                    "files.refuse",
                    "files-refuse",
                    &["session", "picker"],
                    json!({"session": "s", "picker": 1}),
                ),
            ],
        );
    }

    #[test]
    fn help_contract_covers_requests_status_withdrawal_and_blindfolds() {
        assert_group_contract(
            "help",
            "action",
            &[
                (
                    "help.ask",
                    "ask",
                    &["session", "reason"],
                    json!({"session": "s", "reason": "Sign in", "private": true, "seconds": 0}),
                ),
                (
                    "help.status",
                    "status",
                    &["session"],
                    json!({"session": "s"}),
                ),
                (
                    "help.withdraw",
                    "withdraw",
                    &["session"],
                    json!({"session": "s"}),
                ),
                (
                    "blindfold.on",
                    "blindfold-on",
                    &["session"],
                    json!({"session": "s"}),
                ),
                (
                    "blindfold.off",
                    "blindfold-off",
                    &["session"],
                    json!({"session": "s"}),
                ),
            ],
        );
    }

    #[test]
    fn call_context_identifies_fixed_and_element_actions_only_when_known() {
        let input = input_tools();
        assert_eq!(
            input.call_context(
                "page.act",
                json!({"action": "set-value"}).as_object().unwrap()
            ),
            Some("page_act \"set-value\"".to_owned())
        );
        assert_eq!(
            input.call_context("page.press", &JsonObject::new()),
            Some("page_act \"press-keys\"".to_owned())
        );
        assert_eq!(input.call_context("page.act", &JsonObject::new()), None);
        assert_eq!(input.call_context("no.such", &JsonObject::new()), None);
        assert_eq!(tools().call_context("tab.open", &JsonObject::new()), None);
    }

    #[test]
    fn download_contract_keeps_list_read_and_remove_separate() {
        assert_group_contract(
            "download",
            "action",
            &[
                (
                    "download.list",
                    "list",
                    &["session"],
                    json!({"session": "s"}),
                ),
                (
                    "download.read",
                    "read",
                    &["session", "download"],
                    json!({"session": "s", "download": 1, "offset": 0, "size": 30000}),
                ),
                (
                    "download.remove",
                    "remove",
                    &["session", "download"],
                    json!({"session": "s", "download": 1}),
                ),
            ],
        );
    }

    #[test]
    fn clipboard_contract_keeps_read_and_write_separate() {
        let tools = assert_group_contract(
            "clipboard",
            "action",
            &[
                (
                    "clipboard.read",
                    "read",
                    &["session"],
                    json!({"session": "s"}),
                ),
                (
                    "clipboard.write",
                    "write",
                    &["session", "text"],
                    json!({"session": "s", "text": "tea", "html": "<b>tea</b>"}),
                ),
            ],
        );
        for given in [
            json!({"session": "s"}),
            json!({"session": "s", "action": "copy"}),
            json!({"session": "s", "action": 1}),
        ] {
            assert_eq!(
                tools
                    .resolve("clipboard", given.as_object().unwrap().clone())
                    .unwrap_err(),
                "clipboard needs action: read, write."
            );
        }
    }

    #[test]
    fn navigation_contract_covers_every_button_and_legacy_name() {
        assert_group_contract(
            "tab_go",
            "action",
            &[
                (
                    "tab.back",
                    "back",
                    &["tab"],
                    json!({"tab": "t", "read": true}),
                ),
                (
                    "tab.forward",
                    "forward",
                    &["tab"],
                    json!({"tab": "t", "read": true}),
                ),
                (
                    "tab.reload",
                    "reload",
                    &["tab"],
                    json!({"tab": "t", "read": true, "ignore_cache": true}),
                ),
                (
                    "tab.stop",
                    "stop",
                    &["tab"],
                    json!({"tab": "t", "read": true}),
                ),
            ],
        );
    }
}
