export function deviceVoicePlatformWarning(agentId, platform) {
  if (platform === "macos") return "";
  if (agentId === "mimocode") {
    return "MiMoCode 的按键语音输入目前仅支持 macOS 终端；当前系统可使用状态跟随与设备实时对话。";
  }
  if (agentId === "antigravity") {
    return "Antigravity 的按键语音输入目前仅支持 macOS 光标写入；当前系统可使用状态跟随与设备审批弹窗。";
  }
  if (agentId === "gemini-app") {
    return "Gemini App 的按键语音输入目前仅支持 macOS 光标写入；当前系统可使用 MCP 气泡与提问弹窗。";
  }
  return "";
}
export function deviceVoiceTransportReady(agentId, platform, cliReady) {
  // macOS Codex drafts use the native desktop input path. CLI readiness
  // describes a different transport; native permission/window checks run at use.
  return (platform === "macos" && agentId === "codex") || cliReady === true;
}

