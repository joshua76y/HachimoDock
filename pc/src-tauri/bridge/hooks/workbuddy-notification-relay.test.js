"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { relayQuestion } = require("./workbuddy-notification-relay");
const call = { type: "function_call", name: "AskUserQuestion", sessionId: "s", callId: "c", timestamp: 1000,
  arguments: { questions: [{ question: "选哪个？", options: [{ label: "甲" }, { label: "乙" }] }] } };
test("forwards only the device-selected answer to the exact pending call", async () => {
  let response;
  const out = await relayQuestion({ sessionId: "s", rows: [call], now: 2000,
    ask: async () => ({ answers: [{ id: "q0", selected: ["乙"] }] }),
    stillPending: async () => true,
    resolve: async x => { response = x; return { resolved: true, queued: false }; } });
  assert.equal(out, "resolved");
  assert.deepEqual(response, { sessionId: "s", callId: "c", answers: { "选哪个？": "乙" } });
});
test("cancellation, a stale call or a native answer never submits", async () => {
  for (const input of [
    { rows: [call], now: 2000, ask: async () => null, stillPending: async () => true },
    { rows: [call], now: 90000, ask: async () => { throw Error("stale question displayed"); }, stillPending: async () => true },
    { rows: [call], now: 2000, ask: async () => ({ answers: [{ id: "q0", selected: ["甲"] }] }), stillPending: async () => false },
  ]) {
    let calls = 0;
    await relayQuestion({ sessionId: "s", ...input, resolve: async () => { calls++; } });
    assert.equal(calls, 0);
  }
});
