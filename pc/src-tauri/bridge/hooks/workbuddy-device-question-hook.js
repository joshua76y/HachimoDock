#!/usr/bin/env node
"use strict";
const os = require("node:os");
const path = require("node:path");
const { parseQuestion, questionHookResponse } = require("./workbuddy-question");
const { requestQuestion } = require("./workbuddy-permission-client");

function main() {
  let chunks = [], bytes = 0, finished = false;
  const done = value => { if (finished) return; finished = true; process.stdout.write(JSON.stringify(value) + "\n", () => process.exit(0)); };
  const inputTimer = setTimeout(() => done({}), 1000);
  process.stdin.on("data", chunk => { bytes += chunk.length; if (bytes > 1024 * 1024) done({}); else chunks.push(chunk); });
  process.stdin.on("error", () => done({}));
  process.stdin.on("end", async () => {
    clearTimeout(inputTimer);
    let payload;
    try { payload = JSON.parse(Buffer.concat(chunks).toString("utf8")); } catch { done({}); return; }
    // WorkBuddy Desktop obtains AskUserQuestion answers before executing the
    // tool. Its Notification relay owns that interaction; invoking a second
    // PreToolUse dialog after the desktop answer would duplicate the question.
    if (process.env.CODEBUDDY_HOST === "workbuddy-desktop" && process.env.CODEBUDDY_GATEWAY_PASSWORD) { done({}); return; }
    const request = parseQuestion(payload);
    if (!request || process.platform === "win32") { done({}); return; }
    const socketPath = path.join(os.homedir(), ".claw-pet", "workbuddy-permission", "bridge.sock");
    try { done(questionHookResponse(request, await requestQuestion(socketPath, request, 95000))); } catch { done({}); }
  });
}
if (require.main === module) main();
module.exports = { main };
