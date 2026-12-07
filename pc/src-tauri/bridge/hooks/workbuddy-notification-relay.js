"use strict";
const { pendingQuestionFromRows } = require("./workbuddy-pending-question");
const { questionHookResponse } = require("./workbuddy-question");

// A device choice is submitted only while the exact WorkBuddy call is pending.
async function relayQuestion({ sessionId, rows, now, ask, stillPending, resolve }) {
  const q = pendingQuestionFromRows(rows, sessionId);
  if (!q) return "not-pending";
  const call = rows.findLast(row => row?.type === "function_call" && row.callId === q.callId && row.sessionId === sessionId);
  if (!Number.isSafeInteger(call?.timestamp) || now < call.timestamp || now - call.timestamp > 30000) return "stale";
  const result = await ask(q);
  const answers = questionHookResponse(q, result)?.hookSpecificOutput?.updatedInput?.answers;
  if (!answers || !await stillPending(q)) return "cancelled";
  const outcome = await resolve({ sessionId: q.sessionId, callId: q.callId, answers });
  return outcome?.resolved === true ? "resolved" : "not-resolved";
}
module.exports = { relayQuestion };
