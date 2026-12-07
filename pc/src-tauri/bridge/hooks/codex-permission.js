"use strict";
const { buildPermissionRequest } = require("./workbuddy-permission");

function buildRequest(payload) {
  if (!payload || payload.hook_event_name !== "PermissionRequest") return null;
  return buildPermissionRequest({...payload, tool_use_id: payload.turn_id, call_id: undefined});
}
function hookResponse(value) {
  if (value === "allow") return {hookSpecificOutput:{hookEventName:"PermissionRequest",decision:{behavior:"allow"}}};
  if (value === "deny") return {hookSpecificOutput:{hookEventName:"PermissionRequest",decision:{behavior:"deny",message:"用户在设备上拒绝了请求。"}}};
  return {};
}
module.exports = { buildRequest, hookResponse };
