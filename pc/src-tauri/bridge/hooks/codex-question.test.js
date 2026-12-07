"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const http = require("node:http");
const os = require("node:os");
const path = require("node:path");
const { spawn } = require("node:child_process");
const { parseCodexQuestion, codexQuestionHookResponse } = require("./codex-question");

test("parseCodexQuestion accepts real Codex request_user_input payload with extra fields", () => {
  const parsed = parseCodexQuestion({
    hook_event_name: "PreToolUse",
    session_id: "01a010df-138d-7943-8163-37d4543aad60",
    turn_id: "turn-1",
    tool_use_id: "fc_123",
    tool_name: "request_user_input",
    tool_input: {
      autoResolutionMs: 60000,
      questions: [
        {
          id: "implementation_scope",
          header: "实施范围",
          question: "这次计划落地时，你希望第一版做到哪个范围？",
          isOther: true,
          options: [
            { label: "回测+融合面板(推荐)", description: "先建立候选模型回测" },
            { label: "只做回测", description: "先只输出算法评估结果" },
          ],
        },
      ],
    },
  });
  assert.ok(parsed);
  assert.equal(parsed.sessionId, "01a010df-138d-7943-8163-37d4543aad60");
  assert.equal(parsed.callId, "fc_123");
  assert.equal(parsed.questions[0].id, "q0");
  assert.equal(parsed.originalIds[0], "implementation_scope");

  const resp = codexQuestionHookResponse(parsed, {
    answers: [{ id: "q0", selected: ["回测+融合面板(推荐)"] }],
  });
  assert.equal(resp.hookSpecificOutput.hookEventName, "PreToolUse");
  assert.equal(resp.hookSpecificOutput.permissionDecision, "deny");
  assert.match(resp.hookSpecificOutput.permissionDecisionReason, /implementation_scope/);
  assert.match(resp.hookSpecificOutput.permissionDecisionReason, /回测\+融合面板\(推荐\)/);
});

test("parseCodexQuestion ignores non-question tools and falls back cleanly on cancel", () => {
  assert.equal(parseCodexQuestion({
    hook_event_name: "PreToolUse",
    session_id: "s1",
    tool_use_id: "c1",
    tool_name: "Bash",
    tool_input: { command: "ls" },
  }), null);
  const parsed = parseCodexQuestion({
    hook_event_name: "PreToolUse",
    session_id: "s1",
    tool_use_id: "c1",
    tool_name: "request_user_input_async",
    tool_input: {
      questions: [{
        id: "mode",
        header: "模式",
        question: "选择模式",
        options: [{ label: "A", description: "" }, { label: "B", description: "" }],
      }],
    },
  });
  assert.deepEqual(codexQuestionHookResponse(parsed, null), {});
  assert.deepEqual(codexQuestionHookResponse(parsed, { answers: [{ id: "q0", selected: ["不存在"] }] }), {});
});

test("codex-device-question-hook roundtrips over Unix socket /codex/question", async () => {
  const home = fs.mkdtempSync(path.join(os.tmpdir(), "codex-q-hook-"));
  const dir = path.join(home, ".claw-pet", "workbuddy-permission");
  fs.mkdirSync(dir, { recursive: true });
  const sock = path.join(dir, "bridge.sock");
  let seenPath = "";
  const server = http.createServer((req, res) => {
    seenPath = req.url;
    let body = "";
    req.on("data", c => { body += c; });
    req.on("end", () => {
      const parsed = JSON.parse(body);
      res.writeHead(200, { "content-type": "application/json" });
      res.end(JSON.stringify({
        requestId: parsed.requestId,
        answers: [{ id: "q0", selected: ["方案B"] }],
      }));
    });
  });
  await new Promise(resolve => server.listen(sock, resolve));
  try {
    const output = await new Promise((resolve, reject) => {
      const child = spawn(process.execPath, [path.join(__dirname, "codex-device-question-hook.js")], {
        env: { ...process.env, HOME: home },
      });
      let stdout = "";
      child.stdout.on("data", d => { stdout += d; });
      child.on("error", reject);
      child.on("close", () => resolve(stdout));
      child.stdin.end(JSON.stringify({
        hook_event_name: "PreToolUse",
        session_id: "codex-s1",
        tool_use_id: "fc_1",
        tool_name: "request_user_input",
        tool_input: {
          questions: [{
            id: "plan",
            header: "计划",
            question: "选哪一个？",
            options: [{ label: "方案A", description: "慢" }, { label: "方案B", description: "快" }],
          }],
        },
      }));
    });
    assert.equal(seenPath, "/codex/question");
    const json = JSON.parse(output);
    assert.equal(json.hookSpecificOutput.permissionDecision, "deny");
    assert.match(json.hookSpecificOutput.permissionDecisionReason, /方案B/);
  } finally {
    server.close();
    fs.rmSync(home, { recursive: true, force: true });
  }
});
