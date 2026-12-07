/**
 * [Input] Pure P4 Session routing, lifecycle merge, dismissal, and transport helpers.
 * [Output] Behavioral regression coverage independent of React page source layout.
 * [Pos] test node for pc/src/lib/p4-session-service.js
 * [Sync] If this file changes, update `pc/src/.folder.md`.
 */

import test from "node:test";
import assert from "node:assert/strict";
import {
  buildP4MultiAgentRoutingSessions,
  buildP4ConversationQueue,
  buildP4DeviceSessionTransportPayload,
  buildP4RoutingSessions,
  filterDismissedP4Sessions,
  enqueueP4SessionBinding,
  mergeP4SessionEvent,
  mergeP4SessionSnapshot,
  p4SessionHasMeaningfulTitle,
  p4SessionActivitySignature,
  parseP4ScopedSessionId,
  p4ScopedSessionId,
} from "./p4-session-service.js";

test("closed session removes the device card and stale snapshots cannot reopen it", () => {
  const active = { id: "wb-a", name: "测试", state: "working", displayContent: "旧回复", statusUpdatedAt: 100 };
  const closed = { id: "wb-a", state: "idle", sessionClosed: true, statusUpdatedAt: 200 };
  const previousQueue = buildP4ConversationQueue([active], [], 100);
  const sessions = mergeP4SessionEvent([active], closed);
  assert.equal(sessions[0].displayContent, undefined);
  assert.deepEqual(buildP4ConversationQueue(sessions, previousQueue, 201), []);
  const stale = mergeP4SessionSnapshot(sessions, [{ ...active, statusUpdatedAt: 150 }]);
  assert.equal(stale[0].sessionClosed, true);
  assert.equal(stale[0].displayContent, undefined);
  const reopened = mergeP4SessionEvent(sessions, { ...active, sessionClosed: false, statusUpdatedAt: 300 });
  assert.equal(reopened[0].sessionClosed, false);
  assert.equal(buildP4ConversationQueue(reopened, [], 301).length, 1);
});

test("multi-Agent routing keeps equal source IDs distinct and reversible", () => {
  const sessions = buildP4MultiAgentRoutingSessions([
    {
      agentId: "codex",
      sessions: [{ id: "shared", name: "Codex task", state: "working", statusUpdatedAt: 10 }],
    },
    {
      agentId: "claude-code",
      sessions: [{ id: "shared", name: "Claude task", state: "working", statusUpdatedAt: 20 }],
    },
  ]);

  assert.deepEqual(sessions.map((session) => session.id), [
    "claude-code::shared",
    "codex::shared",
  ]);
  assert.deepEqual(sessions.map((session) => [session.agentId, session.sourceSessionId]), [
    ["claude-code", "shared"],
    ["codex", "shared"],
  ]);
  assert.equal(p4ScopedSessionId("codex", "a::b"), "codex::a::b");
  assert.deepEqual(parseP4ScopedSessionId("codex::a::b"), {
    agentId: "codex",
    sessionId: "a::b",
  });
});

test("multi-Agent routing promotes the newest Agent activity without erasing other projects", () => {
  const sessions = buildP4MultiAgentRoutingSessions([
    {
      agentId: "codex",
      sessions: [
        { id: "build", name: "Build board", state: "working", statusUpdatedAt: 100 },
        { id: "docs", name: "Write docs", state: "thinking", statusUpdatedAt: 120 },
      ],
    },
    {
      agentId: "workbuddy",
      sessions: [{ id: "reply", name: "Customer reply", state: "done", statusUpdatedAt: 200 }],
    },
  ]);

  assert.deepEqual(sessions.map((session) => session.id), [
    "workbuddy::reply",
    "codex::docs",
    "codex::build",
  ]);
});

test("routing sessions deduplicate by id, sort by activity, and exclude internal review tasks", () => {
  const sessions = buildP4RoutingSessions([
    { id: "older", state: "working", lastModified: 10 },
    { id: "newer", state: "working", statusUpdatedAt: 40 },
    { id: "older", state: "thinking", lastModified: 30 },
    { id: "review", model: "codex-auto-review", statusUpdatedAt: 100 },
    {
      id: "approval",
      name: "The following is the Code",
      displayContent: '{"risk_level":"medium","user_authorization":"high","outcome":"allow","rationale":"ok"}',
      state: "done",
      statusUpdatedAt: 110,
    },
    { id: "   ", state: "working", statusUpdatedAt: 200 },
  ]);

  assert.deepEqual(sessions.map((session) => [session.id, session.state]), [
    ["newer", "working"],
    ["older", "thinking"],
  ]);
});

test("Guardian review sources stay out of P4 routing while ordinary review conversations remain", () => {
  const sessions = buildP4RoutingSessions([
    { id: "guardian", threadSource: "guardian_review", name: "Guardian review", state: "thinking" },
    { id: "guardian-raw", thread_source: "guardian_review", state: "thinking" },
    { id: "user", name: "Guardian review", state: "working" },
    { id: "worker", threadSource: "worker", state: "working" },
  ]);
  assert.deepEqual(sessions.map(session => session.id), ["user", "worker"]);
});

test("snapshots preserve event lifecycle fields while still removing omitted routing sessions", () => {
  const previous = [
    { id: "kept", state: "working", lastModified: 10, summary: "original" },
    { id: "updated", state: "working", lastModified: 20, summary: "before" },
  ];
  const snapshot = mergeP4SessionSnapshot(previous, [
    { id: "updated", lastModified: 30, summary: "snapshot" },
  ]);
  assert.deepEqual(snapshot.map((session) => session.id), ["updated"]);
  assert.equal(snapshot[0].state, "working");

  const event = mergeP4SessionEvent(snapshot, {
    id: "updated",
    state: "done",
    statusUpdatedAt: 40,
    displayContent: "finished",
  });
  assert.equal(event[0].state, "done");
  assert.equal(event[0].summary, "snapshot");
  assert.equal(event[0].displayContent, "finished");
  assert.equal(event[0].lastModified, 40);
});

test("authoritative queue reconciliation retains a missing active card as done", () => {
  const previous = buildP4ConversationQueue(
    [{ id: "app-development", name: "App development", state: "working" }],
    [],
    100,
  );
  const firstMiss = buildP4ConversationQueue(
    [],
    previous,
    200,
    { authoritativeSnapshot: true },
  );
  const next = buildP4ConversationQueue(
    [],
    firstMiss,
    15_201,
    { authoritativeSnapshot: true },
  );

  assert.equal(next.length, 1);
  assert.equal(next[0].state, "done");
});

test("titleless active events wait for stable snapshot metadata before creating a card", () => {
  const titleless = buildP4ConversationQueue(
    [{ id: "new-codex", state: "working", statusUpdatedAt: 100 }],
    [],
    100,
  );
  assert.deepEqual(titleless, []);
  assert.equal(p4SessionHasMeaningfulTitle({ displayTitle: "Codex 会话" }), false);

  const routing = mergeP4SessionSnapshot(
    [{ id: "new-codex", state: "working", statusUpdatedAt: 100 }],
    [{ id: "new-codex", summary: "Implement device routing", lastModified: 200 }],
  );
  const titled = buildP4ConversationQueue(routing, titleless, 200);
  assert.equal(titled.length, 1);
  assert.equal(titled[0].state, "working");
  assert.equal(titled[0].summary, "Implement device routing");
});

test("conversation queue admits active cards and exports only the remaining terminal TTL", () => {
  const nowMs = 1_000_000;
  const active = buildP4ConversationQueue(
    [{ id: "task", name: "Task", state: "working", statusUpdatedAt: nowMs }],
    [],
    nowMs,
  );
  const terminal = buildP4ConversationQueue(
    [{ id: "task", state: "done", statusUpdatedAt: nowMs + 1 }],
    active,
    nowMs + 1,
  );
  const payload = buildP4DeviceSessionTransportPayload(
    terminal.map((session) => ({
      ...session,
      terminalUntilMs: nowMs + 60_001,
    })),
    nowMs + 15_001,
  );

  assert.equal(payload.length, 1);
  assert.equal(payload[0].state, "done");
  assert.equal(payload[0].terminalRemainingMs, 45_000);
  assert.equal("terminalUntilMs" in payload[0], false);
});

test("a quiet completed reply keeps its own terminal card until the original deadline", () => {
  const active = buildP4ConversationQueue(
    [{ id: "chat", name: "Question", state: "working", statusUpdatedAt: 1_000 }],
    [],
    1_000,
  );
  const quietReply = { id: "chat", name: "Question", state: "reply_complete",
    statusUpdatedAt: 1_500, displayContent: "Answer" };
  const completed = buildP4ConversationQueue([quietReply], active, 1_500);

  assert.equal(completed[0]?.state, "reply_complete");
  assert.equal(completed[0]?.displayContent, "Answer");
  assert.equal(buildP4ConversationQueue([quietReply], completed, 61_499).length, 1);
  assert.deepEqual(buildP4ConversationQueue([quietReply], completed, 61_500), []);
});

test("dismissed sessions return only after their activity signature changes", () => {
  const initial = {
    id: "task",
    state: "working",
    statusUpdatedAt: 10,
    displayContent: "step one",
  };
  const dismissed = { task: p4SessionActivitySignature(initial) };

  assert.deepEqual(filterDismissedP4Sessions([initial], dismissed), []);
  assert.deepEqual(
    filterDismissedP4Sessions([{ ...initial, displayContent: "step two" }], dismissed)
      .map((session) => session.id),
    ["task"],
  );
});


test("a retired queued Agent binding never reaches native and is never replayed", async () => {
  let unblock;
  const pending = new Promise(resolve => { unblock = resolve; });
  let current = true;
  const calls = [];
  const stale = enqueueP4SessionBinding(pending, () => current, () => { calls.push("old"); });
  current = false;
  const fresh = enqueueP4SessionBinding(stale, () => true, () => { calls.push("new"); return "new-result"; });
  unblock();
  assert.equal(await stale, undefined);
  assert.equal(await fresh, "new-result");
  assert.deepEqual(calls, ["new"]);
});

test("a failed binding is attempted once; only the next explicit queued request proceeds", async () => {
  let oldCalls = 0, newCalls = 0;
  const failed = enqueueP4SessionBinding(Promise.resolve(), () => true, () => { oldCalls++; throw new Error("unknown"); });
  await assert.rejects(failed, /unknown/);
  await enqueueP4SessionBinding(failed, () => true, () => { newCalls++; });
  assert.equal(oldCalls, 1);
  assert.equal(newCalls, 1);
});

for (const merge of [mergeP4SessionSnapshot, mergeP4SessionEvent]) {
  test(`${merge.name} retains the newer lifecycle while accepting older metadata`, () => {
    const latest = { id: "same", state: "unknown", status: "running", active: true,
      activitySource: "live-agent-status", stateDetailUnknown: true, statusUpdatedAt: 200, displayContent: "current" };
    const older = { id: "same", state: "idle", status: "idle", active: false, statusUpdatedAt: 100,
      displayContent: "stale", summary: "metadata" };
    const result = merge([latest], merge === mergeP4SessionSnapshot ? [older] : older)[0];
    for (const key of ["state", "status", "active", "activitySource", "stateDetailUnknown", "statusUpdatedAt", "displayContent"]) {
      assert.equal(result[key], latest[key], key);
    }
    assert.equal(result.summary, "metadata");
    const terminal = { id: "same", state: "done", statusUpdatedAt: 300 };
    assert.equal(merge([result], merge === mergeP4SessionSnapshot ? [terminal] : terminal)[0].state, "done");
  });
}
