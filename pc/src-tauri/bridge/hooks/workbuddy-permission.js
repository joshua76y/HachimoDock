"use strict";

// Only relay operations whose complete, unambiguous JSON can be shown. All
// other requests remain with WorkBuddy's native permission dialog.
function exactId(value) {
  return typeof value === "string" && value.trim() === value && value.length > 0 &&
    Buffer.byteLength(value, "utf8") <= 128 && !/[\x00-\x1f\x7f]/.test(value);
}
function safeJson(value, depth = 0) {
  if (depth > 32) return false;
  if (value === null || typeof value === "string" || typeof value === "boolean") return true;
  if (typeof value === "number") return Number.isSafeInteger(value);
  if (Array.isArray(value)) return value.every(v => safeJson(v, depth + 1));
  return typeof value === "object" && Object.getPrototypeOf(value) === Object.prototype &&
    Object.values(value).every(v => safeJson(v, depth + 1));
}
function buildPermissionRequest(payload) {
  // The installed WorkBuddy hook serializer maps call_id to tool_use_id.
  // Accept either spelling, but refuse conflicting identities.
  const callId = payload?.tool_use_id || payload?.call_id;
  if (!payload || payload.hook_event_name !== "PermissionRequest" ||
      !exactId(payload.session_id) || !exactId(callId) ||
      (payload.call_id && payload.tool_use_id && payload.call_id !== payload.tool_use_id) ||
      !exactId(payload.tool_name) || Buffer.byteLength(payload.tool_name, "utf8") > 80 ||
      /^mcp[_:]/i.test(payload.tool_name) || payload.mcp_server != null) return null;
  const input = payload.tool_input;
  if (!input || typeof input !== "object" || Array.isArray(input) || !safeJson(input)) return null;
  const command = input.command;
  const cwd = payload.cwd;
  if ((payload.tool_name === "Bash" && (typeof command !== "string" || !command.trim() || /[\x00-\x1f\x7f]/.test(command))) ||
      typeof cwd !== "string" || !cwd.trim() || /[\x00-\x1f\x7f]/.test(cwd)) return null;
  // The device presents the complete path and command over bounded pages.
  const inputJson = JSON.stringify(input);
  if (typeof inputJson !== "string" || Buffer.byteLength(cwd, "utf8") > 1000 || Buffer.byteLength(inputJson, "utf8") > 2000) return null;
  return { sessionId: payload.session_id, callId, tool: payload.tool_name, cwd, inputJson };
}
function permissionResponse(decision) {
  return decision === "allow" || decision === "deny"
    ? { hookSpecificOutput: { hookEventName: "PermissionRequest", decision: { behavior: decision } } }
    : {};
}
module.exports = { buildPermissionRequest, permissionResponse };
