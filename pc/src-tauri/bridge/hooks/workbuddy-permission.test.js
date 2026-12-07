"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { buildPermissionRequest, permissionResponse } = require("./workbuddy-permission");

test("permission request retains exact session, call identity and the complete operation", () => {
  const payload = { hook_event_name: "PermissionRequest", session_id: "session-a", call_id: "call-a", cwd: "/tmp/project", tool_name: "Bash", tool_input: { command: "npm test" } };
  const request = buildPermissionRequest(payload);
  assert.deepEqual(request, { sessionId: "session-a", callId: "call-a", tool: "Bash", cwd: "/tmp/project", inputJson: '{"command":"npm test"}' });
  assert.match(buildPermissionRequest({ ...payload, tool_input: { command: "pwd", timeout: 5000 } }).inputJson, /"timeout":5000/);
  assert.equal(buildPermissionRequest({ ...payload, call_id: undefined }), null);
  assert.deepEqual(buildPermissionRequest({ ...payload, call_id: undefined, tool_use_id: "call-a" }), request);
  assert.equal(buildPermissionRequest({ ...payload, tool_use_id: "different-call" }), null);
  assert.equal(buildPermissionRequest({ ...payload, hook_event_name: "PostToolUse" }), null);
  assert.equal(buildPermissionRequest({ ...payload, tool_input: { command: "x".repeat(2001) } }), null);
  assert.equal(buildPermissionRequest({ ...payload, tool_input: { command: "echo 1\nrm file" } }), null);
  assert.equal(buildPermissionRequest({ ...payload, cwd: undefined }), null);
  assert.equal(buildPermissionRequest({ ...payload, cwd: "/" + "x".repeat(1000) }), null);
  const file = buildPermissionRequest({ ...payload, tool_name: "Write", tool_input: { file_path: "/tmp/a", content: "hello" } });
  assert.equal(file.tool, "Write");
  assert.deepEqual(JSON.parse(file.inputJson), { file_path: "/tmp/a", content: "hello" });
  assert.equal(buildPermissionRequest({ ...payload, mcp_server: { name: "external" } }), null);
  assert.equal(buildPermissionRequest({ ...payload, tool_name: "mcp__remote__write" }), null);
  assert.equal(buildPermissionRequest({ ...payload, tool_name: "x\ny" }), null);
  assert.equal(buildPermissionRequest({ ...payload, tool_input: { count: Number.MAX_SAFE_INTEGER + 1 } }), null);
});

test("only explicit device allow or deny produces WorkBuddy's PermissionRequest hook response", () => {
  assert.deepEqual(permissionResponse("allow"), { hookSpecificOutput: { hookEventName: "PermissionRequest", decision: { behavior: "allow" } } });
  assert.deepEqual(permissionResponse("deny"), { hookSpecificOutput: { hookEventName: "PermissionRequest", decision: { behavior: "deny" } } });
  for (const x of [null, "timeout", "cancelled", "unknown"]) assert.deepEqual(permissionResponse(x), {});
});
