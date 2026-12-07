"use strict";

function clean(value, limit, required = false) {
  return typeof value === "string" && (!required || value.length > 0) &&
    value.trim() === value && Buffer.byteLength(value, "utf8") <= limit &&
    !/[\x00-\x1f\x7f]/.test(value);
}
function onlyKeys(value, keys) {
  return value && typeof value === "object" && !Array.isArray(value) && Object.keys(value).every(k => keys.includes(k));
}
function parseQuestion(payload) {
  const callId = payload?.tool_use_id || payload?.call_id;
  if (!payload || payload.hook_event_name !== "PreToolUse" || payload.tool_name !== "AskUserQuestion" ||
      !clean(payload.session_id, 128, true) || !clean(callId, 128, true) ||
      (payload.call_id && payload.tool_use_id && payload.call_id !== payload.tool_use_id) ||
      !onlyKeys(payload.tool_input, ["questions"]) || !Array.isArray(payload.tool_input.questions) ||
      payload.tool_input.questions.length < 1 || payload.tool_input.questions.length > 3) return null;
  const seen = new Set();
  const questions = [];
  for (const [i, q] of payload.tool_input.questions.entries()) {
    if (!onlyKeys(q, ["question", "header", "options", "multiSelect"]) || !clean(q.question, 1024, true) ||
        seen.has(q.question) || !clean(q.header ?? "", 128) ||
        (q.multiSelect !== undefined && typeof q.multiSelect !== "boolean") ||
        !Array.isArray(q.options) || q.options.length < 2 || q.options.length > 6) return null;
    seen.add(q.question);
    const labels = new Set();
    const options = [];
    for (const option of q.options) {
      if (!onlyKeys(option, ["label", "description"]) || !clean(option.label, 192, true) ||
          !clean(option.description ?? "", 512) || labels.has(option.label)) return null;
      labels.add(option.label);
      options.push({ label: option.label, description: option.description ?? "" });
    }
    questions.push({ id: `q${i}`, question: q.question, header: q.header ?? "", options, multiSelect: q.multiSelect === true });
  }
  return { sessionId: payload.session_id, callId, questions };
}
function questionHookResponse(request, result) {
  if (!request || !Array.isArray(result?.answers) || result.answers.length !== request.questions.length) return {};
  const answers = Object.create(null);
  for (const q of request.questions) {
    const matches = result.answers.filter(a => a?.id === q.id);
    if (matches.length !== 1 || !Array.isArray(matches[0].selected)) return {};
    const selected = matches[0].selected;
    if (!selected.length || (!q.multiSelect && selected.length !== 1) || new Set(selected).size !== selected.length ||
        selected.some(s => typeof s !== "string" || !q.options.some(o => o.label === s))) return {};
    answers[q.question] = selected.join(", ");
  }
  return { hookSpecificOutput: { hookEventName: "PreToolUse", updatedInput: { answers: { ...answers } } } };
}
module.exports = { parseQuestion, questionHookResponse };
