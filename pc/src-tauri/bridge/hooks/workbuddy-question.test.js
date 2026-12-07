"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { parseQuestion, questionHookResponse } = require("./workbuddy-question");
const sample = { hook_event_name: "PreToolUse", tool_name: "AskUserQuestion", session_id: "session-a", tool_use_id: "call-a", tool_input: { questions: [
  { question: "选择方案？", header: "方案", options: [{ label: "甲", description: "第一种" }, { label: "乙", description: "第二种" }], multiSelect: false },
  { question: "选择功能？", options: [{ label: "一", description: "" }, { label: "二", description: "" }], multiSelect: true },
] } };
test("maps all questions and descriptions without changing their identities", () => {
  const parsed = parseQuestion(sample);
  assert.equal(parsed.sessionId, "session-a");
  assert.equal(parsed.callId, "call-a");
  assert.equal(parsed.questions[0].options[1].description, "第二种");
  assert.equal(parsed.questions[1].multiSelect, true);
  assert.deepEqual(questionHookResponse(parsed, { answers: [{ id: "q0", selected: ["乙"] }, { id: "q1", selected: ["一", "二"] }] }),
    { hookSpecificOutput: { hookEventName: "PreToolUse", updatedInput: { answers: { "选择方案？": "乙", "选择功能？": "一, 二" } } } });
});
test("unsafe or incomplete questions fall back to the native UI", () => {
  assert.equal(parseQuestion({ ...sample, tool_use_id: undefined }), null);
  assert.equal(parseQuestion({ ...sample, tool_input: { ...sample.tool_input, answers: { existing: "x" } } }), null);
  assert.equal(parseQuestion({ ...sample, tool_input: { questions: [sample.tool_input.questions[0], sample.tool_input.questions[0]] } }), null);
  assert.equal(parseQuestion({ ...sample, tool_input: { questions: [{ ...sample.tool_input.questions[0], extra: "not shown" }] } }), null);
  const parsed = parseQuestion(sample);
  assert.deepEqual(questionHookResponse(parsed, { answers: [{ id: "q0", selected: ["not offered"] }] }), {});
  assert.deepEqual(questionHookResponse(parsed, { answers: [{ id: "q0", selected: ["甲", "乙"] }, { id: "q1", selected: ["一"] }] }), {});
  assert.deepEqual(questionHookResponse(parsed, null), {});
});
