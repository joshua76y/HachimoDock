//! Bounded, lossless selection model for a DSH question batch. No transport or
//! device action is performed here; malformed input never produces an answer.
use crate::{dsh_auth, usb_serial::UsbSerialManager};
use serde_json::{json, Value};
use std::collections::HashMap;
use std::collections::HashSet;
use std::sync::{mpsc, Mutex, OnceLock};
use std::time::Duration;

struct PendingRelay {
    sender: mpsc::SyncSender<Option<Value>>,
    epoch: String,
    board: String,
    generation: u64,
    usb: UsbSerialManager,
    presented: bool,
}
fn pending_relays() -> &'static Mutex<HashMap<String, PendingRelay>> {
    static PENDING: OnceLock<Mutex<HashMap<String, PendingRelay>>> = OnceLock::new();
    PENDING.get_or_init(|| Mutex::new(HashMap::new()))
}

pub(crate) fn cancel_request(id: &str) {
    if let Some(p) = pending_relays().lock().ok().and_then(|mut p| p.remove(id)) {
        let _ = p.sender.try_send(None);
    }
}
pub(crate) fn cancel_epoch(epoch: &str) {
    let ids: Vec<String> = pending_relays()
        .lock()
        .map(|p| {
            p.iter()
                .filter(|(_, v)| v.epoch == epoch)
                .map(|(k, _)| k.clone())
                .collect()
        })
        .unwrap_or_default();
    for id in ids {
        cancel_request(&id);
    }
}

pub(crate) fn handle_device_action(payload: Value) {
    let Some(id) = payload.get("requestId").and_then(Value::as_str) else {
        return;
    };
    if let Ok(pending) = pending_relays().lock() {
        if let Some(p) = pending.get(id) {
            if p.presented && p.usb.approval_connection() == Some((p.board.clone(), p.generation)) {
                let _ = p.sender.try_send(Some(payload.clone()));
            }
        }
    }
}

/// Admit a validated event but never negotiate capability until firmware is
/// proven ready. The worker shares the approval modal lock and binds the
/// entire exchange to one board connection generation.
pub(crate) fn admit(
    usb: UsbSerialManager,
    cap: dsh_auth::Capability,
    event: Value,
    connection: (String, u64),
) -> Result<(), String> {
    let mut model = QuestionSession::from_event(&event).map_err(str::to_owned)?;
    let id = model.request_id.clone();
    let lease = event
        .get("lease")
        .and_then(Value::as_str)
        .filter(|s| s.len() == 64)
        .ok_or("invalid lease")?
        .to_owned();
    let epoch = cap.epoch.clone();
    let (tx, rx) = mpsc::sync_channel(16);
    {
        let mut pending = pending_relays()
            .lock()
            .map_err(|_| "question lock unavailable")?;
        if pending.len() >= 16 || pending.contains_key(&id) {
            return Err("question capacity exceeded".into());
        }
        pending.insert(
            id.clone(),
            PendingRelay {
                sender: tx,
                epoch: epoch.clone(),
                board: connection.0.clone(),
                generation: connection.1,
                usb: usb.clone(),
                presented: false,
            },
        );
    }
    std::thread::spawn(move || {
        let cancel_body =
            json!({"requestId":id,"sessionId":model.session_id,"epoch":epoch,"lease":lease});
        let mut terminal_posted = false;
        let modal = loop {
            match crate::dsh_approval::MODAL.try_lock() {
                Ok(lock) => break Some(lock),
                Err(std::sync::TryLockError::Poisoned(_)) => break None,
                Err(std::sync::TryLockError::WouldBlock) => {}
            }
            if usb.approval_connection() != Some(connection.clone())
                || !matches!(
                    rx.recv_timeout(Duration::from_millis(100)),
                    Err(mpsc::RecvTimeoutError::Timeout)
                )
            {
                break None;
            }
        };
        if let Some(_modal) = modal {
            let admitted = pending_relays()
                .lock()
                .map(|mut p| {
                    if let Some(entry) = p.get_mut(&id) {
                        entry.presented = true;
                        true
                    } else {
                        false
                    }
                })
                .unwrap_or(false);
            let mut active = admitted
                && model
                    .screen()
                    .ok()
                    .and_then(|screen| {
                        usb.send_approval_bound(
                            &connection.0,
                            connection.1,
                            "question/screen",
                            &screen,
                        )
                        .ok()
                    })
                    .is_some();
            while active
                && usb.approval_connection() == Some(connection.clone())
                && usb
                    .question_follow_session(&connection.0, connection.1)
                    .as_deref()
                    == Some(model.session_id.as_str())
            {
                if !pending_relays()
                    .lock()
                    .map(|p| p.contains_key(&id))
                    .unwrap_or(false)
                {
                    break;
                }
                let payload = match rx.recv_timeout(Duration::from_millis(100)) {
                    Ok(Some(value)) => value,
                    Ok(None) | Err(mpsc::RecvTimeoutError::Disconnected) => break,
                    Err(mpsc::RecvTimeoutError::Timeout) => continue,
                };
                if !pending_relays()
                    .lock()
                    .map(|p| p.contains_key(&id))
                    .unwrap_or(false)
                {
                    break;
                }
                let action = payload.get("action").and_then(Value::as_str).unwrap_or("");
                let rid = payload
                    .get("requestId")
                    .and_then(Value::as_str)
                    .unwrap_or("");
                let sid = payload
                    .get("sessionId")
                    .and_then(Value::as_str)
                    .unwrap_or("");
                let revision = payload.get("revision").and_then(Value::as_u64).unwrap_or(0);
                if usb
                    .question_follow_session(&connection.0, connection.1)
                    .as_deref()
                    != Some(model.session_id.as_str())
                {
                    break;
                }
                if action == "cancel"
                    && rid == model.request_id
                    && sid == model.session_id
                    && revision == model.revision
                {
                    if pending_relays()
                        .lock()
                        .ok()
                        .and_then(|mut p| p.remove(&id))
                        .is_some()
                    {
                        terminal_posted = true;
                        if dsh_auth::post(&cap, "/question/cancel", &cancel_body).is_err() {
                            eprintln!("[dsh-question] cancellation delivery unknown; not retrying");
                        }
                    }
                    break;
                }
                match model.apply_action(rid, sid, revision, action) {
                    Ok(Some(answer)) => {
                        let mut body = cancel_body.clone();
                        body["answers"] = answer["answers"].clone();
                        if pending_relays()
                            .lock()
                            .ok()
                            .and_then(|mut p| p.remove(&id))
                            .is_some()
                        {
                            terminal_posted = true;
                            if dsh_auth::post(&cap, "/question/answer", &body).is_err() {
                                eprintln!("[dsh-question] answer delivery unknown; not retrying");
                            }
                        }
                        break;
                    }
                    Ok(None) => {
                        active = model
                            .screen()
                            .ok()
                            .and_then(|screen| {
                                usb.send_approval_bound(
                                    &connection.0,
                                    connection.1,
                                    "question/screen",
                                    &screen,
                                )
                                .ok()
                            })
                            .is_some()
                    }
                    Err(_) => {
                        if revision == model.revision {
                            let _ = usb.send_approval_bound(
                                &connection.0,
                                connection.1,
                                "question/retry",
                                &json!({"requestId":id,"revision":model.revision}),
                            );
                        } else if let Ok(screen) = model.screen() {
                            let _ = usb.send_approval_bound(
                                &connection.0,
                                connection.1,
                                "question/screen",
                                &screen,
                            );
                        }
                    }
                }
            }
            let _ = usb.send_approval_bound(
                &connection.0,
                connection.1,
                "question/cancel",
                &json!({"requestId":id}),
            );
        }
        if pending_relays()
            .lock()
            .ok()
            .and_then(|mut p| p.remove(&id))
            .is_some()
            && !terminal_posted
        {
            let _ = dsh_auth::post(&cap, "/question/cancel", &cancel_body);
        }
    });
    Ok(())
}

struct Question {
    id: String,
    header: String,
    text: String,
    detail: String,
    options: Vec<(String, String)>,
    multi: bool,
    selected: Vec<bool>,
}

fn split_pages(text: &str, max_bytes: usize) -> Result<Vec<String>, &'static str> {
    if max_bytes == 0 {
        return Err("page too small");
    }
    let mut result = Vec::new();
    let mut start = 0;
    for (index, ch) in text.char_indices() {
        if ch.len_utf8() > max_bytes {
            return Err("page too small");
        }
        if index + ch.len_utf8() - start > max_bytes {
            result.push(text[start..index].to_owned());
            start = index;
        }
        if ch == '\n' || ch == '\r' {
            result.push(text[start..index + ch.len_utf8()].to_owned());
            start = index + ch.len_utf8();
        }
    }
    if start < text.len() || result.is_empty() {
        result.push(text[start..].to_owned());
    }
    Ok(result)
}

fn is_cjk_break_after(ch: char) -> bool {
    matches!(ch, '。' | '！' | '？' | '；' | '：' | '，' | '、' | '）' | '】' | '」' | '》' | '…')
}

fn is_ascii_break_after(ch: char) -> bool {
    matches!(ch, ' ' | '\t' | ',' | ';' | ':' | '/' | '-' | '_' | ')' | ']' | '}')
}

fn find_natural_split(slice: &str, max_bytes: usize, max_chars: usize) -> usize {
    let mut hard_end = 0;
    let mut chars = 0;
    let mut last_cjk_break = None;
    let mut last_ascii_break = None;
    let min_bytes = max_bytes * 45 / 100;
    let min_chars = max_chars * 45 / 100;

    for (idx, ch) in slice.char_indices() {
        let next = idx + ch.len_utf8();
        if next > max_bytes || chars >= max_chars {
            break;
        }
        hard_end = next;
        chars += 1;
        if ch == '\n' || ch == '\r' {
            return next;
        }
        if next >= min_bytes || chars >= min_chars {
            if is_cjk_break_after(ch) {
                last_cjk_break = Some(next);
            } else if is_ascii_break_after(ch) {
                last_ascii_break = Some(next);
            }
        }
    }
    if hard_end == slice.len() {
        return hard_end;
    }
    last_cjk_break.or(last_ascii_break).unwrap_or(hard_end)
}

// The expanded 600x448 P4 dialog renders up to 5-6 lines of crisp 16px text
// across a 532px body panel (~320 UTF-8 bytes / ~120 glyphs per page), breaking
// preferentially at newlines, CJK punctuation, or ASCII word/path boundaries.
const P4_QUESTION_PAGE_MAX_BYTES: usize = 320;
const P4_QUESTION_PAGE_MAX_CHARS: usize = 120;

fn split_question_pages(text: &str) -> Result<Vec<String>, &'static str> {
    if text.is_empty() {
        return Ok(vec![String::new()]);
    }
    let mut pages = Vec::new();
    let mut rest = text;
    while !rest.is_empty() {
        let mut take = find_natural_split(rest, P4_QUESTION_PAGE_MAX_BYTES, P4_QUESTION_PAGE_MAX_CHARS);
        if take == 0 {
            return Err("page too small");
        }
        // Keep multiple short lines together on the same page as long as they fit.
        if rest[..take].ends_with('\n') && take < rest.len() {
            let mut combined = take;
            let mut line_count = 1usize;
            while combined < rest.len() && line_count < 5 {
                let rem = &rest[combined..];
                let rem_bytes = P4_QUESTION_PAGE_MAX_BYTES.saturating_sub(combined);
                let rem_chars = P4_QUESTION_PAGE_MAX_CHARS.saturating_sub(rest[..combined].chars().count());
                if rem_bytes == 0 || rem_chars == 0 {
                    break;
                }
                let next_take = find_natural_split(rem, rem_bytes, rem_chars);
                if next_take == 0 {
                    break;
                }
                combined += next_take;
                line_count += 1;
                if !rest[..combined].ends_with('\n') {
                    break;
                }
            }
            take = combined;
        }
        pages.push(rest[..take].to_owned());
        rest = &rest[take..];
    }
    Ok(pages)
}

fn truncate_utf8_bytes(text: &str, max_bytes: usize) -> String {
    let trimmed = text.trim();
    if trimmed.len() <= max_bytes {
        return trimmed.to_owned();
    }
    let mut end = 0;
    for (idx, ch) in trimmed.char_indices() {
        if idx + ch.len_utf8() > max_bytes {
            break;
        }
        end = idx + ch.len_utf8();
    }
    trimmed[..end].to_owned()
}

fn display_title_and_body(title: &str, body: &str) -> String {
    let trimmed = title.trim();
    if trimmed.is_empty() { return body.to_owned(); }
    if body.trim().is_empty() { return title.to_owned(); }
    let already_present = body.trim_start().strip_prefix(trimmed)
        .is_some_and(|rest| rest.is_empty() || rest.starts_with(['：', ':', ' ', '\n', '\r', '\t']));
    if already_present { body.to_owned() } else { format!("{title}：{body}") }
}

pub(crate) struct QuestionSession {
    request_id: String,
    session_id: String,
    questions: Vec<Question>,
    current: usize,
    page: usize,
    revision: u64,
    done: bool,
}

pub(crate) struct PresentationPage {
    pub(crate) kind: &'static str,
    pub(crate) option_index: Option<usize>,
    pub(crate) text: String,
}

fn bounded_text<'a>(
    v: Option<&'a Value>,
    limit: usize,
    required: bool,
) -> Result<&'a str, &'static str> {
    let text = match v {
        None if !required => "",
        Some(Value::String(s)) => s.as_str(),
        _ => return Err("invalid text"),
    };
    if (required && text.trim().is_empty())
        || text.len() > limit
        || text.matches('\n').count() > 256
        || text
            .chars()
            .any(|c| c.is_control() && c != '\n' && c != '\r' && c != '\t')
    {
        return Err("invalid text");
    }
    Ok(text)
}

impl QuestionSession {
    pub(crate) fn presentation_pages(&self) -> Result<Vec<PresentationPage>, &'static str> {
        if self.done {
            return Err("already answered");
        }
        let q = &self.questions[self.current];
        let mut pages = Vec::new();
        let mut add = |kind, option_index, text: &str| -> Result<(), &'static str> {
            if !text.is_empty() {
                for text in split_question_pages(text)? {
                    pages.push(PresentationPage {
                        kind,
                        option_index,
                        text,
                    });
                }
            }
            Ok(())
        };
        let question = display_title_and_body(&q.header, &q.text);
        add("question", None, &question)?;
        add("detail", None, &q.detail)?;
        for (index, (label, description)) in q.options.iter().enumerate() {
            let option = display_title_and_body(label, description);
            add("option", Some(index), &option)?;
        }
        Ok(pages)
    }

    pub(crate) fn from_event(event: &Value) -> Result<Self, &'static str> {
        let request_id = bounded_text(event.get("requestId"), 63, true)?.to_owned();
        let session_id = bounded_text(event.get("sessionId"), 256, true)?.to_owned();
        let items = event
            .get("questions")
            .and_then(Value::as_array)
            .filter(|q| (1..=3).contains(&q.len()))
            .ok_or("invalid question count")?;
        let mut seen = HashSet::new();
        let mut questions = Vec::with_capacity(items.len());
        for item in items {
            let id = bounded_text(item.get("id"), 128, true)?.to_owned();
            if !seen.insert(id.clone()) {
                return Err("duplicate id");
            }
            let text = bounded_text(item.get("question"), 1024, true)?.to_owned();
            let detail = bounded_text(item.get("detail"), 2048, false)?.to_owned();
            let header = bounded_text(item.get("header"), 128, false)?.to_owned();
            let multi = match item.get("multiSelect") {
                None => false,
                Some(Value::Bool(v)) => *v,
                _ => return Err("invalid multi"),
            };
            let choices = item
                .get("options")
                .and_then(Value::as_array)
                .filter(|x| (1..=6).contains(&x.len()))
                .ok_or("invalid options")?;
            let mut labels = HashSet::new();
            let mut options = Vec::with_capacity(choices.len());
            for choice in choices {
                let label = bounded_text(choice.get("label"), 192, true)?.to_owned();
                if !labels.insert(label.clone()) {
                    return Err("duplicate option");
                }
                let desc = bounded_text(choice.get("description"), 512, false)?.to_owned();
                options.push((label, desc));
            }
            let selected = vec![false; options.len()];
            questions.push(Question {
                id,
                header,
                text,
                detail,
                options,
                multi,
                selected,
            });
        }
        let mut session = Self {
            request_id,
            session_id,
            questions,
            current: 0,
            page: 0,
            revision: 1,
            done: false,
        };
        for index in 0..session.questions.len() {
            session.current = index;
            if session.presentation_pages()?.len() > 512 {
                return Err("too many pages");
            }
        }
        session.current = 0;
        Ok(session)
    }

    pub(crate) fn screen(&self) -> Result<Value, &'static str> {
        let pages = self.presentation_pages()?;
        let p = pages.get(self.page).ok_or("invalid page")?;
        let q = &self.questions[self.current];
        let title_src = if !q.header.trim().is_empty() {
            q.header.as_str()
        } else {
            q.text.as_str()
        };
        let title = truncate_utf8_bytes(title_src, 96);
        let options: Vec<Value> = q
            .options
            .iter()
            .enumerate()
            .map(|(idx, (label, _))| {
                json!({
                    "label": truncate_utf8_bytes(label, 64),
                    "selected": q.selected[idx],
                })
            })
            .collect();
        Ok(json!({
            "requestId": self.request_id,
            "sessionId": self.session_id,
            "questionIndex": self.current,
            "questionCount": self.questions.len(),
            "pageIndex": self.page,
            "pageCount": pages.len(),
            "revision": self.revision,
            "kind": p.kind,
            "title": title,
            "text": p.text,
            "optionIndex": p.option_index,
            "optionCount": q.options.len(),
            "multiSelect": q.multi,
            "selected": p.option_index.map(|i| q.selected[i]).unwrap_or(false),
            "options": options,
        }))
    }

    pub(crate) fn jump_to_option(&mut self, index: usize) -> Result<(), &'static str> {
        let pages = self.presentation_pages()?;
        let target_page = pages
            .iter()
            .position(|p| p.option_index == Some(index))
            .ok_or("invalid option")?;
        self.page = target_page;
        if self.questions[self.current].multi {
            self.select(index)?;
        }
        Ok(())
    }

    pub(crate) fn next_page(&mut self) -> Result<(), &'static str> {
        let count = self.presentation_pages()?.len();
        if self.page + 1 >= count {
            return Err("last page");
        }
        self.page += 1;
        Ok(())
    }

    pub(crate) fn previous_page(&mut self) -> Result<(), &'static str> {
        if self.done || (self.page == 0 && self.current == 0) {
            return Err("first page");
        }
        if self.page > 0 { self.page -= 1; }
        else { self.current -= 1; self.page = self.presentation_pages()?.len() - 1; }
        Ok(())
    }

    pub(crate) fn select_visible(&mut self) -> Result<(), &'static str> {
        let pages = self.presentation_pages()?;
        let index = pages
            .get(self.page)
            .and_then(|p| p.option_index)
            .ok_or("not an option")?;
        self.select(index)
    }

    /// A device action must acknowledge the exact rendered revision. This
    /// rejects repeats and delayed clicks without guessing their intent.
    pub(crate) fn apply_action(
        &mut self,
        request_id: &str,
        session_id: &str,
        revision: u64,
        action: &str,
    ) -> Result<Option<Value>, &'static str> {
        if self.done
            || request_id != self.request_id
            || session_id != self.session_id
            || revision != self.revision
        {
            return Err("stale question action");
        }
        let next_revision = self.revision.checked_add(1).ok_or("revision exhausted")?;
        let result = match action {
            "next" => {
                self.next_page()?;
                None
            }
            "previous" => {
                self.previous_page()?;
                None
            }
            "select" => {
                self.select_visible()?;
                None
            }
            "confirm" => {
                if !self.questions[self.current].multi {
                    self.select_visible()?;
                }
                self.confirm()?
            },
            pick if pick.starts_with("pick:") => {
                let idx = pick[5..].parse::<usize>().map_err(|_| "invalid option")?;
                self.jump_to_option(idx)?;
                None
            }
            _ => return Err("unknown question action"),
        };
        self.revision = next_revision;
        Ok(result)
    }

    pub(crate) fn select(&mut self, index: usize) -> Result<(), &'static str> {
        if self.done {
            return Err("already answered");
        }
        let q = &mut self.questions[self.current];
        if index >= q.options.len() {
            return Err("invalid option");
        }
        if q.multi {
            q.selected[index] = !q.selected[index];
        } else {
            q.selected.fill(false);
            q.selected[index] = true;
        }
        Ok(())
    }

    pub(crate) fn confirm(&mut self) -> Result<Option<Value>, &'static str> {
        if self.done {
            return Err("already answered");
        }
        if !self.questions[self.current]
            .selected
            .iter()
            .any(|selected| *selected)
        {
            return Err("select an option");
        }
        if self.current + 1 < self.questions.len() {
            self.current += 1;
            self.page = 0;
            return Ok(None);
        }
        self.done = true;
        let answers: Vec<_> = self.questions.iter().map(|q| json!({"id":q.id,"selected":q.options.iter().zip(&q.selected).filter_map(|((label,_), selected)| selected.then_some(label)).collect::<Vec<_>>()})).collect();
        Ok(Some(json!({"answers":answers})))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn sample() -> Value {
        json!({"requestId":"question-1","sessionId":"session-1","questions":[
            {"id":"a","question":"选择方案","options":[{"label":"方案甲"},{"label":"方案乙"}],"multiSelect":false},
            {"id":"b","question":"选择功能","options":[{"label":"功能甲"},{"label":"功能乙"}],"multiSelect":true}
        ]})
    }

    #[test]
    fn title_and_question_share_one_page_when_they_fit() {
        let mut input = sample();
        input["questions"][0]["header"] = json!("设备测试");
        input["questions"][0]["question"] = json!("请选择方案");
        let q = QuestionSession::from_event(&input).unwrap();
        let pages = q.presentation_pages().unwrap();
        assert_eq!(pages[0].kind, "question");
        assert_eq!(pages[0].text, "设备测试：请选择方案");
        assert_eq!(pages[1].kind, "option");
    }

    #[test]
    fn option_and_its_description_share_a_page_when_they_fit() {
        let mut input = sample();
        input["questions"][0]["options"][0]["description"] = json!("说明甲");
        let q = QuestionSession::from_event(&input).unwrap();
        let pages = q.presentation_pages().unwrap();
        let first: Vec<_> = pages.iter().filter(|p| p.option_index == Some(0)).collect();
        assert_eq!(first.len(), 1);
        assert_eq!(first[0].text, "方案甲：说明甲");
    }

    #[test]
    fn long_option_description_remains_complete_and_stays_bound_to_its_option() {
        let mut input = sample();
        let description = "完整说明".repeat(30);
        input["questions"][0]["options"][0]["description"] = json!(description);
        let q = QuestionSession::from_event(&input).unwrap();
        let pages = q.presentation_pages().unwrap();
        let first: Vec<_> = pages.iter().filter(|p| p.option_index == Some(0)).collect();
        assert!(first.len() > 1);
        assert_eq!(first.iter().map(|p| p.text.as_str()).collect::<String>(), format!("方案甲：{description}"));
        assert!(first.iter().all(|p| p.kind == "option" && p.text.len() <= P4_QUESTION_PAGE_MAX_BYTES && p.text.chars().count() <= P4_QUESTION_PAGE_MAX_CHARS));
    }

    #[test]
    fn repeated_title_is_not_rendered_twice_and_long_content_is_complete() {
        let mut input = sample();
        input["questions"][0]["header"] = json!("设备测试");
        let text = format!("设备测试：{}", "请仔细阅读并选择".repeat(20));
        input["questions"][0]["question"] = json!(text);
        let q = QuestionSession::from_event(&input).unwrap();
        let pages = q.presentation_pages().unwrap();
        assert!(!pages.iter().any(|p| p.kind == "header"));
        let rendered = pages.into_iter().filter(|p| p.kind == "question").map(|p| p.text).collect::<String>();
        assert_eq!(rendered, text);
    }

    #[test]
    fn single_choice_confirm_submits_the_visible_option_without_select() {
        let mut input = sample(); input["questions"].as_array_mut().unwrap().truncate(1);
        let mut q = QuestionSession::from_event(&input).unwrap();
        let initial = q.screen().unwrap();
        assert!(q.apply_action("question-1", "session-1", initial["revision"].as_u64().unwrap(), "confirm").is_err());
        q.next_page().unwrap(); q.next_page().unwrap();
        let page = q.screen().unwrap();
        assert_eq!(page["text"], "方案乙");
        let answer = q.apply_action("question-1", "session-1", page["revision"].as_u64().unwrap(), "confirm").unwrap().unwrap();
        assert_eq!(answer["answers"][0]["selected"], json!(["方案乙"]));
    }

    #[test]
    fn question_pages_use_available_screen_space_without_losing_utf8() {
        let mut input = sample();
        let long_text = "中文选项内容".repeat(8);
        input["questions"][0]["question"] = json!(long_text);
        let q = QuestionSession::from_event(&input).unwrap();
        let pages: Vec<_> = q.presentation_pages().unwrap().into_iter().filter(|p| p.kind == "question").collect();
        assert!(pages.len() <= 2);
        assert_eq!(pages.iter().map(|p| p.text.as_str()).collect::<String>(), long_text);
        assert!(pages.iter().all(|p| p.text.len() <= P4_QUESTION_PAGE_MAX_BYTES && p.text.chars().count() <= P4_QUESTION_PAGE_MAX_CHARS));
    }

    #[test]
    fn multi_choice_keeps_explicit_selections_before_submit() {
        let mut input = sample(); input["questions"].as_array_mut().unwrap().remove(0);
        let mut q = QuestionSession::from_event(&input).unwrap();
        q.next_page().unwrap();
        let revision = q.screen().unwrap()["revision"].as_u64().unwrap();
        assert!(q.apply_action("question-1", "session-1", revision, "confirm").is_err());
        q.apply_action("question-1", "session-1", revision, "select").unwrap();
        let revision = q.screen().unwrap()["revision"].as_u64().unwrap();
        q.apply_action("question-1", "session-1", revision, "next").unwrap();
        let revision = q.screen().unwrap()["revision"].as_u64().unwrap();
        q.apply_action("question-1", "session-1", revision, "select").unwrap();
        let revision = q.screen().unwrap()["revision"].as_u64().unwrap();
        let result = q.apply_action("question-1", "session-1", revision, "confirm").unwrap().unwrap();
        assert_eq!(result["answers"][0]["selected"], json!(["功能甲", "功能乙"]));
    }

    #[test]
    fn selections_are_explicit_and_results_preserve_original_ids_and_labels() {
        let mut q = QuestionSession::from_event(&sample()).unwrap();
        assert!(q.confirm().is_err());
        q.select(1).unwrap();
        assert!(q.confirm().unwrap().is_none());
        q.select(0).unwrap();
        q.select(1).unwrap();
        assert_eq!(
            q.confirm().unwrap().unwrap(),
            json!({"answers":[
                {"id":"a","selected":["方案乙"]}, {"id":"b","selected":["功能甲","功能乙"]}
            ]})
        );
        assert!(q.confirm().is_err());
    }

    #[test]
    fn out_of_range_and_duplicate_ids_are_rejected() {
        let mut q = QuestionSession::from_event(&sample()).unwrap();
        assert!(q.select(2).is_err());
        let mut invalid = sample();
        invalid["questions"][1]["id"] = json!("a");
        assert!(QuestionSession::from_event(&invalid).is_err());
        let mut excessive = sample();
        excessive["questions"][0]["detail"] = json!("\n".repeat(512));
        assert!(QuestionSession::from_event(&excessive).is_err());
    }

    #[test]
    fn text_pages_are_utf8_safe_and_do_not_drop_characters() {
        let input = format!("{}🙂末尾", "问题".repeat(160));
        let pages = split_pages(&input, 64).unwrap();
        assert!(pages.len() > 1);
        assert!(pages.iter().all(|p| p.len() <= 64));
        assert_eq!(pages.concat(), input);
        assert!(split_pages("🙂", 2).is_err());
        let multiline = "第一行\n第二行\n第三行";
        let lines = split_pages(multiline, 64).unwrap();
        assert_eq!(lines.concat(), multiline);
        assert!(lines.iter().all(|page| page.matches('\n').count() <= 1
            && (!page.contains('\n') || page.ends_with('\n'))));
        assert_eq!(split_pages("甲\r乙", 64).unwrap(), vec!["甲\r", "乙"]);
    }

    #[test]
    fn presentation_retains_header_question_detail_and_option_descriptions() {
        let mut input = sample();
        input["questions"][0]["header"] = json!("请确认");
        input["questions"][0]["detail"] = json!("详细内容");
        input["questions"][0]["options"][0]["description"] = json!("选项说明");
        let q = QuestionSession::from_event(&input).unwrap();
        let pages = q.presentation_pages().unwrap();
        let body = pages
            .iter()
            .map(|page| page.text.as_str())
            .collect::<String>();
        for part in [
            "请确认",
            "选择方案",
            "详细内容",
            "方案甲",
            "选项说明",
            "方案乙",
        ] {
            assert!(body.contains(part));
        }
        assert!(pages.iter().all(|page| page.text.len() <= P4_QUESTION_PAGE_MAX_BYTES && page.text.chars().count() <= P4_QUESTION_PAGE_MAX_CHARS));
        let screen = q.screen().unwrap();
        assert_eq!(screen["title"], "请确认");
        assert_eq!(screen["options"].as_array().unwrap().len(), 2);
        assert_eq!(screen["options"][0]["label"], "方案甲");
        assert_eq!(screen["options"][1]["label"], "方案乙");
    }

    #[test]
    fn navigation_selects_only_explicit_option_page_and_keeps_full_text() {
        let mut q = QuestionSession::from_event(&sample()).unwrap();
        let view = q.screen().unwrap();
        assert_eq!(view["kind"], "question");
        assert!(q.select_visible().is_err());
        q.next_page().unwrap();
        assert_eq!(q.screen().unwrap()["kind"], "option");
        q.next_page().unwrap();
        assert_eq!(q.screen().unwrap()["text"], "方案乙");
        q.select_visible().unwrap();
        assert_eq!(q.screen().unwrap()["selected"], true);
        assert!(q.confirm().unwrap().is_none());
        assert_eq!(q.screen().unwrap()["questionIndex"], 1);
    }

    #[test]
    fn stale_or_other_session_actions_cannot_change_the_visible_question() {
        let mut q = QuestionSession::from_event(&sample()).unwrap();
        let view = q.screen().unwrap();
        let rev = view["revision"].as_u64().unwrap();
        assert!(q
            .apply_action("question-1", "other-session", rev, "next")
            .is_err());
        q.apply_action("question-1", "session-1", rev, "next")
            .unwrap();
        assert!(q
            .apply_action("question-1", "session-1", rev, "next")
            .is_err());
        assert_eq!(q.screen().unwrap()["text"], "方案甲");
    }

    #[test]
    fn previous_question_remains_editable_before_final_submission() {
        let mut q = QuestionSession::from_event(&sample()).unwrap();
        q.select(0).unwrap();
        assert!(q.confirm().unwrap().is_none());
        q.previous_page().unwrap();
        assert_eq!(q.current, 0);
        assert!(q.questions[0].selected[0]);
        q.select(1).unwrap();
        assert!(q.confirm().unwrap().is_none());
        q.select(0).unwrap();
        assert_eq!(q.confirm().unwrap().unwrap()["answers"][0]["selected"][0], "方案乙");
    }

    #[test]
    fn direct_option_pick_and_natural_boundary_wrapping_work_cleanly() {
        let mut input = sample();
        input["questions"][0]["question"] = json!(format!(
            "第一段说明非常详细，需要在中文标点处自然断句。{}",
            "继续补充说明内容，确保不在单词中间截断。".repeat(5)
        ));
        let mut q = QuestionSession::from_event(&input).unwrap();
        let pages = q.presentation_pages().unwrap();
        let q_pages: Vec<_> = pages.iter().filter(|p| p.kind == "question").collect();
        assert!(q_pages.len() >= 2);
        assert!(q_pages[0].text.ends_with('。') || q_pages[0].text.ends_with('，'));

        let rev = q.screen().unwrap()["revision"].as_u64().unwrap();
        q.apply_action("question-1", "session-1", rev, "pick:1").unwrap();
        let picked = q.screen().unwrap();
        assert_eq!(picked["optionIndex"], 1);
        assert_eq!(picked["text"], "方案乙");
        let rev2 = picked["revision"].as_u64().unwrap();
        q.apply_action("question-1", "session-1", rev2, "confirm").unwrap();
        assert_eq!(q.current, 1);
    }
}
