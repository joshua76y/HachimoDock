//! Local WorkBuddy permission relay. Unsupported requests stay in WorkBuddy.
#[cfg(unix)]
mod unix {
    use crate::{dsh_approval::MODAL, dsh_question::QuestionSession, usb_serial::UsbSerialManager};
    use serde_json::{json, Value};
    use std::{fs, io::{BufRead, BufReader, Read, Write}, os::unix::{fs::{FileTypeExt, MetadataExt, PermissionsExt}, net::{UnixListener, UnixStream}}, sync::{mpsc, Mutex, OnceLock}, time::{Duration, Instant}};

    struct Pending { id: String, board: String, generation: u64, usb: UsbSerialManager, tx: mpsc::SyncSender<Value> }
    // Only record categorical outcomes; commands, paths and session IDs stay private.
    #[cfg(not(test))]
    fn trace(outcome: &str) {
        if let Ok(home) = crate::get_home_dir() {
            let path = home.join(".claw-pet").join("workbuddy-permission").join("diagnostic.log");
            if let Ok(mut file) = fs::OpenOptions::new().create(true).append(true).open(path) {
                let ms = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default().as_millis();
                let _ = writeln!(file, "{ms} {outcome}");
            }
        }
    }
    #[cfg(test)] fn trace(_: &str) {}
    fn pending() -> &'static Mutex<Option<Pending>> { static P: OnceLock<Mutex<Option<Pending>>> = OnceLock::new(); P.get_or_init(|| Mutex::new(None)) }
    fn ident(v: &Value) -> Option<&str> { v.as_str().filter(|s| !s.is_empty() && s.len() <= 128 && !s.chars().any(char::is_control) && s.trim() == *s) }
    fn text_line(v: &Value, max: usize) -> Option<&str> { v.as_str().filter(|s| !s.trim().is_empty() && s.len() <= max && !s.chars().any(char::is_control)) }
    fn safe_json(value: &Value, depth: usize) -> bool {
        if depth > 32 { return false; }
        match value {
            Value::Null | Value::Bool(_) | Value::String(_) => true,
            Value::Number(n) => n.as_i64().is_some_and(|v| (-9_007_199_254_740_991..=9_007_199_254_740_991).contains(&v)) ||
                n.as_u64().is_some_and(|v| v <= 9_007_199_254_740_991),
            Value::Array(items) => items.iter().all(|v| safe_json(v, depth + 1)),
            Value::Object(items) => items.values().all(|v| safe_json(v, depth + 1)),
        }
    }
    fn decode(v: &Value) -> Option<(&str, &str, &str, &str, &str)> {
        let outer = v.get("requestId")?.as_str()?;
        if outer.len() != 32 || !outer.bytes().all(|b| b.is_ascii_hexdigit()) { return None; }
        let r = v.get("request")?;
        let session = ident(r.get("sessionId")?)?;
        ident(r.get("callId")?)?;
        let tool = ident(r.get("tool")?)?;
        if tool.len() > 80 || tool.to_ascii_lowercase().starts_with("mcp_") || tool.to_ascii_lowercase().starts_with("mcp:") { return None; }
        let cwd = text_line(r.get("cwd")?, 1000)?;
        let input_json = text_line(r.get("inputJson")?, 2000)?;
        let input: Value = serde_json::from_str(input_json).ok()?;
        let object = input.as_object()?;
        if !safe_json(&input, 0) { return None; }
        if tool == "Bash" {
            let command = object.get("command")?.as_str()?;
            if command.trim().is_empty() || command.chars().any(char::is_control) { return None; }
        } else if tool == "run_command" {
            let command = object.get("CommandLine")?.as_str()?;
            if command.trim().is_empty() || command.chars().any(char::is_control) { return None; }
        }
        Some((outer, session, tool, cwd, input_json))
    }
    fn exact_keys(v: &Value, allowed: &[&str]) -> bool {
        v.as_object().is_some_and(|m| m.keys().all(|k| allowed.contains(&k.as_str())))
    }
    fn question_text(v: &Value, max: usize, required: bool) -> bool {
        v.as_str().is_some_and(|s| (!required || !s.is_empty()) && s.len() <= max && s.trim() == s && !s.chars().any(char::is_control))
    }
    fn decode_question(v: &Value) -> Option<(&str, &str, &Value)> {
        let outer = v.get("requestId")?.as_str()?;
        if outer.len() != 32 || !outer.bytes().all(|b| b.is_ascii_hexdigit()) { return None; }
        let request = v.get("request")?;
        if !exact_keys(request, &["sessionId", "callId", "questions"]) { return None; }
        let session = ident(request.get("sessionId")?)?;
        ident(request.get("callId")?)?;
        let questions = request.get("questions")?;
        let items = questions.as_array().filter(|v| (1..=3).contains(&v.len()))?;
        let mut names = std::collections::HashSet::new();
        for (index, q) in items.iter().enumerate() {
            if !exact_keys(q, &["id", "question", "header", "options", "multiSelect"]) ||
                q.get("id")?.as_str()? != format!("q{index}") || !question_text(q.get("question")?, 1024, true) ||
                !names.insert(q.get("question")?.as_str()?) || !question_text(q.get("header")?, 128, false) ||
                !q.get("multiSelect")?.is_boolean() { return None; }
            let options = q.get("options")?.as_array().filter(|v| (2..=6).contains(&v.len()))?;
            let mut labels = std::collections::HashSet::new();
            for option in options {
                if !exact_keys(option, &["label", "description"]) || !question_text(option.get("label")?, 192, true) ||
                    !question_text(option.get("description")?, 512, false) || !labels.insert(option.get("label")?.as_str()?) { return None; }
            }
        }
        Some((outer, session, questions))
    }
    pub fn device_action(v: &Value) -> bool {
        let Some(id) = v.get("requestId").and_then(Value::as_str).filter(|id| {
            id.starts_with("wb-") || id.starts_with("cd-") || id.starts_with("ag-") || id.starts_with("gm-")
        }) else { return false; };
        if let Ok(guard) = pending().lock() {
            if let Some(p) = guard.as_ref().filter(|p| p.id == id && p.usb.approval_connection() == Some((p.board.clone(), p.generation))) {
                let _ = p.tx.try_send(v.clone());
            }
        }
        true
    }
    #[derive(Clone, Copy, PartialEq, Eq)]
    enum RouteKind { Permission, Question, Bubble }
    fn read_request(stream: UnixStream) -> Option<(UnixStream, RouteKind, &'static str, Value)> {
        stream.set_read_timeout(Some(Duration::from_secs(2))).ok()?;
        let mut reader = BufReader::new(stream);
        let mut line = String::new();
        reader.read_line(&mut line).ok()?;
        let (kind, agent) = match line.as_str() {
            "POST /workbuddy/permission HTTP/1.1\r\n" => (RouteKind::Permission, "workbuddy"),
            "POST /workbuddy/question HTTP/1.1\r\n" => (RouteKind::Question, "workbuddy"),
            "POST /codex/permission HTTP/1.1\r\n" => (RouteKind::Permission, "codex"),
            "POST /codex/question HTTP/1.1\r\n" => (RouteKind::Question, "codex"),
            "POST /antigravity/permission HTTP/1.1\r\n" => (RouteKind::Permission, "antigravity"),
            "POST /antigravity/question HTTP/1.1\r\n" => (RouteKind::Question, "antigravity"),
            "POST /gemini-app/question HTTP/1.1\r\n" => (RouteKind::Question, "gemini-app"),
            "POST /gemini-app/bubble HTTP/1.1\r\n" => (RouteKind::Bubble, "gemini-app"),
            _ => return None,
        };
        let mut length = None;
        let mut total = line.len();
        loop {
            line.clear(); reader.read_line(&mut line).ok()?; total += line.len();
            if total > 8192 || line.is_empty() { return None; }
            if line == "\r\n" { break; }
            if let Some((key, val)) = line.split_once(':') {
                if key.eq_ignore_ascii_case("content-length") {
                    if length.is_some() { return None; }
                    length = val.trim().parse::<usize>().ok();
                }
            }
        }
        // Escaped labels and descriptions can exceed 32 KiB even though every
        // individual question is within the device's display limits.
        let n = length.filter(|n| *n > 0 && *n <= 65536)?;
        let mut body = vec![0; n]; reader.read_exact(&mut body).ok()?;
        Some((reader.into_inner(), kind, agent, serde_json::from_slice(&body).ok()?))
    }
    fn respond(mut stream: UnixStream, id: &str, result: Option<Value>) {
        let mut body = result.filter(Value::is_object).unwrap_or_else(|| json!({}));
        body["requestId"] = json!(id);
        let body = body.to_string();
        let _ = write!(stream, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}", body.len(), body);
    }
    fn wait_for_question_scope(usb: &UsbSerialManager, conn: &(String, u64), agent: &str, session: &str, timeout: Duration) -> bool {
        let started = Instant::now();
        loop {
            if usb.approval_connection().as_ref() != Some(conn) { return false; }
            if let Some(bound) = usb.exact_follow_session(&conn.0, conn.1, agent) { return bound == session; }
            let state = usb.follow_scope_diagnostic(&conn.0, conn.1, agent);
            if !matches!(state, "scope_absent" | "scope_session_absent") || started.elapsed() >= timeout { return false; }
            std::thread::sleep(Duration::from_millis(40));
        }
    }
    fn agent_prefix(agent: &str) -> &'static str {
        match agent {
            "codex" => "cd",
            "antigravity" => "ag",
            "gemini-app" => "gm",
            _ => "wb",
        }
    }
    fn agent_display(agent: &str) -> &'static str {
        match agent {
            "codex" => "Codex",
            "antigravity" => "Antigravity",
            "gemini-app" => "Gemini",
            _ => "WorkBuddy",
        }
    }
    fn decode_bubble(v: &Value) -> Option<(&str, &str)> {
        let outer = v.get("requestId")?.as_str()?;
        if outer.len() != 32 || !outer.bytes().all(|b| b.is_ascii_hexdigit()) { return None; }
        let text = v.get("request")?.get("text")?.as_str()?.trim();
        if text.is_empty() || text.len() > 1024 { return None; }
        Some((outer, text))
    }
    fn handle(stream: UnixStream, usb: UsbSerialManager) {
        let Some((stream, kind, agent, data)) = read_request(stream) else { trace("invalid_http"); return; };
        if kind == RouteKind::Bubble {
            let Some((outer, text)) = decode_bubble(&data) else { trace("invalid_bubble"); respond(stream, "", None); return; };
            let ok = usb.send("speech/text", &json!({
                "text": text,
                "source": "gemini-app",
                "agentId": "gemini-app",
                "directMcp": true,
            })).is_ok();
            trace(if ok { "bubble_sent" } else { "bubble_send_failed" });
            respond(stream, outer, Some(json!({ "ok": ok })));
            return;
        }
        let is_question = kind == RouteKind::Question;
        let prefix = agent_prefix(agent);
        let (outer, session, event) = if is_question {
            let Some((outer, session, questions)) = decode_question(&data) else { trace("invalid_question"); respond(stream, "", None); return; };
            (outer, session, json!({"requestId":format!("{prefix}-{outer}"),"sessionId":session,"questions":questions}))
        } else {
            let Some((outer, session, tool, cwd, input_json)) = decode(&data) else { trace("invalid_request"); respond(stream, "", None); return; };
            let parsed_input = serde_json::from_str::<Value>(input_json).ok();
            let command_text = parsed_input.as_ref().and_then(|v| {
                v.get("CommandLine").or_else(|| v.get("command")).and_then(Value::as_str)
            });
            let (question_text, detail_text) = if let Some(cmd) = command_text.filter(|s| !s.trim().is_empty()) {
                let compact = format!("命令: {}\n目录: {cwd}", cmd.trim());
                if compact.len() <= 1024 {
                    (compact, String::new())
                } else {
                    // Keep question within QuestionSession's 1024-byte cap and place long commands in detail (2048-byte budget).
                    (format!("工作目录: {cwd}"), format!("命令: {}", cmd.trim()))
                }
            } else {
                (format!("工作目录: {cwd}"), format!("工具输入: {input_json}"))
            };
            (outer, session, json!({"requestId":format!("{prefix}-{outer}"),"sessionId":session,"questions":[{
                "id":format!("{agent}-permission"), "header":format!("{} {tool} 授权", agent_display(agent)),
                "question":question_text, "detail":detail_text,
                "options":[{"label":"允许"},{"label":"拒绝"}]}]}))
        };
        let Some(conn) = usb.approval_connection() else { trace("device_disconnected"); respond(stream, outer, None); return; };
        let direct_mcp = agent == "gemini-app" && session == "gemini-app";
        let bound = if direct_mcp { true }
            else if is_question || agent == "antigravity" { wait_for_question_scope(&usb, &conn, agent, session, Duration::from_millis(1500)) }
            else { usb.exact_follow_session(&conn.0, conn.1, agent).as_deref() == Some(session) };
        if !bound { trace(usb.follow_scope_diagnostic(&conn.0, conn.1, agent)); respond(stream, outer, None); return; }
        let Ok(_modal) = MODAL.try_lock() else { trace("device_modal_busy"); respond(stream, outer, None); return; };
        if usb.status().capabilities["questionSelection"] != "p4-question-v1" { trace("device_capability_missing"); respond(stream, outer, None); return; }
        let id = format!("{prefix}-{outer}");
        let Ok(mut model) = QuestionSession::from_event(&event) else { trace("unsupported_presentation"); respond(stream, outer, None); return; };
        let (tx, rx) = mpsc::sync_channel(8);
        if let Ok(mut p) = pending().lock() { *p = Some(Pending { id: id.clone(), board: conn.0.clone(), generation: conn.1, usb: usb.clone(), tx }); } else { respond(stream, outer, None); return; }
        let mut result = None;
        let mut active = model.screen().ok().and_then(|screen| usb.send_approval_bound(&conn.0, conn.1, "question/screen", &screen).ok()).is_some();
        trace(if active { "screen_sent" } else { "screen_send_failed" });
        let _ = stream.set_read_timeout(Some(Duration::from_millis(10)));
        let start = Instant::now();
        while active {
            if usb.approval_connection().as_ref() != Some(&conn)
                || (!direct_mcp && usb.exact_follow_session(&conn.0, conn.1, agent).as_deref() != Some(session))
                || start.elapsed() >= Duration::from_secs(90) { break; }
            match rx.try_recv() {
                Ok(action) => {
                    let screen = match model.screen() { Ok(v) => v, Err(_) => break };
                    let rid = action["requestId"].as_str().unwrap_or("");
                    let sid = action["sessionId"].as_str().unwrap_or("");
                    let revision = action["revision"].as_u64().unwrap_or(0);
                    let name = action["action"].as_str().unwrap_or("");
                    if name == "cancel" && rid == id && sid == session && revision == screen["revision"].as_u64().unwrap_or(0) { break; }
                    match model.apply_action(rid, sid, revision, name) {
                        Ok(Some(answer)) => {
                            result = if is_question { Some(answer) } else {
                                match answer["answers"][0]["selected"][0].as_str() {
                                    Some("允许") => Some(json!({"decision":"allow"})),
                                    Some("拒绝") => Some(json!({"decision":"deny"})), _ => None
                                }
                            };
                            break;
                        }
                        Ok(None) => active = model.screen().ok().and_then(|screen| usb.send_approval_bound(&conn.0, conn.1, "question/screen", &screen).ok()).is_some(),
                        Err(_) if revision == screen["revision"].as_u64().unwrap_or(0) => { let _ = usb.send_approval_bound(&conn.0, conn.1, "question/retry", &json!({"requestId":id,"revision":revision})); },
                        Err(_) => { let _ = usb.send_approval_bound(&conn.0, conn.1, "question/screen", &screen); }
                    }
                }
                Err(mpsc::TryRecvError::Disconnected) => break,
                Err(mpsc::TryRecvError::Empty) => {}
            }
            let mut byte = [0u8; 1];
            match (&stream).read(&mut byte) {
                Ok(0) | Ok(_) => break,
                Err(e) if matches!(e.kind(), std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut | std::io::ErrorKind::Interrupted) => {},
                Err(_) => break,
            }
            std::thread::sleep(Duration::from_millis(40));
        }
        if let Ok(mut p) = pending().lock() { if p.as_ref().is_some_and(|p| p.id == id) { p.take(); } }
        let _ = usb.send_approval_bound(&conn.0, conn.1, "question/cancel", &json!({"requestId":id}));
        if usb.approval_connection().as_ref() != Some(&conn)
            || (!direct_mcp && usb.exact_follow_session(&conn.0, conn.1, agent).as_deref() != Some(session)) { result = None; }
        trace(if result.is_some() { "decision_returned" } else { "no_decision" });
        respond(stream, outer, result);
    }
    pub fn start(usb: UsbSerialManager) {
        std::thread::spawn(move || {
            let Ok(home) = crate::get_home_dir() else { return; };
            let dir = home.join(".claw-pet").join("workbuddy-permission");
            if fs::create_dir_all(&dir).is_err() { return; }
            let Ok(meta) = fs::symlink_metadata(&dir) else { return; };
            if !meta.is_dir() || meta.uid() != unsafe { libc::geteuid() } || fs::set_permissions(&dir, fs::Permissions::from_mode(0o700)).is_err() { return; }
            let path = dir.join("bridge.sock");
            if let Ok(meta) = fs::symlink_metadata(&path) {
                if !meta.file_type().is_socket() || UnixStream::connect(&path).is_ok() || fs::remove_file(&path).is_err() { return; }
            }
            let Ok(listener) = UnixListener::bind(&path) else { return; };
            for stream in listener.incoming() { if let Ok(stream) = stream { let usb = usb.clone(); std::thread::spawn(move || handle(stream, usb)); } }
        });
    }
    #[cfg(test)] mod tests {
        use super::*;
        #[test] fn codex_permission_routes_only_to_the_followed_codex_session() {
            let (usb, frames) = UsbSerialManager::question_test_connection("codex-session");
            usb.question_test_switch_agent("codex");
            let (mut client, server) = UnixStream::pair().unwrap();
            client.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
            let worker = std::thread::spawn(move || handle(server, usb));
            let body = json!({"requestId":"0123456789abcdef0123456789abcdef", "request":{
                "sessionId":"codex-session", "callId":"turn-a", "tool":"Bash", "cwd":"/tmp", "inputJson":"{\"command\":\"pwd\"}"
            }}).to_string();
            write!(client,"POST /codex/permission HTTP/1.1\r\nContent-Length: {}\r\n\r\n{}",body.len(),body).unwrap();
            loop {
                let frame = frames.recv_timeout(Duration::from_secs(3)).expect("Codex device screen");
                if frame["topic"] != "question/screen" { continue; }
                let page = &frame["payload"];
                let action = if page["kind"] == "option" && page["optionIndex"] == 1 {
                    if page["selected"] == true { "confirm" } else { "select" }
                } else { "next" };
                assert!(device_action(&json!({"requestId":page["requestId"],"sessionId":page["sessionId"],"revision":page["revision"],"action":action})));
                if action == "confirm" { break; }
            }
            let mut response = String::new(); client.read_to_string(&mut response).unwrap();
            let response: Value = serde_json::from_str(response.split_once("\r\n\r\n").unwrap().1).unwrap();
            assert_eq!(response["decision"], "deny");
            worker.join().unwrap();
        }
        #[test] fn codex_permission_rejects_another_agent_or_session() {
            for (agent, session) in [("workbuddy", "codex-session"), ("codex", "different-session")] {
                let (usb, frames) = UsbSerialManager::question_test_connection(session);
                usb.question_test_switch_agent(agent);
                let (mut client, server) = UnixStream::pair().unwrap();
                let worker = std::thread::spawn(move || handle(server, usb));
                let body = json!({"requestId":"0123456789abcdef0123456789abcdef", "request":{
                    "sessionId":"codex-session", "callId":"turn-a", "tool":"Bash", "cwd":"/tmp", "inputJson":"{\"command\":\"pwd\"}"
                }}).to_string();
                write!(client,"POST /codex/permission HTTP/1.1\r\nContent-Length: {}\r\n\r\n{}",body.len(),body).unwrap();
                let mut response = String::new(); client.read_to_string(&mut response).unwrap();
                let response: Value = serde_json::from_str(response.split_once("\r\n\r\n").unwrap().1).unwrap();
                assert!(response.get("decision").is_none());
                assert!(frames.try_recv().is_err());
                worker.join().unwrap();
            }
        }
        #[test] fn a_new_follow_scope_can_settle_before_a_question_is_admitted() {
            let (usb, _frames) = UsbSerialManager::question_test_connection("");
            let other = usb.clone();
            let setter = std::thread::spawn(move || { std::thread::sleep(Duration::from_millis(80)); other.question_test_switch_session("session-a"); });
            let conn = ("test-board".to_string(), 1);
            assert!(wait_for_question_scope(&usb, &conn, "workbuddy", "session-a", Duration::from_millis(500)));
            setter.join().unwrap();
            assert!(!wait_for_question_scope(&usb, &conn, "workbuddy", "other", Duration::from_millis(500)));
        }
        #[test] fn javascript_hook_contract_round_trips_through_native_relay() {
            let (usb, frames) = UsbSerialManager::question_test_connection("session-a");
            let dir = tempfile::Builder::new().prefix("wb-e2e-").tempdir_in("/tmp").unwrap();
            let path = dir.path().join("bridge.sock");
            let listener = UnixListener::bind(&path).unwrap();
            let worker = std::thread::spawn(move || { let (stream, _) = listener.accept().unwrap(); handle(stream, usb); });
            let hooks = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("bridge/hooks");
            let script = r#"
              const q=require(process.argv[1]+'/workbuddy-question.js');
              const c=require(process.argv[1]+'/workbuddy-permission-client.js');
              const r=q.parseQuestion({hook_event_name:'PreToolUse',tool_name:'AskUserQuestion',session_id:'session-a',tool_use_id:'call-a',
                tool_input:{questions:[{question:'选哪个？',header:'测试',options:[{label:'甲',description:'第一项'},{label:'乙',description:'第二项'}]}]}});
              c.requestQuestion(process.argv[2],r,3000).then(x=>process.stdout.write(JSON.stringify(q.questionHookResponse(r,x))));
            "#;
            let child = std::process::Command::new("node").arg("-e").arg(script).arg(hooks).arg(&path)
                .stdout(std::process::Stdio::piped()).stderr(std::process::Stdio::piped()).spawn().unwrap();
            loop {
                let frame = frames.recv_timeout(Duration::from_secs(3)).expect("device screen");
                if frame["topic"] != "question/screen" { continue; }
                let page = &frame["payload"];
                let action = if page["kind"] == "option" && page["optionIndex"] == 1 {
                    if page["selected"] == true { "confirm" } else { "select" }
                } else { "next" };
                assert!(device_action(&json!({"requestId":page["requestId"],"sessionId":page["sessionId"],
                    "revision":page["revision"],"action":action})));
                if action == "confirm" { break; }
            }
            let output = child.wait_with_output().unwrap();
            assert!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
            let result: Value = serde_json::from_slice(&output.stdout).unwrap();
            assert_eq!(result, json!({"hookSpecificOutput":{"hookEventName":"PreToolUse","updatedInput":{"answers":{"选哪个？":"乙"}}}}));
            worker.join().unwrap();
        }
        #[test] fn question_socket_to_device_and_back_preserves_the_selected_answer() {
            let (usb, frames) = UsbSerialManager::question_test_connection("session-a");
            let (mut client, server) = UnixStream::pair().unwrap();
            client.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
            let worker = std::thread::spawn(move || handle(server, usb));
            let body = json!({"requestId":"0123456789abcdef0123456789abcdef", "request":{
                "sessionId":"session-a", "callId":"call-a", "questions":[{
                    "id":"q0", "question":"选择方案？", "header":"测试", "multiSelect":false,
                    "options":[{"label":"甲","description":"第一项"},{"label":"乙","description":"第二项"}]
                }]}}).to_string();
            write!(client,"POST /workbuddy/question HTTP/1.1\r\nContent-Length: {}\r\n\r\n{}",body.len(),body).unwrap();
            let mut stale_checked = false;
            loop {
                let frame = frames.recv_timeout(Duration::from_secs(3)).expect("device screen");
                if frame["topic"] != "question/screen" { continue; }
                let page = &frame["payload"];
                if !stale_checked {
                    stale_checked = true;
                    assert!(device_action(&json!({"requestId":page["requestId"],"sessionId":page["sessionId"],"revision":0,"action":"confirm"})));
                    continue;
                }
                let action = if page["kind"] == "option" && page["optionIndex"] == 1 {
                    if page["selected"] == true { "confirm" } else { "select" }
                } else { "next" };
                assert!(device_action(&json!({"requestId":page["requestId"],"sessionId":page["sessionId"],
                    "revision":page["revision"],"action":action})));
                if action == "confirm" { break; }
            }
            let mut response = String::new(); client.read_to_string(&mut response).unwrap();
            let body: Value = serde_json::from_str(response.split_once("\r\n\r\n").unwrap().1).unwrap();
            assert_eq!(body["requestId"], "0123456789abcdef0123456789abcdef");
            assert_eq!(body["answers"], json!([{"id":"q0","selected":["乙"]}]));
            worker.join().unwrap();
            let cancel = frames.recv_timeout(Duration::from_secs(2)).unwrap();
            assert_eq!(cancel["topic"], "question/cancel");
        }
        #[test] fn question_returns_no_answer_after_the_followed_session_changes() {
            let (usb, frames) = UsbSerialManager::question_test_connection("session-a");
            let worker_usb = usb.clone();
            let (mut client, server) = UnixStream::pair().unwrap();
            client.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
            let worker = std::thread::spawn(move || handle(server, worker_usb));
            let body = json!({"requestId":"1123456789abcdef0123456789abcdef", "request":{
                "sessionId":"session-a", "callId":"call-a", "questions":[{
                    "id":"q0", "question":"选择？", "header":"", "multiSelect":false,
                    "options":[{"label":"甲","description":""},{"label":"乙","description":""}]
                }]}}).to_string();
            write!(client,"POST /workbuddy/question HTTP/1.1\r\nContent-Length: {}\r\n\r\n{}",body.len(),body).unwrap();
            let screen = frames.recv_timeout(Duration::from_secs(3)).unwrap();
            assert_eq!(screen["topic"], "question/screen");
            usb.question_test_switch_session("session-b");
            let page = &screen["payload"];
            assert!(device_action(&json!({"requestId":page["requestId"], "sessionId":page["sessionId"],
                "revision":page["revision"], "action":"confirm"})));
            let mut response = String::new(); client.read_to_string(&mut response).unwrap();
            let body: Value = serde_json::from_str(response.split_once("\r\n\r\n").unwrap().1).unwrap();
            assert!(body.get("answers").is_none());
            worker.join().unwrap();
        }
        #[test] fn permission_socket_returns_only_the_device_selected_decision() {
            let (usb, frames) = UsbSerialManager::question_test_connection("session-a");
            let (mut client, server) = UnixStream::pair().unwrap();
            client.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
            let worker = std::thread::spawn(move || handle(server, usb));
            let body = json!({"requestId":"2123456789abcdef0123456789abcdef", "request":{
                "sessionId":"session-a", "callId":"call-a", "tool":"Write", "cwd":"/tmp",
                "inputJson":"{\"file_path\":\"/tmp/test\",\"content\":\"example\"}"
            }}).to_string();
            write!(client,"POST /workbuddy/permission HTTP/1.1\r\nContent-Length: {}\r\n\r\n{}",body.len(),body).unwrap();
            loop {
                let frame = frames.recv_timeout(Duration::from_secs(3)).expect("device screen");
                if frame["topic"] != "question/screen" { continue; }
                let page = &frame["payload"];
                let action = if page["kind"] == "option" && page["text"] == "拒绝" {
                    if page["selected"] == true { "confirm" } else { "select" }
                } else { "next" };
                assert!(device_action(&json!({"requestId":page["requestId"],"sessionId":page["sessionId"],
                    "revision":page["revision"],"action":action})));
                if action == "confirm" { break; }
            }
            let mut response = String::new(); client.read_to_string(&mut response).unwrap();
            let body: Value = serde_json::from_str(response.split_once("\r\n\r\n").unwrap().1).unwrap();
            assert_eq!(body["requestId"], "2123456789abcdef0123456789abcdef");
            assert_eq!(body["decision"], "deny");
            worker.join().unwrap();
        }
        #[test] fn largest_escaped_question_batch_passes_transport_limit() {
            let questions: Vec<_> = (0..3).map(|i| json!({
                "id":format!("q{i}"), "question":format!("{i}{}", "\\".repeat(1023)),
                "header":"\\".repeat(128), "multiSelect":true,
                "options":(0..6).map(|j| json!({"label":format!("{j}{}", "\\".repeat(191)), "description":"\\".repeat(512)})).collect::<Vec<_>>()
            })).collect();
            let body = json!({"requestId":"0123456789abcdef0123456789abcdef","request":{"sessionId":"s","callId":"c","questions":questions}}).to_string();
            assert!(body.len() > 32768 && body.len() < 65536);
            let (client, server) = UnixStream::pair().unwrap();
            let writer = std::thread::spawn(move || {
                let mut client = client;
                write!(client,"POST /workbuddy/question HTTP/1.1\r\nContent-Length: {}\r\n\r\n{}",body.len(),body).unwrap();
            });
            let (_, kind, _, parsed) = read_request(server).expect("valid bounded request");
            assert!(kind == RouteKind::Question && decode_question(&parsed).is_some());
            writer.join().unwrap();
        }
        #[test] fn question_contract_rejects_hidden_or_duplicate_data() {
            let mut v = json!({"requestId":"0123456789abcdef0123456789abcdef","request":{"sessionId":"s","callId":"c","questions":[
                {"id":"q0","question":"选择？","header":"","multiSelect":false,"options":[{"label":"甲","description":"第一项"},{"label":"乙","description":"第二项"}]}]}});
            let (_, session, questions) = decode_question(&v).unwrap();
            assert!(QuestionSession::from_event(&json!({"requestId":"wb-test","sessionId":session,"questions":questions})).is_ok());
            v["request"]["questions"][0]["hidden"] = json!("not shown"); assert!(decode_question(&v).is_none());
            v["request"]["questions"][0].as_object_mut().unwrap().remove("hidden");
            v["request"]["questions"][0]["options"][1]["label"] = json!("甲"); assert!(decode_question(&v).is_none());
        }
        #[test] fn request_requires_complete_short_command_and_identity() {
            let mut v = json!({"requestId":"0123456789abcdef0123456789abcdef","request":{"sessionId":"s","callId":"c","tool":"Bash","cwd":"/tmp/a","inputJson":"{\"command\":\"pwd\"}"}});
            assert!(decode(&v).is_some());
            v["request"]["tool"] = json!("Write");
            v["request"]["inputJson"] = json!("{\"file_path\":\"/tmp/a\",\"content\":\"hello\"}");
            assert!(decode(&v).is_some());
            v["request"]["tool"] = json!("mcp__remote__write"); assert!(decode(&v).is_none());
            v["request"]["tool"] = json!("Write"); v["request"]["inputJson"] = json!("{\"n\":9007199254740992}"); assert!(decode(&v).is_none());
            v["request"]["tool"] = json!("Bash");
            v["request"]["inputJson"] = json!("x".repeat(2001)); assert!(decode(&v).is_none());
            v["request"]["inputJson"] = json!("{\"command\":\"pwd\\nrm x\"}"); assert!(decode(&v).is_none());
            v["request"]["inputJson"] = json!("{\"command\":\"pwd\"}"); v["request"]["callId"] = json!(""); assert!(decode(&v).is_none());
        }
        #[test] fn long_permission_requires_an_explicit_choice_after_full_details() {
            let event = json!({"requestId":"wb-test","sessionId":"s","questions":[{
                "id":"workbuddy-permission", "header":"WorkBuddy Bash 授权",
                "question":format!("工作目录: /{}", "a".repeat(200)),
                "detail":format!("命令: echo {}", "b".repeat(500)),
                "options":[{"label":"允许"},{"label":"拒绝"}]}]});
            let mut model = QuestionSession::from_event(&event).unwrap();
            let mut pages = 0;
            loop {
                let screen = model.screen().unwrap();
                let rev = screen["revision"].as_u64().unwrap();
                if screen["kind"] == "option" {
                    assert!(pages >= 5);
                    model.apply_action("wb-test", "s", rev, "select").unwrap();
                    let rev = model.screen().unwrap()["revision"].as_u64().unwrap();
                    let answer = model.apply_action("wb-test", "s", rev, "confirm").unwrap().unwrap();
                    assert_eq!(answer["answers"][0]["selected"][0], "允许");
                    break;
                }
                assert!(model.apply_action("wb-test", "other", rev, "next").is_err());
                model.apply_action("wb-test", "s", rev, "next").unwrap();
                pages += 1;
            }
        }
        #[test] fn codex_and_antigravity_and_gemini_questions_route_and_answer() {
            for (route, agent, session) in [
                ("/codex/question", "codex", "codex-s1"),
                ("/antigravity/question", "antigravity", "ag-conv-1"),
                ("/gemini-app/question", "gemini-app", "gemini-app"),
            ] {
                let (usb, frames) = UsbSerialManager::question_test_connection(session);
                usb.question_test_switch_agent(if agent == "gemini-app" { "codex" } else { agent });
                let (mut client, server) = UnixStream::pair().unwrap();
                client.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
                let worker = std::thread::spawn(move || handle(server, usb));
                let body = json!({"requestId":"0123456789abcdef0123456789abcdef", "request":{
                    "sessionId": session, "callId":"call-1", "questions":[{
                        "id":"q0","question":"选择方案？","header":"方案","multiSelect":false,
                        "options":[{"label":"方案A","description":"稳妥"},{"label":"方案B","description":"激进"}]
                    }]
                }}).to_string();
                write!(client,"POST {route} HTTP/1.1\r\nContent-Length: {}\r\n\r\n{}",body.len(),body).unwrap();
                loop {
                    let frame = frames.recv_timeout(Duration::from_secs(3)).expect("question screen");
                    if frame["topic"] != "question/screen" { continue; }
                    let page = &frame["payload"];
                    let action = if page["kind"] == "option" && page["optionIndex"] == 1 {
                        if page["selected"] == true { "confirm" } else { "select" }
                    } else { "next" };
                    assert!(device_action(&json!({"requestId":page["requestId"],"sessionId":page["sessionId"],"revision":page["revision"],"action":action})));
                    if action == "confirm" { break; }
                }
                let mut response = String::new(); client.read_to_string(&mut response).unwrap();
                let response: Value = serde_json::from_str(response.split_once("\r\n\r\n").unwrap().1).unwrap();
                assert_eq!(response["answers"][0]["selected"][0], "方案B");
                worker.join().unwrap();
            }
        }
        #[test] fn antigravity_run_command_permission_routes_and_approves() {
            let (usb, frames) = UsbSerialManager::question_test_connection("ag-s1");
            usb.question_test_switch_agent("antigravity");
            let (mut client, server) = UnixStream::pair().unwrap();
            client.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
            let worker = std::thread::spawn(move || handle(server, usb));
            let body = json!({"requestId":"fedcba9876543210fedcba9876543210", "request":{
                "sessionId":"ag-s1", "callId":"toolu-1", "tool":"run_command", "cwd":"/tmp",
                "inputJson":"{\"CommandLine\":\"npm test\"}"
            }}).to_string();
            write!(client,"POST /antigravity/permission HTTP/1.1\r\nContent-Length: {}\r\n\r\n{}",body.len(),body).unwrap();
            loop {
                let frame = frames.recv_timeout(Duration::from_secs(3)).expect("ag approval screen");
                if frame["topic"] != "question/screen" { continue; }
                let page = &frame["payload"];
                let action = if page["kind"] == "option" && page["optionIndex"] == 0 {
                    if page["selected"] == true { "confirm" } else { "select" }
                } else { "next" };
                assert!(device_action(&json!({"requestId":page["requestId"],"sessionId":page["sessionId"],"revision":page["revision"],"action":action})));
                if action == "confirm" { break; }
            }
            let mut response = String::new(); client.read_to_string(&mut response).unwrap();
            let response: Value = serde_json::from_str(response.split_once("\r\n\r\n").unwrap().1).unwrap();
            assert_eq!(response["decision"], "allow");
            worker.join().unwrap();
        }
    }
}
#[cfg(unix)] pub(crate) use unix::{device_action, start};
#[cfg(not(unix))] pub(crate) fn start(_: crate::usb_serial::UsbSerialManager) {}
#[cfg(not(unix))] pub(crate) fn device_action(_: &serde_json::Value) -> bool { false }
