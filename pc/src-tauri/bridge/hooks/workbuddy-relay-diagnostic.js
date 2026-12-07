"use strict";
const fs = require("node:fs");
const path = require("node:path");
const os = require("node:os");
function trace(code) {
  if (!/^relay_[a-z_]{1,48}$/.test(code)) return;
  try { fs.appendFileSync(path.join(os.homedir(), ".claw-pet", "workbuddy-permission", "diagnostic.log"), `${Date.now()} ${code}\n`, { mode: 0o600 }); } catch {}
}
module.exports = { trace };
