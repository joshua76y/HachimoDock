"use strict";

const test = require("node:test");
const assert = require("node:assert/strict");
const { SessionMetricsTracker } = require("../packages/clawd-backend-service/src/status-metrics");
const { publishClawdState } = require("../packages/clawd-backend-service/src/headless-mqtt");

test("a closed WorkBuddy session cannot be revived by late events and a new start reopens it", () => {
  const tracker = new SessionMetricsTracker();
  const published = [];
  const config = { metricsTracker: tracker, publisher: { publishSource: value => published.push(value) } };
  const emit = (event, state, session = "a") => publishClawdState(config, {
    agent_id: "workbuddy", session_id: session, event, state,
    display_content: "先前的内容",
  });
  emit("UserPromptSubmit", "working");
  emit("UserPromptSubmit", "working", "b");
  emit("Stop", "done");
  emit("SessionEnd", "sleeping");
  const closedCount = published.length;
  emit("PostToolUse", "working");
  assert.equal(published.length, closedCount);
  const statuses = Object.fromEntries(tracker.sessionStatuses("workbuddy").map(item => [item.id, item]));
  assert.equal(statuses.a.sessionClosed, true);
  assert.equal(statuses.a.state, "idle");
  assert.equal(statuses.a.displayContent, undefined);
  assert.equal(statuses.b.state, "working");
  assert.equal(tracker.sessionEvents("workbuddy", { cursor: 0 }).events.at(-1).session.sessionClosed, true);
  emit("SessionStart", "idle");
  emit("UserPromptSubmit", "working");
  assert.equal(tracker.sessionStatuses("workbuddy").find(item => item.id === "a").sessionClosed, false);
  assert.equal(published.at(-1).state, "working");
});
