"use strict";
const { parseQuestion } = require("./workbuddy-question");

// WorkBuddy's desktop asks for input before PreToolUse. Inspect only the
// already-selected session's latest tool call, and never revive a completed
// or superseded request. This does not itself display or answer anything.
function pendingQuestionFromRows(rows, sessionId) {
  if (!Array.isArray(rows) || typeof sessionId !== "string" || !sessionId) return null;
  const calls = rows.filter(row => row && row.type === "function_call" && row.sessionId === sessionId);
  const call = calls.at(-1);
  if (!call || call.name !== "AskUserQuestion" || typeof call.callId !== "string" ||
      rows.some(row => row && row.type === "function_call_result" && row.callId === call.callId)) return null;
  let input = call.arguments;
  if (typeof input === "string") { try { input = JSON.parse(input); } catch { return null; } }
  return parseQuestion({ hook_event_name: "PreToolUse", tool_name: "AskUserQuestion", session_id: sessionId,
    tool_use_id: call.callId, tool_input: input });
}
module.exports = { pendingQuestionFromRows };
