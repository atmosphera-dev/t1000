// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! A real T1000 with guests, and agents that use it over MCP. Needs `$T1000` and
//! `$T1000_MCP_STDIO`, so it only runs through ctest, as `integration.mcp`.

mod support;

use rmcp::service::ClientLifecycleMode;
use serde_json::json;
use support::{Home, Pages, SECRET, current, guests};

const TOOLS: [&str; 23] = [
    "blindfold_off",
    "blindfold_on",
    "clipboard_read",
    "clipboard_write",
    "download_list",
    "download_read",
    "download_remove",
    "events_read",
    "files_answer",
    "files_refuse",
    "help_ask",
    "help_status",
    "help_withdraw",
    "page_read",
    "page_screenshot",
    "session_close",
    "session_list",
    "session_open",
    "tab_close",
    "tab_goto",
    "tab_open",
    "tab_resize",
    "wait",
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

#[tokio::test]
#[ignore = "needs T1000, run it with ctest"]
async fn a_person_helps() {
    let pages = Pages::start().await;
    let home = Home::new();
    let t1000 = home.start_t1000_with_person().await;
    let agent = home.connect_through_stdio("agent", current()).await;
    let (session, tab) = agent.open_tab().await;
    let in_session = json!({"session": session});

    let help = json!({"session": session, "reason": "Open the page you like."});
    assert_eq!(agent.result("help_ask", help).await["state"], "waiting");
    let page = json!({"tab": tab, "url": pages.url("/")});
    let error = agent.error("tab_goto", page.clone()).await;
    assert!(error.contains("help_withdraw"), "{error}");
    assert!(error.ends_with("(error: helping)"), "{error}");
    let until_ended = json!({"tab": tab, "until": "help-ended"});
    let work = async {
        agent.as_person("help.take", in_session.clone()).await;
        assert_eq!(
            agent.as_person("tab.goto", page.clone()).await["title"],
            "A page"
        );
        agent.as_person("help.give-back", in_session.clone()).await;
    };
    let (ended, ()) = tokio::join!(agent.result("wait", until_ended), work);
    assert_eq!(ended["state"], "given-back");
    assert_eq!(ended["helper"], "Ann");
    assert_eq!(ended["actions"][0]["event"], "page.loaded");
    // The session is the agent's again.
    assert_eq!(agent.result("tab_goto", page).await["title"], "A page");
    t1000.stop().await;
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
    let help = json!({"session": session, "reason": "Log in."});
    agent.result("help_ask", help).await;
    agent.as_person("help.take", in_session.clone()).await;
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
    let home_page = json!({"tab": tab, "url": pages.url("/")});
    agent.as_person("tab.goto", home_page).await;
    agent.as_person("help.give-back", in_session.clone()).await;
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
    assert!(heard.contains("help.given-back"), "{heard}");
    t1000.stop().await;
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
    for (already, agent) in agents.into_iter().enumerate() {
        let (session, _) = agent.open_tab().await;
        let wait = json!({"session": session, "until": "event", "event": "no.such",
            "seconds": 100_000});
        let has_heard = async |text: &str, times: usize| {
            while agent.heard().await.matches(text).count() < times {
                tokio::time::sleep(std::time::Duration::from_millis(20)).await;
            }
        };
        let started = format!("\"session\":{session},\"until\":\"event\"");
        agent.give_up("wait", wait, has_heard(&started, 1)).await;
        support::within(has_heard("\"code\":\"cancelled\"", already + 1)).await;
        agent
            .result("session_close", json!({"session": session}))
            .await;
    }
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
