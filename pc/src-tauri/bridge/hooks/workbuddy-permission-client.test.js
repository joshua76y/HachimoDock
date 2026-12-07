"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const http = require("node:http");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { spawn } = require("node:child_process");
const { requestDecision, requestQuestion } = require("./workbuddy-permission-client");

test("cancelling a pending question closes its device relay request", async t => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "wb-abort-"));
  const socketPath = path.join(dir, "bridge.sock");
  let closed; const disconnected = new Promise(resolve => { closed = resolve; });
  const server = http.createServer((req, res) => { req.resume(); res.on("close", closed); });
  await new Promise(resolve => server.listen(socketPath, resolve));
  t.after(() => { server.close(); fs.rmSync(dir, { recursive: true, force: true }); });
  const controller = new AbortController();
  const pending = requestQuestion(socketPath, { sessionId: "s" }, 30000, controller.signal);
  await new Promise(resolve => server.once("request", resolve));
  controller.abort();
  assert.equal(await pending, null);
  await disconnected;
});

test("desktop question hooks do not re-open a question already handled by its notification", async () => {
  const child = spawn(process.execPath, [path.join(__dirname, "workbuddy-device-question-hook.js")], {
    env: { ...process.env, CODEBUDDY_HOST: "workbuddy-desktop", CODEBUDDY_GATEWAY_PASSWORD: "local-test-secret" },
  });
  let out = ""; child.stdout.setEncoding("utf8"); child.stdout.on("data", s => out += s);
  child.stdin.end(JSON.stringify({ hook_event_name: "PreToolUse", session_id: "s", tool_use_id: "c", tool_name: "AskUserQuestion",
    tool_input: { questions: [{ question: "选？", options: [{ label: "甲" }, { label: "乙" }] }] } }));
  assert.equal(await new Promise(resolve => child.on("exit", resolve)), 0);
  assert.deepEqual(JSON.parse(out), {});
});

test("hook accepts only a response bound to its unique request", async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "wb-permission-"));
  const socketPath = path.join(dir, "bridge.sock");
  let mode = "matching";
  const server = http.createServer((req, res) => {
    let body = "";
    req.on("data", c => { body += c; });
    req.on("end", () => {
      const request = JSON.parse(body);
      res.writeHead(200, { "content-type": "application/json" });
      res.end(JSON.stringify({ requestId: mode === "matching" ? request.requestId : "stale", decision: "allow" }));
    });
  });
  await new Promise(resolve => server.listen(socketPath, resolve));
  const payload = { sessionId: "s", callId: "c", tool: "Bash", reason: "pwd" };
  try {
    assert.equal(await requestDecision(socketPath, payload, 1000), "allow");
    mode = "stale";
    assert.equal(await requestDecision(socketPath, payload, 1000), null);
  } finally {
    await new Promise(resolve => server.close(resolve));
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("missing service and timeouts return control to WorkBuddy", async () => {
  assert.equal(await requestDecision("/tmp/nonexistent-wb-approval-test.sock", {}, 20), null);
});

test("question transport returns only a result bound to its own request", async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "wb-question-"));
  const socketPath = path.join(dir, "bridge.sock");
  let stale = false;
  const server = http.createServer((req, res) => {
    assert.equal(req.url, "/workbuddy/question");
    let body = ""; req.on("data", c => { body += c; });
    req.on("end", () => { const r = JSON.parse(body); res.writeHead(200, { "content-type": "application/json" });
      res.end(JSON.stringify({ requestId: stale ? "other" : r.requestId, answers: [{ id: "q0", selected: ["甲"] }] })); });
  });
  await new Promise(resolve => server.listen(socketPath, resolve));
  try {
    assert.deepEqual(await requestQuestion(socketPath, {}, 1000), { answers: [{ id: "q0", selected: ["甲"] }] });
    stale = true;
    assert.equal(await requestQuestion(socketPath, {}, 1000), null);
  } finally { await new Promise(resolve => server.close(resolve)); fs.rmSync(dir, { recursive: true, force: true }); }
});

test("question transport accepts the largest escaped multi-select answer", async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "wb-question-max-"));
  const socketPath = path.join(dir, "bridge.sock");
  const answers = Array.from({ length: 3 }, (_, i) => ({ id: `q${i}`, selected: Array.from({ length: 6 }, (_, j) => `${i}${j}${"\\".repeat(190)}`) }));
  const server = http.createServer((req, res) => {
    let body = ""; req.on("data", c => { body += c; });
    req.on("end", () => { const r = JSON.parse(body); res.writeHead(200, { "content-type": "application/json" });
      res.end(JSON.stringify({ requestId: r.requestId, answers })); });
  });
  await new Promise(resolve => server.listen(socketPath, resolve));
  try { assert.deepEqual(await requestQuestion(socketPath, {}, 1000), { answers }); }
  finally { await new Promise(resolve => server.close(resolve)); fs.rmSync(dir, { recursive: true, force: true }); }
});

test("oversized server replies fail closed", async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "wb-question-oversize-"));
  const socketPath = path.join(dir, "bridge.sock");
  const server = http.createServer((req, res) => {
    let body = ""; req.on("data", c => { body += c; });
    req.on("end", () => { const r = JSON.parse(body); res.writeHead(200, { "content-type": "application/json" });
      res.end(JSON.stringify({ requestId: r.requestId, answers: [{ id: "q0", selected: ["x".repeat(17000)] }] })); });
  });
  await new Promise(resolve => server.listen(socketPath, resolve));
  try { assert.equal(await requestQuestion(socketPath, {}, 1000), null); }
  finally { await new Promise(resolve => server.close(resolve)); fs.rmSync(dir, { recursive: true, force: true }); }
});

test("WorkBuddy hook relays its real tool_use_id and returns only the bound decision", async () => {
  const home = fs.mkdtempSync(path.join(os.tmpdir(), "wb-hook-"));
  const dir = path.join(home, ".claw-pet", "workbuddy-permission");
  fs.mkdirSync(dir, { recursive: true });
  const server = http.createServer((req, res) => {
    let body = "";
    req.on("data", c => { body += c; });
    req.on("end", () => {
      const value = JSON.parse(body);
      assert.equal(value.request.callId, "tool-a");
      assert.equal(value.request.inputJson, '{"command":"pwd"}');
      res.writeHead(200, { "content-type": "application/json" });
      res.end(JSON.stringify({ requestId: value.requestId, decision: "deny" }));
    });
  });
  await new Promise(resolve => server.listen(path.join(dir, "bridge.sock"), resolve));
  try {
    const child = spawn(process.execPath, [path.join(__dirname, "workbuddy-device-permission-hook.js")], { env: { ...process.env, HOME: home } });
    let output = "";
    child.stdout.on("data", c => { output += c; });
    child.stdin.end(JSON.stringify({ hook_event_name: "PermissionRequest", session_id: "s", tool_use_id: "tool-a", cwd: "/tmp", tool_name: "Bash", tool_input: { command: "pwd" } }));
    const code = await new Promise((resolve, reject) => { child.on("error", reject); child.on("close", resolve); });
    assert.equal(code, 0);
    assert.deepEqual(JSON.parse(output), { hookSpecificOutput: { hookEventName: "PermissionRequest", decision: { behavior: "deny" } } });
  } finally {
    await new Promise(resolve => server.close(resolve));
    fs.rmSync(home, { recursive: true, force: true });
  }
});

test("question hook returns selected answers in WorkBuddy's pre-tool format", async () => {
  const home = fs.mkdtempSync(path.join(os.tmpdir(), "wb-ask-"));
  const dir = path.join(home, ".claw-pet", "workbuddy-permission"); fs.mkdirSync(dir, { recursive: true });
  const server = http.createServer((req, res) => {
    let body = ""; req.on("data", c => { body += c; });
    req.on("end", () => { const value = JSON.parse(body); assert.equal(value.request.questions[0].options[1].description, "第二项");
      res.writeHead(200, { "content-type": "application/json" });
      res.end(JSON.stringify({ requestId: value.requestId, answers: [{ id: "q0", selected: ["乙"] }] })); });
  });
  await new Promise(resolve => server.listen(path.join(dir, "bridge.sock"), resolve));
  try {
    const child = spawn(process.execPath, [path.join(__dirname, "workbuddy-device-question-hook.js")], { env: { ...process.env, HOME: home } });
    let output = ""; child.stdout.on("data", c => { output += c; });
    child.stdin.end(JSON.stringify({ hook_event_name: "PreToolUse", session_id: "s", tool_use_id: "c", tool_name: "AskUserQuestion",
      tool_input: { questions: [{ question: "选哪个？", options: [{ label: "甲", description: "第一项" }, { label: "乙", description: "第二项" }] }] } }));
    const code = await new Promise((resolve, reject) => { child.on("error", reject); child.on("close", resolve); });
    assert.equal(code, 0);
    assert.deepEqual(JSON.parse(output), { hookSpecificOutput: { hookEventName: "PreToolUse", updatedInput: { answers: { "选哪个？": "乙" } } } });
  } finally { await new Promise(resolve => server.close(resolve)); fs.rmSync(home, { recursive: true, force: true }); }
});
