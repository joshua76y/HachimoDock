import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
const source = readFileSync(new URL('../../src-tauri/src/lib.rs', import.meta.url), 'utf8');

test('macOS migrates the old background login item and starts the bundled bridge with the app', () => {
  const ensure = source.split('fn ensure_bridge_runtime_blocking(')[1].split('#[tauri::command]')[0];
  assert.match(ensure, /remove_legacy_bridge_autostart\(&runtime_paths\)/);
  assert.match(ensure, /#\[cfg\(not\(target_os = "macos"\)\)\][\s\S]*?install_bridge_autostart/);
  const cleanup = source.split('fn remove_legacy_bridge_autostart(')[1].split('fn stop_legacy_bridge_runtime(')[0];
  assert.match(cleanup, /BRIDGE_LAUNCH_AGENT_LABEL/);
  assert.match(cleanup, /runtime_paths\.launch_script_path/);
  assert.match(cleanup, /stop_bridge_launch_agent\(runtime_paths\)/);
  assert.match(cleanup, /fs::remove_file/);
  const launch = source.split('fn launch_bridge_runtime(')[1].split('#[cfg(unix)]')[0];
  assert.match(launch, /#\[cfg\(target_os = "macos"\)\][\s\S]*?return Err\(direct_failure\)/);
});
