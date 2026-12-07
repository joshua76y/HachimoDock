"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { spawn } = require("node:child_process");

test("WorkBuddy notification launches a detached worker that returns a device choice through ACP", { skip: process.platform !== "darwin", timeout: 12000 }, async t => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "wb-live-"));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  fs.mkdirSync(path.join(dir, "cli", "bin"), { recursive: true });
  fs.mkdirSync(path.join(dir, ".workbuddy", "projects"), { recursive: true });
  fs.mkdirSync(path.join(dir, ".claw-pet", "workbuddy-permission"), { recursive: true });
  const transcript = path.join(dir, ".workbuddy", "projects", "test.jsonl");
  const call = { type: "function_call", name: "AskUserQuestion", sessionId: "session", callId: "call", timestamp: Date.now(),
    arguments: { questions: [{ question: "选哪个？", options: [{ label: "甲" }, { label: "乙" }] }] } };
  fs.writeFileSync(transcript, JSON.stringify(call) + "\n");
  const cli = path.join(dir, "cli", "bin", "codebuddy");
  const hook = path.join(__dirname, "workbuddy-pet-manager-hook.js");
  const program = `
    const http=require('node:http'),fs=require('node:fs'),cp=require('node:child_process'),path=require('node:path');
    const home=process.env.HOME, payload=JSON.parse(process.env.TEST_PAYLOAD);
    const device=http.createServer((req,res)=>{let s='';req.on('data',x=>s+=x);req.on('end',()=>{const r=JSON.parse(s);res.end(JSON.stringify({requestId:r.requestId,answers:[{id:'q0',selected:['乙']}]}))})});
    const server=http.createServer((req,res)=>{let s='';req.on('data',x=>s+=x);req.on('end',()=>{
      if(req.url==='/api/v1/acp/connect')return res.end(JSON.stringify({connectionId:'test-connection'}));
      if(req.method==='DELETE'){res.end('{}');setTimeout(()=>{server.close();device.close()},50);return}
      const b=JSON.parse(s);if(b.method==='_codebuddy.ai/resolveInterruption')fs.writeFileSync(path.join(home,'result.json'),JSON.stringify(b.params));
      res.end('data: '+JSON.stringify({jsonrpc:'2.0',id:b.id,result:b.method==='initialize'?{protocolVersion:1}:{resolved:true,queued:false}})+'\\n\\n');
    })});
    device.listen(path.join(home,'.claw-pet','workbuddy-permission','bridge.sock'),()=>server.listen(0,'127.0.0.1',()=>{
      const child=cp.spawn(process.execPath,[process.env.TEST_HOOK],{env:process.env,stdio:['pipe','ignore','ignore']});child.stdin.end(JSON.stringify(payload));
    }));
  `;
  fs.writeFileSync(cli, program);
  const child = spawn(process.execPath, [cli], { env: { ...process.env, HOME: dir, CODEBUDDY_GATEWAY_PASSWORD: "local-test-secret", TEST_HOOK: hook,
    TEST_PAYLOAD: JSON.stringify({ hook_event_name: "Notification", message: "needs your permission to use AskUserQuestion", session_id: "session", transcript_path: transcript }) }, stdio: "ignore" });
  t.after(() => { if (child.exitCode === null) child.kill(); });
  const code = await new Promise((resolve, reject) => { child.on("error", reject); child.on("exit", resolve); });
  assert.equal(code, 0);
  const result = JSON.parse(fs.readFileSync(path.join(dir, "result.json"), "utf8"));
  assert.deepEqual(result, { sessionId: "session", toolCallId: "call", decision: "allow", answers: { "选哪个？": "乙" } });
});
