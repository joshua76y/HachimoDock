"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { run } = require("./workbuddy-live-question-worker");
const { launchQuestionRelay } = require("./workbuddy-pet-manager-hook");
const row = { type: "function_call", name: "AskUserQuestion", sessionId: "s", callId: "c", timestamp: 1000,
  arguments: { questions: [{ question: "选哪个？", options: [{ label: "甲" }, { label: "乙" }] }] } };
test("uses only the notification's session and sends the selected option to its ACP call", async () => {
  let sent;
  const deps = { now: () => 2000, readRows: async () => [row], findPort: async () => 1234,
    ask: async () => ({ answers: [{ id: "q0", selected: ["乙"] }] }),
    resolve: async input => { sent = input; return { resolved: true, queued: false }; } };
  assert.equal(await run({ hook_event_name: "Notification", notification_type: "permission_prompt", message: "needs your permission to use AskUserQuestion", session_id: "s", transcript_path: "/tmp/session" }, { password: "pw", pid: 42 }, deps), "resolved");
  assert.equal(sent.port, 1234);
  assert.equal(sent.sessionId, "s");
  assert.equal(sent.callId, "c");
  assert.deepEqual(sent.answers, { "选哪个？": "乙" });
});
test("only the real question notification launches a bounded detached relay", () => {
  let spawned, input;
  const launch = (file, args, options) => { spawned = { file, args, options }; return { stdin: { end: data => { input = JSON.parse(data); } }, unref() {} }; };
  const payload = { hook_event_name: "Notification", message: "needs your permission to use AskUserQuestion", session_id: "s", transcript_path: "/tmp/session" };
  assert.equal(launchQuestionRelay(payload, { password: "secret", ownerPid: 42, spawn: launch, executable: "/node" }), true);
  assert.equal(spawned.options.detached, true);
  assert.equal(spawned.options.env.HACHIMI_WB_OWNER_PID, "42");
  assert.equal(input.session_id, "s");
  assert.equal(launchQuestionRelay({ ...payload, message: "other" }, { password: "secret", ownerPid: 42, spawn: launch }), false);
});
test("ignores unrelated notifications and lacks no credential fallback", async () => {
  let calls = 0; const deps = { now: () => 2000, readRows: async () => { calls++; return [row]; } };
  assert.equal(await run({ hook_event_name: "Notification", message: "other", session_id: "s", transcript_path: "/tmp/session" }, { password: "pw", pid: 42 }, deps), "ignored");
  assert.equal(await run({ hook_event_name: "Notification", message: "needs your permission to use AskUserQuestion", session_id: "s", transcript_path: "/tmp/session" }, { pid: 42 }, deps), "ignored");
  assert.equal(calls, 0);
});
test("a question answered in WorkBuddy cancels the device prompt", async () => {
  let reads = 0, resolved = false;
  const deps = { now: () => 2000, pollMs: 5, readRows: async () => ++reads === 1 ? [row] : [row, { type: "function_call_result", callId: "c" }],
    findPort: async () => 1234,
    ask: async (_, signal) => new Promise(resolve => signal.addEventListener("abort", () => resolve(null), { once: true })),
    resolve: async () => { resolved = true; } };
  const result = await run({ hook_event_name: "Notification", message: "needs your permission to use AskUserQuestion", session_id: "s", transcript_path: "/tmp/session" }, { password: "pw", pid: 42 }, deps);
  assert.equal(result, "cancelled");
  assert.equal(resolved, false);
});
