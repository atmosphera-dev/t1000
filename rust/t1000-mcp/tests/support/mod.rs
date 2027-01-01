// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! A page server, a running T1000 and MCP clients for it.

mod pages;

use std::{
    collections::BTreeSet,
    env, fs,
    ops::Range,
    path::{Path, PathBuf},
    process::Stdio,
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    time::Duration,
};

use rmcp::{
    RoleClient,
    model::{
        CallToolRequestParams, CallToolResult, ClientCapabilities, ClientConfig, ClientRequest,
        Implementation, ProtocolVersion, Request,
    },
    service::{ClientLifecycleMode, ClientServiceExt, PeerRequestOptions, RunningService},
    transport::{
        StreamableHttpClientTransport, TokioChildProcess,
        streamable_http_client::StreamableHttpClientTransportConfig,
    },
};
use serde_json::Value;
use tokio::{
    io::{AsyncBufReadExt, AsyncReadExt, AsyncWriteExt, BufReader},
    net::{TcpListener, TcpStream},
    process::{Child, Command},
    sync::Notify,
    time::timeout,
};

pub use pages::SECRET;

/// Only something that is stuck takes this long.
const PATIENCE: Duration = Duration::from_secs(150);

pub async fn within<T>(work: impl Future<Output = T>) -> T {
    timeout(PATIENCE, work).await.expect("it is stuck")
}

/// Serves the pages of [`pages`]. `/held` gets no answer. `/stock` and its style
/// are broken until [`Pages::repair`].
pub struct Pages {
    port: u16,
    held: Arc<Notify>,
    repaired: Arc<AtomicBool>,
}

impl Pages {
    pub async fn start() -> Self {
        Self::start_at(0).await
    }

    /// 0 is any free port.
    pub async fn start_at(port: u16) -> Self {
        let listener = TcpListener::bind(("127.0.0.1", port)).await.unwrap();
        let port = listener.local_addr().unwrap().port();
        let held = Arc::new(Notify::new());
        let notify = held.clone();
        let repaired = Arc::new(AtomicBool::new(false));
        let is_repaired = repaired.clone();
        tokio::spawn(async move {
            while let Ok((stream, _)) = listener.accept().await {
                tokio::spawn(answer(stream, notify.clone(), is_repaired.clone()));
            }
        });
        Self {
            port,
            held,
            repaired,
        }
    }

    /// A port where nobody listens for now.
    pub async fn free_port() -> u16 {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        listener.local_addr().unwrap().port()
    }

    pub fn url(&self, path: &str) -> String {
        format!("http://127.0.0.1:{}{path}", self.port)
    }

    pub fn repair(&self) {
        self.repaired.store(true, Ordering::Relaxed);
    }

    pub async fn wait_until_held(&self) {
        within(self.held.notified()).await;
    }
}

async fn answer(mut stream: TcpStream, held: Arc<Notify>, repaired: Arc<AtomicBool>) {
    let mut request = Vec::new();
    while !request.ends_with(b"\r\n\r\n") {
        let Ok(byte) = stream.read_u8().await else {
            return;
        };
        request.push(byte);
    }
    if request.starts_with(b"GET /held ") {
        held.notify_one();
        // Until the browser leaves.
        let _ = stream.read_u8().await;
        return;
    }
    let request = String::from_utf8_lossy(&request);
    let path = request.split(' ').nth(1).unwrap_or("/");
    let (headers, body) = pages::answer(path);
    let page = path.split('?').next().unwrap();
    let repaired = repaired.load(Ordering::Relaxed);
    let (status, body) = match page {
        "/stock" if repaired => ("200 OK", r#"{"count": 3}"#.into()),
        "/stock" => ("500 Internal Server Error", "The shelf is gone".into()),
        "/stock.css" if repaired => ("200 OK", "\nh1 { color: green }".into()),
        "/stock.css" => ("200 OK", "\nh1 { color: red }".into()),
        _ => ("200 OK", body),
    };
    let answer = format!(
        "HTTP/1.1 {status}\r\n{headers}Content-Length: {}\r\nConnection: close\r\n\r\n{body}",
        body.len()
    );
    let _ = stream.write_all(answer.as_bytes()).await;
}

/// The directories of one user, for T1000 and for its clients.
pub struct Home(tempfile::TempDir);

impl Home {
    pub fn new() -> Self {
        Self(tempfile::tempdir().unwrap())
    }

    /// With the plugin that lets agents play a person.
    pub async fn start_t1000_with_person(&self) -> T1000 {
        let plugin = program("T1000_TEST_PLUGINS").join("person.so");
        self.start_with(serde_json::json!({"plugins": [{"path": plugin}]}))
            .await
    }

    pub async fn start_t1000(&self) -> T1000 {
        self.start_with(serde_json::json!({})).await
    }

    /// Without the filter lists: they take time, and their rules are those of others.
    async fn start_with(&self, mut config: Value) -> T1000 {
        config["adblock"] = serde_json::json!({"enabled": false});
        fs::create_dir_all(self.0.path().join("t1000")).unwrap();
        fs::write(self.0.path().join("t1000/config.json"), config.to_string()).unwrap();
        let mut process = Command::new(program("T1000"))
            .arg("serve")
            .env("XDG_RUNTIME_DIR", self.0.path())
            .env("XDG_CONFIG_HOME", self.0.path())
            .env("XDG_DATA_HOME", self.0.path().join("data"))
            .stdout(Stdio::piped())
            .stderr(self.open_log())
            .kill_on_drop(true)
            .spawn()
            .unwrap();
        let mut output = BufReader::new(process.stdout.take().unwrap()).lines();
        let ready = within(output.next_line()).await.unwrap();
        assert!(ready.expect("no ready line").contains("is ready"));
        T1000 { process }
    }

    fn log_file(&self) -> PathBuf {
        self.0.path().join("log")
    }

    fn open_log(&self) -> fs::File {
        let mut options = fs::OpenOptions::new();
        let file = options.create(true).append(true).open(self.log_file());
        file.unwrap()
    }

    /// All that T1000 has written to stderr.
    pub fn log(&self) -> String {
        fs::read_to_string(self.log_file()).unwrap_or_default()
    }

    /// Where the recordings are.
    pub fn recordings(&self) -> PathBuf {
        self.0.path().join("data/t1000/recordings")
    }

    pub fn access_file(&self) -> PathBuf {
        self.0.path().join("t1000/mcp.json")
    }

    pub fn access(&self, key: &str) -> String {
        let content = fs::read_to_string(self.access_file()).unwrap();
        let content: Value = serde_json::from_str(&content).unwrap();
        content[key].as_str().unwrap().to_owned()
    }

    /// A client that speaks HTTP.
    pub async fn connect(&self, name: &str) -> Client {
        let config = StreamableHttpClientTransportConfig::with_uri(self.access("url"))
            .auth_header(self.access("token"));
        let transport = StreamableHttpClientTransport::from_config(config);
        let service = client_config(name).serve_with_lifecycle(transport, current());
        Client(within(service).await.unwrap())
    }

    /// A client that starts `t1000-mcp-stdio`.
    pub async fn connect_through_stdio(
        &self,
        name: &str,
        lifecycle: ClientLifecycleMode,
    ) -> Client {
        let mut wrapper = Command::new(program("T1000_MCP_STDIO"));
        wrapper.env("XDG_RUNTIME_DIR", self.0.path());
        let transport = TokioChildProcess::new(wrapper).unwrap();
        let service = client_config(name).serve_with_lifecycle(transport, lifecycle);
        Client(within(service).await.unwrap())
    }
}

impl Drop for Home {
    fn drop(&mut self) {
        if std::thread::panicking() {
            eprintln!("The log of T1000:\n{}", self.log());
        }
    }
}

fn program(variable: &str) -> PathBuf {
    env::var_os(variable)
        .unwrap_or_else(|| panic!("${variable} must name the program; run this with ctest"))
        .into()
}

/// Whether T1000 was built with the recorder.
pub fn has_recorder() -> bool {
    env::var_os("T1000_READ_VIDEO").is_some()
}

/// What a video shows from `time` on, in milliseconds.
#[derive(Clone, Copy, Debug)]
pub struct Shown {
    pub time: u64,
    /// It says "Not recorded".
    pub not_recorded: bool,
    /// 0xRRGGBB, in the middle.
    pub color: u32,
}

#[derive(Debug)]
pub struct Video {
    pub pictures: Vec<Shown>,
    /// The time in milliseconds of each piece, and how loud it is, up to 100.
    pub sounds: Vec<(u64, u32)>,
}

impl Video {
    /// When the pause for a blindfold is, if it is over.
    pub fn pause(&self) -> Option<Range<u64>> {
        let at = self.pictures.iter().position(|shown| shown.not_recorded)?;
        Some(self.pictures[at].time..self.pictures.get(at + 1)?.time)
    }

    /// Two flashes in a row that each have their beep, with quiet between them:
    /// from the start of the first to the end of the second. On a slow machine
    /// some of the sound is lost, so not all flashes are like that.
    pub fn beeping_flashes(&self) -> Vec<Range<u64>> {
        // How many pieces of sound are loud, and how many there are.
        let count = |time: Range<u64>| {
            let sounds = self.sounds.iter().filter(|sound| time.contains(&sound.0));
            let loud = sounds.clone().filter(|sound| sound.1 > 10).count();
            (loud, sounds.count())
        };
        let flashes = self.flashes();
        let pairs = flashes.windows(2).filter(|two| {
            // A beep may end a moment after its flash.
            let (loud, all) = count(two[0].end..two[1].start);
            all > 0 && loud * 2 < all && two.iter().all(|flash| count(flash.clone()).0 > 0)
        });
        pairs.map(|two| two[0].start..two[1].end).collect()
    }

    /// The times in which the page is white, of those that it shows from the
    /// beginning to the end.
    fn flashes(&self) -> Vec<Range<u64>> {
        let mut flashes = vec![];
        let mut began = None;
        let mut before = None;
        for shown in &self.pictures {
            let is_white = (!shown.not_recorded).then_some(shown.color > 0xf0_f0_f0);
            match (before, is_white) {
                (Some(false), Some(true)) => began = Some(shown.time),
                (Some(true), Some(false)) => {
                    flashes.extend(began.take().map(|time| time..shown.time));
                }
                (_, None) => began = None,
                _ => {}
            }
            before = is_white;
        }
        flashes
    }
}

pub async fn read_video(file: &Path) -> Video {
    try_to_read_video(file).await.expect("no video")
}

/// Waits until `is_enough` of a video that is still being written.
pub async fn wait_for_video(file: &Path, is_enough: impl Fn(&Video) -> bool) {
    within(async {
        while !try_to_read_video(file)
            .await
            .is_some_and(|video| is_enough(&video))
        {
            tokio::time::sleep(Duration::from_millis(200)).await;
        }
    })
    .await;
}

/// Nothing if there is not even a beginning.
async fn try_to_read_video(file: &Path) -> Option<Video> {
    let mut command = Command::new(program("T1000_READ_VIDEO"));
    let output = within(command.arg(file).output()).await.unwrap();
    if !output.status.success() {
        return None;
    }
    let text = String::from_utf8(output.stdout).unwrap();
    let mut video = Video {
        pictures: vec![],
        sounds: vec![],
    };
    for line in text.lines() {
        let [time, kind, value] = line.split(' ').collect::<Vec<_>>()[..] else {
            panic!("{line}");
        };
        let (time, value) = (time.parse().unwrap(), value.parse().unwrap());
        if kind == "sound" {
            video.sounds.push((time, value));
        } else {
            video.pictures.push(Shown {
                time,
                not_recorded: kind == "not-recorded",
                color: value,
            });
        }
    }
    Some(video)
}

/// All files in a directory and below, with their content.
pub fn read_files(directory: &Path) -> Vec<(PathBuf, Vec<u8>)> {
    let mut files = Vec::new();
    for entry in fs::read_dir(directory).unwrap() {
        let path = entry.unwrap().path();
        if path.is_dir() {
            files.extend(read_files(&path));
        } else {
            let content = fs::read(&path).unwrap();
            files.push((path, content));
        }
    }
    files
}

fn client_config(name: &str) -> ClientConfig {
    ClientConfig::new(
        ClientCapabilities::default(),
        Implementation::new(name, "1.0"),
    )
}

pub fn current() -> ClientLifecycleMode {
    ClientLifecycleMode::Discover {
        preferred_versions: vec![ProtocolVersion::V_2026_07_28],
    }
}

pub struct T1000 {
    process: Child,
}

impl T1000 {
    /// Sends SIGTERM.
    pub async fn ask_to_stop(&self) {
        let process = self.process.id().unwrap().to_string();
        let killed = Command::new("kill").arg(process).status().await.unwrap();
        assert!(killed.success());
    }

    /// Waits for the end, which has to be a clean one.
    pub async fn finish(mut self) {
        let status = within(self.process.wait()).await.unwrap();
        assert!(status.success(), "{status}");
    }

    pub async fn stop(self) {
        self.ask_to_stop().await;
        self.finish().await;
    }
}

pub struct Client(RunningService<RoleClient, ClientConfig>);

impl Client {
    pub async fn tools(&self) -> Vec<rmcp::model::Tool> {
        within(self.0.list_all_tools()).await.unwrap()
    }

    pub async fn tool_names(&self) -> Vec<String> {
        let tools = self.tools().await;
        tools.into_iter().map(|tool| tool.name.into()).collect()
    }

    pub async fn call(&self, tool: &str, arguments: Value) -> CallToolResult {
        let Value::Object(arguments) = arguments else {
            panic!("{arguments} is not an object");
        };
        let request = CallToolRequestParams::new(tool.to_owned()).with_arguments(arguments);
        within(self.0.call_tool(request)).await.unwrap()
    }

    /// The structured result of a call that has to work. Null if there is none.
    pub async fn result(&self, tool: &str, arguments: Value) -> Value {
        let result = self.call(tool, arguments).await;
        assert_eq!(result.is_error, Some(false), "{tool}: {result:?}");
        result.structured_content.unwrap_or_default()
    }

    /// The page that a call returns, which has to work.
    pub async fn page(&self, tool: &str, arguments: Value) -> String {
        let result = self.call(tool, arguments).await;
        assert_eq!(result.is_error, Some(false), "{tool}: {result:?}");
        // Whatever else there is, comes first.
        let text = result.content.last().unwrap().as_text();
        text.expect("no text").text.clone()
    }

    /// The text of a call that has to fail.
    pub async fn error(&self, tool: &str, arguments: Value) -> String {
        let result = self.call(tool, arguments).await;
        assert_eq!(result.is_error, Some(true), "{tool}: {result:?}");
        result.content[0].as_text().unwrap().text.clone()
    }

    /// Calls a command as the person Ann.
    pub async fn as_person(&self, command: &str, parameters: Value) -> Value {
        let call = serde_json::json!({"command": command, "parameters": parameters.to_string()});
        self.result("person_call", call).await
    }

    /// The same for a command that returns a text.
    pub async fn text_as_person(&self, command: &str, parameters: Value) -> String {
        let call = serde_json::json!({"command": command, "parameters": parameters.to_string()});
        self.page("person_call", call).await
    }

    /// All events plugins have heard, as text.
    pub async fn heard(&self) -> String {
        self.result("person_heard", serde_json::json!({}))
            .await
            .to_string()
    }

    /// The data of all events of this name that plugins have heard.
    pub async fn heard_of(&self, name: &str) -> Vec<Value> {
        let all = self.result("person_heard", serde_json::json!({})).await;
        let events = all["heard"].as_array().unwrap().iter();
        events
            .filter(|event| event["name"] == name)
            .map(|event| event["data"].clone())
            .collect()
    }

    /// Starts a call and gives it up once `started` is done.
    pub async fn give_up(&self, tool: &str, arguments: Value, started: impl Future<Output = ()>) {
        let request = CallToolRequestParams::new(tool.to_owned())
            .with_arguments(arguments.as_object().unwrap().clone());
        let sent = self.0.peer().send_cancellable_request(
            ClientRequest::CallToolRequest(Request::new(request)),
            PeerRequestOptions::no_options(),
        );
        let sent = within(sent).await.unwrap();
        within(started).await;
        within(sent.cancel(None)).await.unwrap();
    }

    /// Opens a session with a tab, and returns both handles.
    pub async fn open_tab(&self) -> (Value, Value) {
        let session = self.result("session_open", serde_json::json!({})).await["session"].clone();
        let tab = self
            .result("tab_open", serde_json::json!({"session": session}))
            .await["tab"]
            .clone();
        (session, tab)
    }
}

/// The reference of the element whose line in `page` has all of `parts` in it.
pub fn reference(page: &str, parts: &str) -> String {
    let line = page.lines().find(|line| line.contains(parts));
    let line = line.unwrap_or_else(|| panic!("no {parts:?} in\n{page}"));
    let (_, rest) = line.split_once("[ref=").expect("no reference");
    rest.split_once(']').unwrap().0.to_owned()
}

/// The process IDs of all guests on this machine.
pub fn guests() -> BTreeSet<PathBuf> {
    let processes = fs::read_dir("/proc").unwrap().flatten();
    processes
        .map(|entry| entry.path())
        .filter(|directory| is_guest(directory))
        .collect()
}

fn is_guest(directory: &Path) -> bool {
    fs::read_to_string(directory.join("comm")).is_ok_and(|name| name.starts_with("alloy_guest"))
}
