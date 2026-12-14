import test from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { dirname, join } from "node:path";

const here = dirname(fileURLToPath(import.meta.url));
const pcRoot = join(here, "..", "..");
const repoRoot = join(pcRoot, "..");

function read(rel) {
  return readFileSync(join(repoRoot, rel), "utf8");
}

test("AgentHooksModal wires inspect_agent_hooks_and_mcp and sync_agent_hook_or_mcp", () => {
  const modal = read("pc/src/dashboard/AgentHooksModal.jsx");
  const rust = read("pc/src-tauri/src/lib.rs");
  assert.match(modal, /invoke\("inspect_agent_hooks_and_mcp"\)/);
  assert.match(modal, /invoke\("sync_agent_hook_or_mcp"/);
  assert.match(modal, /一键全部同步/);
  assert.match(rust, /async fn inspect_agent_hooks_and_mcp\(/);
  assert.match(rust, /async fn sync_agent_hook_or_mcp\(/);
  assert.match(rust, /codex-install\.js/);
  assert.match(rust, /gemini-mcp-install\.js/);
  assert.match(rust, /dsh-bridge\/managed-install\.js/);
  assert.match(rust, /"id": "deepseek-harness"/);
});

test("WifiConfigModal uses usb_apply_wifi and removes hardcoded developer LAN IP", () => {
  const modal = read("pc/src/dashboard/WifiConfigModal.jsx");
  const statusBar = read("pc/src/dashboard/DeviceStatusBar.jsx");
  const context = read("pc/src/shell/DeviceContext.jsx");
  const sounds = read("pc/src/PromptSounds.jsx");
  assert.match(modal, /invoke\("usb_apply_wifi"/);
  assert.match(modal, /pet-manager:tcp-host/);
  assert.doesNotMatch(statusBar, /192\.168\.1\.97/);
  assert.doesNotMatch(context, /192\.168\.1\.97/);
  assert.doesNotMatch(sounds, /192\.168\.1\.97/);
});

test("NesRomManagerModal, Rust, and firmware implement full USB NES ROM CRUD contract", () => {
  const modal = read("pc/src/dashboard/NesRomManagerModal.jsx");
  const rust = read("pc/src-tauri/src/lib.rs");
  const usb = read("pc/src-tauri/src/usb_serial.rs");
  const fwProto = read("firmware/main/pet_p4_protocol.c");
  const fwNes = read("firmware/main/pet_p4_nes.c");

  assert.match(modal, /invoke\("usb_list_nes_roms"/);
  assert.match(modal, /invoke\("usb_upload_nes_rom"/);
  assert.match(modal, /invoke\("usb_delete_nes_rom"/);
  assert.match(rust, /async fn usb_list_nes_roms\(/);
  assert.match(rust, /async fn usb_upload_nes_rom\(/);
  assert.match(rust, /async fn usb_delete_nes_rom\(/);
  assert.match(usb, /"nes\/rom-list"/);
  assert.match(usb, /"nes\/rom-upload-begin"/);
  assert.match(usb, /"nes\/rom-upload-chunk"/);
  assert.match(usb, /"nes\/rom-upload-commit"/);
  assert.match(usb, /"nes\/rom-delete"/);
  assert.match(fwProto, /"nes\/rom-list"/);
  assert.match(fwProto, /"nes\/rom-ack"/);
  assert.match(fwNes, /NES\\x1a/);
});

test("DeviceDashboard and DashboardActionsMenu expose all three tool modals", () => {
  const dashboard = read("pc/src/DeviceDashboard.jsx");
  const menu = read("pc/src/dashboard/DashboardActionsMenu.jsx");
  assert.match(dashboard, /<AgentHooksModal/);
  assert.match(dashboard, /<WifiConfigModal/);
  assert.match(dashboard, /<NesRomManagerModal/);
  assert.match(menu, /onManageHooks/);
  assert.match(menu, /onWifiConfig/);
  assert.match(menu, /onManageNesRoms/);
});

test("every Tauri command in generate_handler! is allowed in local-app-commands.json ACL", () => {
  const rust = read("pc/src-tauri/src/lib.rs");
  const handlerMatch = rust.match(/tauri::generate_handler!\[([\s\S]*?)\]/);
  assert.ok(handlerMatch, "expected tauri::generate_handler! in lib.rs");
  const handlerCmds = handlerMatch[1]
    .replace(/\/\/[^\n]*/g, "")
    .split(",")
    .map((tok) => tok.trim().split("::").pop())
    .filter(Boolean);
  const perm = JSON.parse(read("pc/src-tauri/permissions/local-app-commands.json"));
  const allowed = new Set(perm.permission[0].commands.allow);
  const missing = handlerCmds.filter((cmd) => !allowed.has(cmd));
  assert.deepEqual(missing, [], `Commands missing from Tauri ACL allowlist: ${missing.join(", ")}`);
});

test("App mounts dedicated 设备工具 sidebar page with hooks, NES, Wi-Fi, and diagnostics tabs", () => {
  const app = read("pc/src/App.jsx");
  const page = read("pc/src/DeviceToolsPage.jsx");
  assert.match(app, /DeviceToolsPage/);
  assert.match(app, /设备工具/);
  assert.match(app, /view === "tools"/);
  assert.match(page, /Hook \/ MCP 接入/);
  assert.match(page, /NES 游戏库/);
  assert.match(page, /Wi-Fi 配网/);
  assert.match(page, /诊断与维护/);
  assert.match(page, /invoke\("inspect_agent_hooks_and_mcp"\)/);
  assert.match(page, /invoke\("usb_list_nes_roms"/);
  assert.match(page, /invoke\("usb_apply_wifi"/);
  assert.match(page, /invoke\("usb_get_diagnostics"/);
});
