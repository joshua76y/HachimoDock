#!/usr/bin/env node
"use strict";
const os = require("node:os");
const path = require("node:path");
const { buildPermissionRequest, permissionResponse } = require("./workbuddy-permission");
const { requestDecision } = require("./workbuddy-permission-client");

async function main() {
  let chunks = [], bytes = 0, finished = false;
  const done = value => { if (finished) return; finished = true; process.stdout.write(JSON.stringify(permissionResponse(value)) + "\n", () => process.exit(0)); };
  const inputTimer = setTimeout(() => done(null), 1000);
  process.stdin.on("data", chunk => { bytes += chunk.length; if (bytes > 1024 * 1024) done(null); else chunks.push(chunk); });
  process.stdin.on("error", () => done(null));
  process.stdin.on("end", async () => {
    clearTimeout(inputTimer);
    let payload;
    try { payload = JSON.parse(Buffer.concat(chunks).toString("utf8")); } catch { done(null); return; }
    const request = buildPermissionRequest(payload);
    if (!request || process.platform === "win32") { done(null); return; }
    const socketPath = path.join(os.homedir(), ".claw-pet", "workbuddy-permission", "bridge.sock");
    try { done(await requestDecision(socketPath, request, 95000)); } catch { done(null); }
  });
}
if (require.main === module) main();
module.exports = { main };
