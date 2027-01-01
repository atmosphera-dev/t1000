// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Turns what a command returns into what a tool returns.

use rmcp::model::{CallToolResult, ContentBlock, JsonObject};
use serde_json::{Value, json};

use crate::{core::CommandError, tools::Tools};

/// `text` and `image` of the result, which a model reads and sees, become content
/// of their own. The rest becomes text as well, and structured content, but not
/// together with a page's text or a picture: some clients show the model only the
/// structured content if there is any.
/// Only known core guidance gets tool names. Page/user text and recorded command
/// fields stay literal; the separate read_on hint is appended to the page.
pub fn describe_result(result: Value, tools: &Tools) -> CallToolResult {
    let mut rest = match result {
        Value::Object(members) => members,
        _ => JsonObject::new(),
    };
    rewrite_guidance(&mut rest, tools);
    let text = take_text(&mut rest, tools);
    let image = take_image(&mut rest);
    let is_only_data = text.is_none() && image.is_none() && !rest.is_empty();
    let mut content = Vec::new();
    if !rest.is_empty() {
        content.push(ContentBlock::text(Value::Object(rest.clone()).to_string()));
    }
    content.extend(text.map(ContentBlock::text));
    content.extend(image);
    if content.is_empty() {
        content.push(ContentBlock::text("Done."));
    }
    let mut described = CallToolResult::success(content);
    described.structured_content = is_only_data.then_some(Value::Object(rest));
    described
}

/// The message comes first: it tells the agent what to do.
pub fn describe_error(error: CommandError, tools: &Tools) -> CallToolResult {
    let message = tools.in_words_of_tools(&error.message);
    let text = format!("{message} (error: {})", error.code);
    let mut structured = json!({"code": error.code, "message": message});
    if let Some(details) = error.details {
        structured["details"] = details;
    }
    let mut content = vec![ContentBlock::text(text)];
    if let Some(mut events) = error.events {
        rewrite_events(&mut events, tools);
        let events = json!({"events": events});
        content.push(ContentBlock::text(events.to_string()));
        structured["events"] = events["events"].clone();
    }
    let mut described = CallToolResult::error(content);
    described.structured_content = Some(structured);
    described
}

fn rewrite_field(object: &mut JsonObject, field: &str, tools: &Tools) {
    if let Some(Value::String(text)) = object.get_mut(field) {
        *text = tools.in_words_of_tools(text);
    }
}

fn rewrite_events(events: &mut Value, tools: &Tools) {
    let Some(events) = events.as_array_mut() else {
        return;
    };
    for event in events {
        let Some(object) = event.as_object_mut() else {
            continue;
        };
        rewrite_field(object, "earlier", tools);
        rewrite_field(object, "note", tools);
        if let Some(error) = object.get_mut("error").and_then(Value::as_object_mut)
            && error.contains_key("code")
        {
            rewrite_field(error, "message", tools);
        }
    }
}

fn rewrite_control(control: &mut JsonObject, tools: &Tools) {
    rewrite_field(control, "note", tools);
    if let Some(actions) = control.get_mut("actions") {
        rewrite_events(actions, tools);
    }
}

fn rewrite_guidance(result: &mut JsonObject, tools: &Tools) {
    rewrite_control(result, tools);
    if let Some(events) = result.get_mut("events") {
        rewrite_events(events, tools);
    }
    if let Some(sessions) = result.get_mut("sessions").and_then(Value::as_array_mut) {
        for session in sessions {
            if let Some(control) = session.get_mut("control").and_then(Value::as_object_mut) {
                rewrite_control(control, tools);
            }
        }
    }
    if let Some(downloads) = result.get_mut("downloads").and_then(Value::as_array_mut) {
        for download in downloads {
            if let Some(download) = download.as_object_mut() {
                rewrite_field(download, "reason", tools);
            }
        }
    }
}

fn take_text(result: &mut JsonObject, tools: &Tools) -> Option<String> {
    let mut text = result.get("text")?.as_str()?.to_owned();
    result.remove("text");
    if let Some(Value::String(hint)) = result.get("read_on") {
        text += &tools.in_words_of_tools(hint);
        result.remove("read_on");
    }
    Some(text)
}

fn take_image(result: &mut JsonObject) -> Option<ContentBlock> {
    let image = result.get("image")?;
    let mime = image.get("mime")?.as_str()?;
    let data = image.get("data")?.as_str()?;
    let block = ContentBlock::image(data, mime);
    result.remove("image");
    Some(block)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn with_mouse_words() -> Tools {
        let commands: Vec<_> = ["page.click", "events.read"]
            .into_iter()
            .map(|name| {
                json!({
                    "name": name, "description": "", "schema": {"type": "object", "properties": {}},
                    "audience": "agent"
                })
            })
            .collect();
        Tools::from_command_list(json!({"commands": commands})).unwrap()
    }

    #[test]
    fn nested_core_guidance_uses_tools_but_page_and_recording_data_stay_literal() {
        let literal = "Use page.click.";
        let result = json!({
            "note": literal, "title": literal, "value": {"note": literal},
            "events": [{"earlier": "Use events.read."},
                {"event": "dialog.opened", "text": literal},
                {"event": "help.asked", "reason": literal}],
            "actions": [{"earlier": "Use events.read."}],
            "sessions": [{"name": literal, "control": {"note": literal}}],
            "downloads": [{"name": literal, "reason": literal}],
            "steps": [{"command": "page.click", "parameters": {"text": literal}}]
        });
        let described = describe_result(result, &with_mouse_words());
        let data = described.structured_content.unwrap();
        let mapped = "Use page_mouse with \"click\".";
        assert_eq!(data["note"], mapped);
        assert_eq!(data["sessions"][0]["control"]["note"], mapped);
        assert_eq!(data["downloads"][0]["reason"], mapped);
        assert_eq!(data["events"][0]["earlier"], "Use events_read.");
        assert_eq!(data["actions"][0]["earlier"], "Use events_read.");
        for value in [
            &data["title"],
            &data["value"]["note"],
            &data["sessions"][0]["name"],
            &data["downloads"][0]["name"],
            &data["events"][1]["text"],
            &data["events"][2]["reason"],
            &data["steps"][0]["parameters"]["text"],
        ] {
            assert_eq!(value, literal);
        }
        assert_eq!(data["steps"][0]["command"], "page.click");
    }

    #[test]
    fn error_events_translate_their_own_hints_and_error_messages() {
        let error = CommandError {
            code: "failed".to_owned(),
            message: "Use page.click.".to_owned(),
            details: None,
            events: Some(json!([{"earlier": "Use events.read."},
                {"event": "call.finished", "command": "page.click",
                    "error": {"code": "failed", "message": "Use page.click."}}])),
        };
        let data = describe_error(error, &with_mouse_words())
            .structured_content
            .unwrap();
        assert_eq!(data["message"], "Use page_mouse with \"click\".");
        assert_eq!(data["events"][0]["earlier"], "Use events_read.");
        assert_eq!(
            data["events"][1]["error"]["message"],
            "Use page_mouse with \"click\"."
        );
        assert_eq!(data["events"][1]["command"], "page.click");
    }

    fn described(result: Value) -> Value {
        let tools = Tools::default();
        let mut described = serde_json::to_value(describe_result(result, &tools)).unwrap();
        described.as_object_mut().unwrap().remove("resultType");
        described
    }

    #[test]
    fn result_is_text_and_structured() {
        assert_eq!(
            described(json!({"tab": "t-1"})),
            json!({
                "content": [{"type": "text", "text": "{\"tab\":\"t-1\"}"}],
                "structuredContent": {"tab": "t-1"},
                "isError": false,
            })
        );
    }

    #[test]
    fn page_text_and_picture_cannot_be_overlooked() {
        let result = json!({
            "url": "http://a/",
            "text": "Line 1\nLine 2",
            "image": {"mime": "image/png", "data": "QUJD"},
        });
        assert_eq!(
            described(result),
            json!({
                "content": [
                    {"type": "text", "text": "{\"url\":\"http://a/\"}"},
                    {"type": "text", "text": "Line 1\nLine 2"},
                    {"type": "image", "data": "QUJD", "mimeType": "image/png"},
                ],
                "isError": false,
            })
        );
        for alone in [
            json!({"a": 1, "text": "Line 1"}),
            json!({"a": 1, "image": {"mime": "image/png", "data": "QUJD"}}),
        ] {
            assert_eq!(described(alone).get("structuredContent"), None);
        }
    }

    #[test]
    fn members_of_another_form_stay_as_they_are() {
        let result = json!({"text": 1, "image": {"mime": "image/png"}});
        assert_eq!(described(result.clone())["structuredContent"], result);
    }

    #[test]
    fn empty_result_says_that_it_worked() {
        assert_eq!(
            described(json!({})),
            json!({"content": [{"type": "text", "text": "Done."}], "isError": false})
        );
    }

    fn with_tab_open() -> Tools {
        Tools::from_command_list(json!({"commands": [
            {"name": "tab.open", "description": "", "schema": {}, "audience": "agent"},
        ]}))
        .unwrap()
    }

    #[test]
    fn note_has_the_names_of_the_tools_and_nothing_else_has() {
        let result = json!({"title": "Use tab.open", "note": "Use tab.open."});
        let described = describe_result(result, &with_tab_open());
        assert_eq!(
            described.structured_content,
            Some(json!({"title": "Use tab.open", "note": "Use tab_open."}))
        );
    }

    #[test]
    fn a_reading_translates_only_its_separate_continuation_hint() {
        let tools = Tools::from_command_list(json!({"commands": [
            {"name": "page.read", "description": "", "schema": {}, "audience": "agent"},
            {"name": "session.open", "description": "", "schema": {}, "audience": "agent"},
        ]}))
        .unwrap();
        let page = "- text: page.read session.open\n";
        let hint = "\n... 12 more lines. Read on with page.read({tab: \"t-1\", from: 4}).\n";
        let result = describe_result(json!({"text": page, "read_on": hint}), &tools);
        assert_eq!(
            serde_json::to_value(&result.content).unwrap(),
            json!([{"type": "text", "text":
                "- text: page.read session.open\n\n... 12 more lines. Read on with page_read({tab: \"t-1\", from: 4}).\n"}])
        );
        assert_eq!(result.structured_content, None);
    }

    #[test]
    fn error_says_what_to_do() {
        let tools = with_tab_open();
        let error = CommandError {
            code: "unknown-tab".to_owned(),
            message: "Open one with tab.open.".to_owned(),
            details: Some(json!({"tab": 1})),
            events: Some(json!([{"event": "tab.ended"}])),
        };
        let described = describe_error(error, &tools);
        assert_eq!(described.is_error, Some(true));
        assert_eq!(
            serde_json::to_value(&described.content).unwrap(),
            json!([
                {"type": "text", "text": "Open one with tab_open. (error: unknown-tab)"},
                {"type": "text", "text": "{\"events\":[{\"event\":\"tab.ended\"}]}"},
            ])
        );
        assert_eq!(
            described.structured_content,
            Some(json!({
                "code": "unknown-tab",
                "message": "Open one with tab_open.",
                "details": {"tab": 1},
                "events": [{"event": "tab.ended"}],
            }))
        );
    }
}
