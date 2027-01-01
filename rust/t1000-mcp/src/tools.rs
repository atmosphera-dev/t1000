// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Turns commands into MCP tools.

use std::collections::BTreeMap;

use rmcp::model::{JsonObject, Tool, ToolAnnotations};
use serde::Deserialize;
use serde_json::Value;

/// The tools there are: all commands for agents.
#[derive(Debug, Default)]
pub struct Tools {
    /// By the name of the tool.
    tools: BTreeMap<String, Tool>,
}

/// What `command.list` returns.
#[derive(Deserialize)]
struct CommandList {
    commands: Vec<Command>,
}

#[derive(Deserialize)]
struct Command {
    name: String,
    description: String,
    schema: JsonObject,
    audience: String,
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
        let mut commands: Vec<Command> = serde_json::from_value::<CommandList>(list)?.commands;
        commands.retain(|command| command.audience == "agent");
        let names = Self {
            tools: commands
                .iter()
                .map(|command| (tool_name(&command.name), Tool::default()))
                .collect(),
        };
        let tools = commands
            .into_iter()
            .map(|command| names.describe(command))
            .collect();
        Ok(Self { tools })
    }

    pub fn contains(&self, tool: &str) -> bool {
        self.tools.contains_key(tool)
    }

    pub fn list(&self) -> Vec<Tool> {
        self.tools.values().cloned().collect()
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
            if name.contains('.') && self.contains(&tool_name(name)) {
                result.push_str(&tool_name(name));
                result.push_str(&word[name.len()..]);
            } else {
                result.push_str(word);
            }
            rest = after;
        }
        result + rest
    }

    fn describe(&self, command: Command) -> (String, Tool) {
        let name = tool_name(&command.name);
        let description = self.in_words_of_tools(&command.description);
        let mut schema = Value::Object(command.schema);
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
}
