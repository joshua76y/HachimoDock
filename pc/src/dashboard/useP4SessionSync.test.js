/**
 * [Input] P4 Session-selection and presentation helpers.
 * [Output] Behavioral coverage for encoder cycling, unique targeting, and bounded card copy.
 * [Pos] Test node for dashboard-to-device Session synchronization.
 * [Sync] If this file changes, update `pc/src/dashboard/.folder.md`.
 */

import test from "node:test";
import assert from "node:assert/strict";
import {
  P4_SESSION_LEASE_REFRESH_MS,
  cycleVoiceSessionId,
  createMissingSessionNoticeGate,
  formatDeviceSessionContent,
  formatDeviceSessionTitle,
  isDeviceSessionTargetUnique,
  p4SessionSwitchTarget,
  p4SessionBindingTarget,
  sessionsForP4AgentSwitch,
} from "./useP4SessionSync.js";

test("empty-session notices suppress a continuous input burst until five quiet seconds", () => {
  const gate = createMissingSessionNoticeGate();
  assert.equal(gate.allow("board/agent", 0), true);
  for (let now = 140; now <= 60_060; now += 140) {
    assert.equal(gate.allow("board/agent", now), false);
  }
  assert.equal(gate.allow("board/agent", 65_059), false);
  assert.equal(gate.allow("board/agent", 70_059), true);
});

test("empty-session notice gate resets after navigation and separates device/Agent contexts", () => {
  const gate = createMissingSessionNoticeGate();
  assert.equal(gate.allow("board/a", 0), true);
  assert.equal(gate.allow("board/b", 1), true);
  assert.equal(gate.allow("other/b", 2), true);
  assert.equal(gate.allow("other/b", 3), false);
  gate.reset();
  assert.equal(gate.allow("other/b", 4), true);
  assert.equal(createMissingSessionNoticeGate().allow("other/b", 4), true);
});

test("P4 Session lease refreshes safely inside the firmware timeout", () => {
  assert.equal(P4_SESSION_LEASE_REFRESH_MS, 4_000);
  assert.ok(P4_SESSION_LEASE_REFRESH_MS * 5 < 30_000);
});

test("P4 encoder cycling stays inside the exact visible Session list", () => {
  const sessions = [{ id: "a" }, { id: "b" }, { id: "c" }, { id: "b" }];
  assert.equal(cycleVoiceSessionId("auto", sessions, 1), "b");
  assert.equal(cycleVoiceSessionId("a", sessions, -1), "c");
  assert.equal(cycleVoiceSessionId("c", sessions, 1), "a");
  assert.equal(cycleVoiceSessionId("missing", sessions, 1), "a");
  assert.equal(cycleVoiceSessionId("auto", [], 1), "auto");
});

test("P4 joystick session cycling stays within the focused Agent", () => {
  const sessions = [
    { id: "codex::build", agentId: "codex" },
    { id: "claude-code::review", agentId: "claude-code" },
    { id: "codex::test", agentId: "codex" },
  ];
  const codexSessions = sessionsForP4AgentSwitch(sessions, "codex");

  assert.deepEqual(codexSessions.map((session) => session.id), [
    "codex::build",
    "codex::test",
  ]);
  assert.equal(
    p4SessionSwitchTarget("codex::build", sessions, "codex", 1),
    "codex::test",
  );
  assert.equal(
    p4SessionSwitchTarget("codex::test", sessions, "codex", 1),
    "codex::build",
  );
  assert.equal(
    p4SessionSwitchTarget("codex::build", sessions, "claude-code", -1),
    "claude-code::review",
  );
  assert.deepEqual(sessionsForP4AgentSwitch(sessions, "missing"), []);
});

test("P4 Session targeting uses cwd only when duplicate titles require it", () => {
  const selected = { id: "a", name: "Build", cwd: "D:/one" };
  assert.equal(formatDeviceSessionTitle(selected), "Build");
  assert.equal(isDeviceSessionTargetUnique(selected, [selected]), true);
  assert.equal(isDeviceSessionTargetUnique(selected, [
    selected,
    { id: "b", name: "Build", cwd: "D:/two" },
  ]), true);
  assert.equal(isDeviceSessionTargetUnique(selected, [
    selected,
    { id: "b", name: "Build", cwd: "D:/one" },
  ]), false);
});

test("P4 card title accepts event-provided display metadata before ID fallback", () => {
  assert.equal(
    formatDeviceSessionTitle({ id: "codex-new", displayTitle: "Implement routing" }),
    "Implement routing",
  );
  assert.equal(formatDeviceSessionTitle({ id: "session-abcdef" }), "会话 session-");
});

test("a source-scoped card binds voice to its original Agent and Session while showing its Agent label", () => {
  const session = {
    id: "claude-code::review-42",
    sourceSessionId: "review-42",
    agentId: "claude-code",
    name: "Review layout",
  };
  assert.deepEqual(p4SessionBindingTarget(session, "codex"), {
    agentId: "claude-code",
    sessionId: "review-42",
  });
  assert.equal(formatDeviceSessionTitle(session), "CLAUDE · Review layout");
  assert.equal(
    formatDeviceSessionTitle({
      id: "antigravity::conv-1",
      sourceSessionId: "conv-1",
      agentId: "antigravity",
      name: "Antigravity 会话",
      displayTitle: "Antigravity",
      cwd: "/Users/demo/Hachimo",
    }),
    "ANTIGRAVITY · Hachimo",
  );
  assert.equal(
    formatDeviceSessionTitle({
      id: "antigravity::conv-2",
      sourceSessionId: "conv-2",
      agentId: "antigravity",
      name: "移植 ESP32-P4 固件",
      displayTitle: "Antigravity",
      cwd: "/Users/demo/Hachimo",
    }),
    "ANTIGRAVITY · 移植 ESP32-P4 固件",
  );
});

test("P4 card content prefers live text, suppresses plugin payloads, and respects UTF-8 limits", () => {
  assert.equal(
    formatDeviceSessionContent({ displayContent: "正在构建", summary: "old" }, "Build"),
    "正在构建",
  );
  assert.equal(
    formatDeviceSessionContent({ summary: "<recommended_plugins>hidden" }, "Build"),
    "",
  );
  assert.equal(formatDeviceSessionContent({ summary: "Build" }, "Build"), "");
  assert.ok(
    new TextEncoder().encode(formatDeviceSessionContent({ summary: "测".repeat(200) })).length
      <= 383,
  );
});

test("stopped sessions render an explicit stopped body", () => {
  assert.equal(
    formatDeviceSessionContent({ state: "stopped", displayContent: "old reply" }, "Build"),
    "已停止",
  );
});

test("long WorkBuddy summary is retained for chunked delivery", () => {
  const content = "测试摘要😀".repeat(90);
  assert.equal(formatDeviceSessionContent({ displayContent: content }, "", 0), content);
  assert.notEqual(formatDeviceSessionContent({ displayContent: content }, ""), content);
  assert.equal(formatDeviceSessionContent({ summary: content }, content, 0), content);
});
