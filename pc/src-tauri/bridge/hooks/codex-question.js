"use strict";

function sanitizeLine(value, maxBytes) {
  if (typeof value !== "string") return "";
  const compact = value.replace(/[\x00-\x1f\x7f]+/g, " ").replace(/\s+/g, " ").trim();
  if (!compact) return "";
  let out = compact;
  while (Buffer.byteLength(out, "utf8") > maxBytes) {
    out = out.slice(0, -1).trimEnd();
  }
  return out;
}

function cleanIdent(value, maxBytes = 128) {
  return typeof value === "string" && value.length > 0 && value.trim() === value &&
    Buffer.byteLength(value, "utf8") <= maxBytes && !/[\x00-\x1f\x7f]/.test(value);
}

const CODEX_QUESTION_TOOLS = new Set(["request_user_input", "request_user_input_async"]);

function parseCodexQuestion(payload) {
  if (!payload || payload.hook_event_name !== "PreToolUse" || !CODEX_QUESTION_TOOLS.has(payload.tool_name)) {
    return null;
  }
  const sessionId = payload.session_id;
  const callId = payload.tool_use_id || payload.call_id || payload.turn_id;
  if (!cleanIdent(sessionId, 128) || !cleanIdent(callId, 128)) return null;
  const rawQuestions = payload.tool_input?.questions;
  if (!Array.isArray(rawQuestions) || rawQuestions.length < 1 || rawQuestions.length > 3) return null;

  const seenQuestions = new Set();
  const questions = [];
  const originalIds = [];
  for (const [index, item] of rawQuestions.entries()) {
    if (!item || typeof item !== "object" || Array.isArray(item)) return null;
    const questionText = sanitizeLine(item.question, 1024);
    if (!questionText || seenQuestions.has(questionText)) return null;
    seenQuestions.add(questionText);
    const header = sanitizeLine(item.header ?? "", 128);
    const multiSelect = item.multiSelect === true || item.is_multi_select === true;
    if (!Array.isArray(item.options) || item.options.length < 2 || item.options.length > 6) return null;

    const seenLabels = new Set();
    const options = [];
    for (const opt of item.options) {
      if (!opt || typeof opt !== "object" || Array.isArray(opt)) return null;
      const label = sanitizeLine(opt.label, 192);
      if (!label || seenLabels.has(label)) return null;
      seenLabels.add(label);
      const description = sanitizeLine(opt.description ?? "", 512);
      options.push({ label, description });
    }
    questions.push({ id: `q${index}`, question: questionText, header, options, multiSelect });
    originalIds.push(typeof item.id === "string" && item.id.trim() ? item.id.trim() : `q${index}`);
  }
  return { sessionId, callId, questions, originalIds };
}

function codexQuestionHookResponse(request, result) {
  if (!request || !Array.isArray(result?.answers) || result.answers.length !== request.questions.length) {
    return {};
  }
  const summaryLines = [];
  for (const [index, q] of request.questions.entries()) {
    const matches = result.answers.filter(a => a?.id === q.id);
    if (matches.length !== 1 || !Array.isArray(matches[0].selected)) return {};
    const selected = matches[0].selected;
    if (!selected.length || (!q.multiSelect && selected.length !== 1) ||
        new Set(selected).size !== selected.length ||
        selected.some(s => typeof s !== "string" || !q.options.some(o => o.label === s))) {
      return {};
    }
    const key = request.originalIds?.[index] || q.id;
    summaryLines.push(`- [${key}] ${q.question} => ${selected.join(" / ")}`);
  }
  const reason =
    "用户已在 HachimiDock 设备端完成选择，请直接采用以下答案继续执行，不要再次调用 request_user_input 重复提问：\n" +
    summaryLines.join("\n");
  return {
    hookSpecificOutput: {
      hookEventName: "PreToolUse",
      permissionDecision: "deny",
      permissionDecisionReason: reason,
    },
  };
}

module.exports = { parseCodexQuestion, codexQuestionHookResponse };
