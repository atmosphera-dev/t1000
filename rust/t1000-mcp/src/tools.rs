// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Turns commands into MCP tools.

use std::collections::BTreeMap;

use rmcp::model::{JsonObject, Tool};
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
        let mut schema = command.schema;
        let properties = schema.get_mut("properties").and_then(Value::as_object_mut);
        for property in properties.into_iter().flat_map(JsonObject::values_mut) {
            if let Some(Value::String(text)) = property.get_mut("description") {
                *text = self.in_words_of_tools(text);
            }
        }
        (name.clone(), Tool::new(name, description, schema))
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
}
