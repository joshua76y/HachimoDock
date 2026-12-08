"use strict";

const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");

const { syncCodexHooks } = require("./codex-install.js");
const { syncGeminiMcp, MCP_SERVER_KEY } = require("./gemini-mcp-install.js");

test("syncCodexHooks installs permission and question hooks without clobbering existing rules", () => {
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "hachimo-codex-inst-"));
  try {
    const codexDir = path.join(tmp, ".codex");
    fs.mkdirSync(codexDir, { recursive: true });
    const hooksPath = path.join(codexDir, "hooks.json");
    fs.writeFileSync(
      hooksPath,
      JSON.stringify({
        hooks: {
          PreToolUse: [{ matcher: "CustomTool", hooks: [{ type: "command", command: "echo hi" }] }],
        },
      }),
      "utf8",
    );

    const r1 = syncCodexHooks({ homeDir: tmp, nodePath: "/usr/local/bin/node" });
    assert.equal(r1.status, "synced");
    const r2 = syncCodexHooks({ homeDir: tmp, nodePath: "/usr/local/bin/node" });
    assert.equal(r2.status, "synced");

    const parsed = JSON.parse(fs.readFileSync(hooksPath, "utf8"));
    assert.equal(parsed.hooks.PreToolUse.length, 2);
    assert.equal(parsed.hooks.PreToolUse[0].matcher, "CustomTool");
    assert.equal(parsed.hooks.PreToolUse[1].matcher, "request_user_input");
    assert.match(parsed.hooks.PreToolUse[1].hooks[0].command, /codex-device-question-hook\.js/);
    assert.equal(parsed.hooks.PermissionRequest.length, 1);
    assert.match(parsed.hooks.PermissionRequest[0].hooks[0].command, /codex-device-permission-hook\.js/);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
});

test("syncGeminiMcp registers hachimo-dock without erasing other mcpServers", () => {
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "hachimo-gemini-mcp-"));
  try {
    const geminiDir = path.join(tmp, ".gemini");
    fs.mkdirSync(geminiDir, { recursive: true });
    const settingsPath = path.join(geminiDir, "settings.json");
    fs.writeFileSync(
      settingsPath,
      JSON.stringify({ theme: "dark", mcpServers: { other: { command: "npx", args: ["other"] } } }),
      "utf8",
    );

    const res = syncGeminiMcp({ homeDir: tmp, nodePath: "/usr/local/bin/node" });
    assert.equal(res.status, "synced");

    const parsed = JSON.parse(fs.readFileSync(settingsPath, "utf8"));
    assert.equal(parsed.theme, "dark");
    assert.deepEqual(parsed.mcpServers.other, { command: "npx", args: ["other"] });
    assert.equal(parsed.mcpServers[MCP_SERVER_KEY].command, "/usr/local/bin/node");
    assert.match(parsed.mcpServers[MCP_SERVER_KEY].args[0], /hachimo-mcp-server\.js$/);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
});
