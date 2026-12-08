"use strict";

const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const http = require("node:http");
const os = require("node:os");
const path = require("node:path");
const {
  extractConversationTitle,
  extractLastAssistantReply,
  normalizeAskQuestions,
  handleAntigravityHook,
} = require("./antigravity-hook");
const { syncAntigravityHooks, HOOK_KEY } = require("./antigravity-install");

function mkShortTempDir(prefix) {
  const base = os.tmpdir().length > 40 ? "/tmp" : os.tmpdir();
  return fs.mkdtempSync(path.join(base, prefix));
}

test("extractConversationTitle and extractLastAssistantReply parse Antigravity transcript format", () => {
  const dir = mkShortTempDir("ag-tr-");
  const file = path.join(dir, "transcript.jsonl");
  fs.writeFileSync(
    file,
    [
      JSON.stringify({
        step_index: 0,
        source: "USER_EXPLICIT",
        type: "USER_INPUT",
        content: "<USER_REQUEST>\n移植 ESP32-P4 桌面宠物固件与按键交互\n</USER_REQUEST>\n<ADDITIONAL_METADATA>time</ADDITIONAL_METADATA>",
      }),
      JSON.stringify({ step_index: 1, source: "MODEL", type: "GENERIC", content: "tool output ignored" }),
      JSON.stringify({ step_index: 2, source: "MODEL", type: "PLANNER_RESPONSE", content: "已经完成 **Antigravity** 接入！" }),
    ].join("\n") + "\n",
  );
  try {
    assert.equal(extractConversationTitle(file, "", "/tmp/Hachimo"), "移植 ESP32-P4 桌面宠物固件与按键交互");
    assert.equal(extractLastAssistantReply(file), "已经完成 Antigravity 接入！");
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("normalizeAskQuestions accepts string options and object options", () => {
  const questions = normalizeAskQuestions([
    {
      question: "选择部署方式",
      options: ["(Recommended) 本地构建", "云端构建"],
      is_multi_select: false,
    },
    {
      header: "特性",
      question: "启用哪些模块？",
      options: [
        { label: "气泡", description: "推送回复气泡" },
        { label: "提问框", description: "设备端按键选择" },
      ],
      is_multi_select: true,
    },
  ]);
  assert.equal(questions.length, 2);
  assert.equal(questions[0].id, "q0");
  assert.deepEqual(questions[0].options, [
    { label: "(Recommended) 本地构建", description: "" },
    { label: "云端构建", description: "" },
  ]);
  assert.equal(questions[1].multiSelect, true);
});

test("handleAntigravityHook routes ask_question to P4 socket and returns deny with answers", async () => {
  const dir = mkShortTempDir("ag-q-");
  const sock = path.join(dir, "bridge.sock");
  const postedStates = [];
  let seenRequest = null;

  const server = http.createServer((req, res) => {
    const chunks = [];
    req.on("data", (c) => chunks.push(c));
    req.on("end", () => {
      seenRequest = { url: req.url, body: JSON.parse(Buffer.concat(chunks).toString("utf8")) };
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({
        requestId: seenRequest.body.requestId,
        ok: true,
        status: "answered",
        answers: [{ id: "q0", selected: ["方案 A"] }],
      }));
    });
  });

  await new Promise((resolve) => server.listen(sock, resolve));
  try {
    const out = await handleAntigravityHook(
      {
        hookEventName: "PreToolUse",
        conversationId: "conv-ag-1",
        cwd: "/tmp/ws",
        toolCall: {
          id: "tc-1",
          name: "ask_question",
          args: {
            questions: [
              {
                question: "选择哪个方案？",
                options: ["方案 A", "方案 B"],
                is_multi_select: false,
              },
            ],
          },
        },
      },
      {
        socketPath: sock,
        postState: (raw, _opts, cb) => {
          postedStates.push(JSON.parse(raw));
          cb();
        },
      },
    );

    assert.equal(seenRequest.url, "/antigravity/question");
    assert.equal(seenRequest.body.request.sessionId, "conv-ag-1");
    assert.equal(postedStates[0].agent_id, "antigravity");
    assert.equal(postedStates[0].state, "waiting_user");
    assert.equal(out.decision, "deny");
    assert.match(out.reason, /选择哪个方案？: 方案 A/);
  } finally {
    await new Promise((resolve) => server.close(resolve));
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("handleAntigravityHook gates BypassSandbox run_command via P4 and fast-passes sandboxed commands", async () => {
  const dir = mkShortTempDir("ag-p-");
  const sock = path.join(dir, "bridge.sock");
  let seenUrl = "";

  const server = http.createServer((req, res) => {
    const chunks = [];
    req.on("data", (c) => chunks.push(c));
    req.on("end", () => {
      seenUrl = req.url;
      const body = JSON.parse(Buffer.concat(chunks).toString("utf8"));
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ requestId: body.requestId, decision: "allow" }));
    });
  });

  await new Promise((resolve) => server.listen(sock, resolve));
  try {
    const sandboxedOut = await handleAntigravityHook(
      {
        hookEventName: "PreToolUse",
        conversationId: "conv-ag-2",
        cwd: "/tmp/ws",
        toolCall: {
          id: "tc-sb",
          name: "run_command",
          args: { CommandLine: "ls -la", BypassSandbox: false },
        },
      },
      { socketPath: sock, postState: (_raw, _opts, cb) => cb() },
    );
    assert.deepEqual(sandboxedOut, { decision: "allow" });
    assert.equal(seenUrl, "");

    const bypassOut = await handleAntigravityHook(
      {
        hookEventName: "PreToolUse",
        conversationId: "conv-ag-2",
        cwd: "/tmp/ws",
        toolCall: {
          id: "tc-bypass",
          name: "run_command",
          args: { CommandLine: "git push origin main", BypassSandbox: true },
        },
      },
      { socketPath: sock, postState: (_raw, _opts, cb) => cb() },
    );
    assert.equal(seenUrl, "/antigravity/permission");
    assert.deepEqual(bypassOut, { decision: "allow" });
  } finally {
    await new Promise((resolve) => server.close(resolve));
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("syncAntigravityHooks merges hachimidock entry without clobbering existing hooks", () => {
  const dir = mkShortTempDir("ag-inst-");
  const hooksPath = path.join(dir, ".gemini", "config", "hooks.json");
  fs.mkdirSync(path.dirname(hooksPath), { recursive: true });
  fs.writeFileSync(hooksPath, JSON.stringify({ "user-custom": { Stop: [{ command: "echo hi" }] } }));
  try {
    const res = syncAntigravityHooks({
      homeDir: dir,
      nodePath: "/usr/local/bin/node",
      scriptPath: "/tmp/antigravity-hook.js",
    });
    assert.equal(res.status, "updated");
    const saved = JSON.parse(fs.readFileSync(hooksPath, "utf8"));
    assert.ok(saved["user-custom"]);
    assert.ok(saved[HOOK_KEY]);
    assert.equal(saved[HOOK_KEY].PreToolUse[0].matcher, "*");
    assert.equal(saved[HOOK_KEY].PreToolUse[0].hooks[0].timeout, 100);
    const second = syncAntigravityHooks({
      homeDir: dir,
      nodePath: "/usr/local/bin/node",
      scriptPath: "/tmp/antigravity-hook.js",
    });
    assert.equal(second.status, "unchanged");
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
