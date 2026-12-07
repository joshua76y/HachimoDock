"use strict";
const { test } = require("node:test");
const assert = require("node:assert/strict");
const { buildRequest, hookResponse } = require("./codex-permission");
const http = require("node:http");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { spawn } = require("node:child_process");

test("Codex permission is scoped to its actual session and tool input", () => {
  const r = buildRequest({hook_event_name:"PermissionRequest", session_id:"session-1", turn_id:"turn-1", cwd:"/tmp/project", tool_name:"Bash", tool_input:{command:"ls -l"}});
  assert.deepEqual(r, {sessionId:"session-1", callId:"turn-1", tool:"Bash", cwd:"/tmp/project", inputJson:'{"command":"ls -l"}'});
});
test("unknown, malformed and unsupported inputs preserve the native prompt", () => {
  assert.equal(buildRequest({hook_event_name:"PreToolUse"}), null);
  assert.equal(buildRequest({hook_event_name:"PermissionRequest",session_id:"",turn_id:"t",cwd:"/tmp",tool_name:"Bash",tool_input:{command:"ls"}}), null);
  assert.equal(buildRequest({hook_event_name:"PermissionRequest",session_id:"s",turn_id:"t",cwd:"/tmp",tool_name:"mcp__x",tool_input:{}}), null);
  assert.deepEqual(hookResponse(null), {});
  assert.deepEqual(hookResponse("unexpected"), {});
});
test("only a concrete device choice becomes a Codex hook decision", () => {
  assert.deepEqual(hookResponse("allow"), {hookSpecificOutput:{hookEventName:"PermissionRequest",decision:{behavior:"allow"}}});
  assert.deepEqual(hookResponse("deny"), {hookSpecificOutput:{hookEventName:"PermissionRequest",decision:{behavior:"deny",message:"用户在设备上拒绝了请求。"}}});
});
test("hook sends a correlated request and returns the actual selected decision", async t => {
  const home = fs.mkdtempSync(path.join(os.tmpdir(), "codex-device-hook-"));
  const dir = path.join(home, ".claw-pet", "workbuddy-permission"); fs.mkdirSync(dir, {recursive:true});
  const socket = path.join(dir, "bridge.sock");
  const server = http.createServer((req, res) => {
    assert.equal(req.url, "/codex/permission");
    let body = ""; req.on("data", chunk => body += chunk); req.on("end", () => {
      const request = JSON.parse(body); assert.equal(request.request.sessionId, "session-1");
      res.end(JSON.stringify({requestId:request.requestId, decision:"deny"}));
    });
  });
  await new Promise(resolve => server.listen(socket, resolve));
  t.after(() => { server.close(); fs.rmSync(home, {recursive:true, force:true}); });
  const child = spawn(process.execPath, [path.join(__dirname, "codex-device-permission-hook.js")], {env:{...process.env, HOME:home}});
  let output = ""; child.stdout.setEncoding("utf8"); child.stdout.on("data", s => output += s);
  child.stdin.end(JSON.stringify({hook_event_name:"PermissionRequest", session_id:"session-1", turn_id:"turn-1", cwd:"/tmp", tool_name:"Bash", tool_input:{command:"pwd"}}));
  assert.equal(await new Promise(resolve => child.on("exit", resolve)), 0);
  assert.deepEqual(JSON.parse(output), hookResponse("deny"));
});
