"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { pendingQuestionFromRows } = require("./workbuddy-pending-question");
const call = { type: "function_call", name: "AskUserQuestion", sessionId: "session-a", callId: "call-a", arguments: { questions: [{ question: "选哪个？", header: "选择", options: [{ label: "甲" }, { label: "乙" }] }] } };
test("extracts the exact pending WorkBuddy question", () => {
  const q = pendingQuestionFromRows([call], "session-a");
  assert.equal(q.callId, "call-a");
  assert.deepEqual(q.questions[0].options.map(x => x.label), ["甲", "乙"]);
});
test("never presents a completed, different-session or superseded call", () => {
  assert.equal(pendingQuestionFromRows([call, { type: "function_call_result", callId: "call-a" }], "session-a"), null);
  assert.equal(pendingQuestionFromRows([call], "session-b"), null);
  assert.equal(pendingQuestionFromRows([call, { type: "function_call", name: "Bash", sessionId: "session-a", callId: "new" }], "session-a"), null);
});
test("unsupported or malformed questions stay in WorkBuddy", () => {
  assert.equal(pendingQuestionFromRows([{ ...call, arguments: { questions: [{ question: "write", options: [] }] } }], "session-a"), null);
  assert.equal(pendingQuestionFromRows([{ ...call, arguments: "{bad" }], "session-a"), null);
});
