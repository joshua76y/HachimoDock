#!/usr/bin/env node
"use strict";
const os = require("node:os");
const path = require("node:path");
const { parseCodexQuestion, codexQuestionHookResponse } = require("./codex-question");
const { requestCodexQuestion } = require("./workbuddy-permission-client");

function main() {
  let chunks = [], size = 0, finished = false;
  const done = value => {
    if (finished) return;
    finished = true;
    process.stdout.write(JSON.stringify(value) + "\n", () => process.exit(0));
  };
  const timer = setTimeout(() => done({}), 1000);
  process.stdin.on("data", chunk => {
    size += chunk.length;
    if (size > 1024 * 1024) done({});
    else chunks.push(chunk);
  });
  process.stdin.on("error", () => done({}));
  process.stdin.on("end", async () => {
    clearTimeout(timer);
    let payload;
    try { payload = JSON.parse(Buffer.concat(chunks).toString("utf8")); } catch { done({}); return; }
    const parsed = parseCodexQuestion(payload);
    if (!parsed || process.platform === "win32") { done({}); return; }
    const socketPath = path.join(os.homedir(), ".claw-pet", "workbuddy-permission", "bridge.sock");
    const wireRequest = {
      sessionId: parsed.sessionId,
      callId: parsed.callId,
      questions: parsed.questions,
    };
    try {
      const answer = await requestCodexQuestion(socketPath, wireRequest, 95000);
      done(codexQuestionHookResponse(parsed, answer));
    } catch {
      done({});
    }
  });
}
if (require.main === module) main();
module.exports = { main };
