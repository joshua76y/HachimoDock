"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const http = require("node:http");
const { resolveInterruption } = require("./workbuddy-acp-client");

async function fixture(t, decide = { resolved: true, queued: false }) {
  const calls = [];
  const server = http.createServer((req, res) => {
    const chunks = []; req.on("data", c => chunks.push(c)); req.on("end", () => {
      const body = chunks.length ? JSON.parse(Buffer.concat(chunks)) : null;
      calls.push({ method: req.method, url: req.url, headers: req.headers, body });
      if (req.url === "/api/v1/acp/connect") return res.end(JSON.stringify({ connectionId: "connection-1", sessionToken: "private" }));
      if (req.method === "DELETE") return res.end("{}");
      const result = body.method === "initialize" ? { protocolVersion: 1 } : decide;
      res.setHeader("content-type", "text/event-stream");
      res.end(`data: ${JSON.stringify({ jsonrpc: "2.0", id: body.id, result })}\n\n`);
    });
  });
  await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
  t.after(() => server.close());
  return { port: server.address().port, calls };
}

test("submits one exact, explicitly selected answer and closes only its own connection", async t => {
  const { port, calls } = await fixture(t);
  const result = await resolveInterruption({ port, password: "test-secret", sessionId: "session-a", callId: "call-a", answers: { "方案？": "乙" } });
  assert.deepEqual(result, { resolved: true, queued: false });
  assert.deepEqual(calls.map(c => c.method), ["POST", "POST", "POST", "DELETE"]);
  assert.equal(calls[2].headers["acp-connection-id"], "connection-1");
  assert.deepEqual(calls[2].body.params, { sessionId: "session-a", toolCallId: "call-a", decision: "allow", answers: { "方案？": "乙" } });
});

test("a stale request is not reported as submitted", async t => {
  const { port, calls } = await fixture(t, { resolved: false, queued: false });
  assert.deepEqual(await resolveInterruption({ port, password: "secret", sessionId: "s", callId: "c", answers: { q: "a" } }), { resolved: false, queued: false });
  assert.equal(calls.filter(c => c.body?.method === "_codebuddy.ai/resolveInterruption").length, 1);
});

test("never submits without an exact session, call and chosen answer", async t => {
  const { port, calls } = await fixture(t);
  for (const input of [{ sessionId: "", callId: "c", answers: { q: "a" } }, { sessionId: "s", callId: "", answers: { q: "a" } }, { sessionId: "s", callId: "c", answers: {} }]) {
    await assert.rejects(resolveInterruption({ port, password: "secret", ...input }));
  }
  assert.equal(calls.length, 0);
});

test("a lost decision response is never replayed", async t => {
  let decisions = 0;
  const server = http.createServer((req, res) => {
    const chunks = []; req.on("data", c => chunks.push(c)); req.on("end", () => {
      if (req.url === "/api/v1/acp/connect") return res.end(JSON.stringify({ connectionId: "c" }));
      if (req.method === "DELETE") return res.end("{}");
      const body = JSON.parse(Buffer.concat(chunks));
      if (body.method === "_codebuddy.ai/resolveInterruption") { decisions++; req.socket.destroy(); return; }
      res.end(`data: ${JSON.stringify({ jsonrpc: "2.0", id: body.id, result: { protocolVersion: 1 } })}\n\n`);
    });
  });
  await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
  t.after(() => server.close());
  await assert.rejects(resolveInterruption({ port: server.address().port, password: "secret", sessionId: "s", callId: "c", answers: { q: "a" } }));
  assert.equal(decisions, 1);
});
