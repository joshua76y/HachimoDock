"use strict";
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { execFileSync } = require("node:child_process");
const { relayQuestion } = require("./workbuddy-notification-relay");
const { pendingQuestionFromRows } = require("./workbuddy-pending-question");
const { requestQuestion } = require("./workbuddy-permission-client");
const { resolveInterruption } = require("./workbuddy-acp-client");
const { trace } = require("./workbuddy-relay-diagnostic");

async function run(payload, owner, deps) {
  if (payload?.hook_event_name !== "Notification" || payload.message !== "needs your permission to use AskUserQuestion" ||
      typeof payload.session_id !== "string" || !payload.session_id || typeof payload.transcript_path !== "string" ||
      typeof owner?.password !== "string" || !owner.password || !Number.isSafeInteger(owner.pid) || owner.pid <= 1) return "ignored";
  const rows = await deps.readRows(payload.transcript_path);
  const port = await deps.findPort(owner.pid);
  if (!port) return "unavailable";
  const stillPending = async q => {
      const current = pendingQuestionFromRows(await deps.readRows(payload.transcript_path), q.sessionId);
      return current?.callId === q.callId;
    };
  return relayQuestion({ sessionId: payload.session_id, rows, now: deps.now(),
    ask: async q => {
      const controller = new AbortController();
      let checking = false;
      const poll = setInterval(async () => {
        if (checking) return;
        checking = true;
        try { if (!await stillPending(q)) controller.abort(); } catch { controller.abort(); }
        finally { checking = false; }
      }, deps.pollMs || 500);
      try { return await deps.ask(q, controller.signal); } finally { clearInterval(poll); }
    }, stillPending,
    resolve: input => deps.resolve({ port, password: owner.password, ...input }) });
}

function readRows(transcript) {
  const root = fs.realpathSync(path.join(os.homedir(), ".workbuddy", "projects"));
  const stat = fs.lstatSync(transcript);
  if (!stat.isFile() || stat.isSymbolicLink() || (typeof process.getuid === "function" && stat.uid !== process.getuid())) throw Error("unsafe transcript");
  const real = fs.realpathSync(transcript);
  if (!real.startsWith(root + path.sep) || !real.endsWith(".jsonl")) throw Error("unsupported transcript");
  const fd = fs.openSync(real, fs.constants.O_RDONLY | (fs.constants.O_NOFOLLOW || 0));
  try {
    const actual = fs.fstatSync(fd);
    if (actual.ino !== stat.ino || actual.dev !== stat.dev) throw Error("transcript changed");
    const n = Math.min(actual.size, 4 * 1024 * 1024), data = Buffer.alloc(n);
    fs.readSync(fd, data, 0, n, actual.size - n);
    let text = data.toString("utf8");
    if (n < actual.size) text = text.slice(text.indexOf("\n") + 1);
    return text.split("\n").flatMap(line => { try { return line ? [JSON.parse(line)] : []; } catch { return []; } });
  } finally { fs.closeSync(fd); }
}
function findPort(pid) {
  if (process.platform !== "darwin") return null;
  const command = execFileSync("/bin/ps", ["-p", String(pid), "-o", "command="], { encoding: "utf8", timeout: 1000 });
  if (!command.includes("/cli/bin/codebuddy")) return null;
  const list = execFileSync("/usr/sbin/lsof", ["-nP", "-a", "-p", String(pid), "-iTCP", "-sTCP:LISTEN", "-Fn"], { encoding: "utf8", timeout: 1500 });
  const ports = [...new Set([...list.matchAll(/^n127\.0\.0\.1:(\d+)$/gm)].map(m => Number(m[1])).filter(n => n > 0 && n <= 65535))];
  return ports.length === 1 ? ports[0] : null;
}
if (require.main === module) {
  let chunks = [], size = 0;
  process.stdin.on("data", chunk => { size += chunk.length; if (size <= 65536) chunks.push(chunk); else process.exit(1); });
  process.stdin.on("end", () => {
    try {
      const payload = JSON.parse(Buffer.concat(chunks).toString("utf8"));
      const owner = { pid: Number(process.env.HACHIMI_WB_OWNER_PID), password: process.env.CODEBUDDY_GATEWAY_PASSWORD };
      run(payload, owner, { now: Date.now, readRows, findPort,
        ask: (q, signal) => requestQuestion(path.join(os.homedir(), ".claw-pet", "workbuddy-permission", "bridge.sock"), q, 95000, signal), resolve: resolveInterruption })
        .then(result => trace(`relay_${result.replaceAll("-", "_")}`)).catch(() => trace("relay_error"));
    } catch { trace("relay_invalid_input"); }
  });
}
module.exports = { run, readRows, findPort };
