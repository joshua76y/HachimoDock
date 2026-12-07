#!/usr/bin/env node
"use strict";
const { postStateToRunningServer } = require("./server-config");
const { hookDisplay, readCompletionReceipt } = require("./workbuddy-display");
const { createHash } = require("node:crypto");
const path = require("node:path");
const { spawn, execFileSync } = require("node:child_process");
const { trace } = require("./workbuddy-relay-diagnostic");
function findWorkbuddyOwnerPid(pid = process.ppid) {
  if (process.platform !== "darwin") return null;
  for (let i = 0; i < 5 && Number.isSafeInteger(pid) && pid > 1; i++) {
    try {
      const command = execFileSync("/bin/ps", ["-p", String(pid), "-o", "command="], { encoding: "utf8", timeout: 300 });
      if (command.includes("/cli/bin/codebuddy")) return pid;
      pid = Number(execFileSync("/bin/ps", ["-p", String(pid), "-o", "ppid="], { encoding: "utf8", timeout: 300 }).trim());
    } catch { return null; }
  }
  return null;
}
function launchQuestionRelay(payload, options = {}) {
  const record = options.spawn ? () => {} : trace;
  const password = options.password ?? process.env.CODEBUDDY_GATEWAY_PASSWORD;
  if (payload?.hook_event_name !== "Notification" || payload.message !== "needs your permission to use AskUserQuestion") return false;
  if (typeof payload.session_id !== "string" || typeof payload.transcript_path !== "string" || !password) { record("relay_missing_context"); return false; }
  const ownerPid = options.ownerPid ?? findWorkbuddyOwnerPid();
  if (!Number.isSafeInteger(ownerPid) || ownerPid <= 1) { record("relay_owner_unavailable"); return false; }
  try {
    const child = (options.spawn || spawn)(options.executable || process.execPath, [path.join(__dirname, "workbuddy-live-question-worker.js")], {
      detached: true, stdio: ["pipe", "ignore", "ignore"],
      env: { ...process.env, CODEBUDDY_GATEWAY_PASSWORD: password, HACHIMI_WB_OWNER_PID: String(ownerPid) },
    });
    child.on?.("error", () => {}); child.stdin.on?.("error", () => {});
    child.stdin.end(JSON.stringify({ hook_event_name: payload.hook_event_name, message: payload.message,
      session_id: payload.session_id, transcript_path: payload.transcript_path }));
    child.unref(); record("relay_worker_started"); return true;
  } catch { record("relay_worker_failed"); return false; }
}
const STATES = {
  SessionStart: "idle", SessionEnd: "sleeping", UserPromptSubmit: "working",
  PreToolUse: "working", PostToolUse: "working", PostToolUseFailure: "error",
  PermissionRequest: "waiting_user", Notification: "waiting_user",
  Stop: "done", StopFailure: "error", PreCompact: "working",
};
function stateForHook(payload, options) {
  if (!payload || typeof payload !== "object") return null;
  const event = payload.hook_event_name;
  const id = payload.session_id;
  if (typeof event !== "string" || !Object.hasOwn(STATES, event) || typeof id !== "string" || !id.trim() || id.length > 256) return null;
  // Explicitly allow bounded display text only; never forward the raw hook,
  // reasoning, tool arguments, auth, or transcript filesystem paths.
  const content = hookDisplay(payload, options);
  const generation = typeof payload.generation_id === "string" && payload.generation_id.length <= 512 ? payload.generation_id : "";
  const taskCorrelation = {
    userHash: event === "UserPromptSubmit" && typeof payload.prompt === "string" && payload.prompt.trim()
      ? createHash("sha256").update(payload.prompt.trim()).digest("hex") : "",
    turnId: generation ? createHash("sha256").update(generation).digest("hex") : "",
    turnActive: !["Stop", "StopFailure", "SessionStart", "SessionEnd"].includes(event),
  };
  const receipt = readCompletionReceipt(payload, options);
  if (receipt) {
    taskCorrelation.userHash = receipt.userHash;
    taskCorrelation.turnId = taskCorrelation.turnId || receipt.turnId;
    taskCorrelation.receiptSource = receipt.receiptSource;
    taskCorrelation.userTimestamp = receipt.userTimestamp;
  }
  return { agent_id: "workbuddy", session_id: id, event, state: STATES[event], session_title: "WorkBuddy 会话", session_title_explicit: false,
    task_correlation: taskCorrelation,
    ...((receipt?.reply || content) ? { display_content: receipt?.reply || content } : {}) };
}
function main() {
  let bytes = 0, chunks = [], finished = false;
  const finish = (payload) => {
    if (finished) return;
    finished = true;
    const body = stateForHook(payload);
    const done = () => { launchQuestionRelay(payload); process.stdout.write("{}\n"); process.exit(0); };
    if (body) postStateToRunningServer(JSON.stringify(body), { timeoutMs: 100 }, done);
    else done();
  };
  // Observational hooks: never approve, deny, or wait for a permission choice.
  setTimeout(() => finish(null), 800);
  process.stdin.on("data", chunk => {
    bytes += chunk.length;
    if (bytes > 1024 * 1024) { finish(null); return; }
    chunks.push(chunk);
  });
  process.stdin.on("error", () => finish(null));
  process.stdin.on("end", () => {
    try { finish(JSON.parse(Buffer.concat(chunks).toString("utf8"))); }
    catch { finish(null); }
  });
}
if (require.main === module) main();
module.exports = { stateForHook, launchQuestionRelay };
