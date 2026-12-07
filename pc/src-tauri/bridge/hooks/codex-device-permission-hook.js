#!/usr/bin/env node
"use strict";
const os = require("node:os");
const path = require("node:path");
const { buildRequest, hookResponse } = require("./codex-permission");
const { requestCodexDecision } = require("./workbuddy-permission-client");

let chunks = [], size = 0, finished = false;
const done = value => { if (finished) return; finished = true; process.stdout.write(JSON.stringify(hookResponse(value)) + "\n", () => process.exit(0)); };
const timer = setTimeout(() => done(null), 1000);
process.stdin.on("data", chunk => { size += chunk.length; if (size > 1024 * 1024) done(null); else chunks.push(chunk); });
process.stdin.on("error", () => done(null));
process.stdin.on("end", async () => {
  clearTimeout(timer);
  try {
    const request = buildRequest(JSON.parse(Buffer.concat(chunks).toString("utf8")));
    if (!request || process.platform === "win32") return done(null);
    done(await requestCodexDecision(path.join(os.homedir(), ".claw-pet", "workbuddy-permission", "bridge.sock"), request, 95000));
  } catch { done(null); }
});
