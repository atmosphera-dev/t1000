// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! A real T1000 with guests, and agents that use it over MCP. Needs `$T1000` and
//! `$T1000_MCP_STDIO`, so it only runs through ctest, as `integration.mcp`.

mod support;

use rmcp::service::ClientLifecycleMode;
use serde_json::json;
use support::{Home, Pages, current, guests};

const TOOLS: [&str; 6] = [
    "session_close",
    "session_list",
    "session_open",
    "tab_close",
    "tab_goto",
    "tab_open",
];

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn an_agent_opens_a_page() {
    let before = guests();
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000().await;
    let agent = home.connect("agent").await;
    assert_eq!(agent.tool_names().await, TOOLS);

    let (session, tab) = agent.open_tab().await;
    let page = json!({"tab": tab, "url": pages.url("/")});
    let result = agent.result("tab_goto", page).await;
    assert_eq!(result, json!({"status": 200, "title": "A page"}));
    let list = agent.result("session_list", json!({})).await;
    assert_eq!(list["sessions"][0]["tabs"][0]["title"], "A page");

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
        assert_eq!(agent.tool_names().await, TOOLS);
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
