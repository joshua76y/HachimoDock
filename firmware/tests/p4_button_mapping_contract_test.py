"""End-to-end contract & C-harness tests preventing unmapped P4 button actions or missing side-rail glyphs."""

from pathlib import Path
import re
import subprocess
import tempfile


FW_ROOT = Path(__file__).resolve().parents[1]
REPO_ROOT = FW_ROOT.parent


def static_function(source: str, name: str) -> str:
    match = re.search(rf"^static\s+[^\n]+\b{re.escape(name)}\(", source, re.MULTILINE)
    assert match, f"missing {name}"
    start = match.start()
    brace = source.index("{", match.end())
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start : index + 1]
    raise AssertionError(f"unterminated {name}")


def strip_c_comments(source: str) -> str:
    source = re.sub(r"/\*.*?\*/", "", source, flags=re.S)
    return re.sub(r"//[^\n]*", "", source)


def extract_c_array_strings(source: str, func_name: str) -> list[str]:
    fn = strip_c_comments(static_function(source, func_name))
    return re.findall(r'"([^"]+)"', fn)


def extract_p4_pc_actions() -> set[str]:
    dashboard = (REPO_ROOT / "pc/src/DeviceDashboard.jsx").read_text(encoding="utf-8")
    custom_block = re.search(
        r"const P4_CUSTOM_ACTION_OPTIONS\s*=\s*\[([\s\S]*?)\];", dashboard
    )
    assert custom_block, "missing P4_CUSTOM_ACTION_OPTIONS"
    actions = set(re.findall(r'"([a-z0-9_]+)"', custom_block.group(1)))
    actions.add("voice_ptt")
    legacy_block = re.search(
        r"const LEGACY_BUTTON_FUNCTION_OPTIONS\s*=\s*\[([\s\S]*?)\];", dashboard
    )
    assert legacy_block, "missing LEGACY_BUTTON_FUNCTION_OPTIONS"
    actions.update(re.findall(r'id:\s*"([a-z0-9_]+)"', legacy_block.group(1)))
    return actions


def extract_rust_p4_actions() -> set[str]:
    rust = (REPO_ROOT / "pc/src-tauri/src/lib.rs").read_text(encoding="utf-8")
    fn = re.search(
        r"fn is_allowed_button_config_action\([^)]*\)\s*->\s*bool\s*\{([\s\S]*?)\n\}",
        rust,
    )
    assert fn, "missing is_allowed_button_config_action"
    actions = set(re.findall(r'"([a-z0-9_]+)"', fn.group(1)))
    if "realtime_chat::ACTION_ID" in fn.group(1):
        actions.add("realtime_chat")
    # Linux-board-only rotary encoder actions are not part of the ESP32-P4 contract.
    return actions - {"system_page", "system_reset", "volume_adjust"}


def extract_chrome_cjk_codepoints() -> set[int]:
    header = (FW_ROOT / "main/pet_p4_chrome_font.h").read_text(encoding="utf-8")
    match = re.search(
        r"chrome_cjk_cp\[[^\]]*\]\s*=\s*\{([\s\S]*?)\};", header
    )
    assert match, "missing chrome_cjk_cp"
    return {int(tok, 0) for tok in re.findall(r"0x[0-9A-Fa-f]+|\b\d+\b", match.group(1))}


def test_every_p4_action_is_consistent_across_pc_rust_firmware_and_side_rail():
    input_src = (FW_ROOT / "main/pet_p4_input.c").read_text(encoding="utf-8")
    chrome_src = (FW_ROOT / "main/pet_p4_panel_chrome.c").read_text(encoding="utf-8")

    fw_actions = set(extract_c_array_strings(input_src, "action_is_allowed"))
    pc_actions = extract_p4_pc_actions()
    rust_actions = extract_rust_p4_actions()

    assert pc_actions == fw_actions, (
        f"PC vs firmware action mismatch: pc_only={pc_actions - fw_actions}, fw_only={fw_actions - pc_actions}"
    )
    assert rust_actions == fw_actions, (
        f"Rust vs firmware action mismatch: rust_only={rust_actions - fw_actions}, fw_only={fw_actions - rust_actions}"
    )

    label_fn = strip_c_comments(static_function(chrome_src, "action_display_label"))
    mapped_actions = set(re.findall(r'strcmp\(action,\s*"([a-z0-9_]+)"\)', label_fn))
    missing_in_chrome = fw_actions - mapped_actions
    assert not missing_in_chrome, f"actions missing explicit side-rail label: {sorted(missing_in_chrome)}"


def test_every_non_ascii_glyph_in_panel_chrome_exists_in_chrome_font():
    chrome_src = (FW_ROOT / "main/pet_p4_panel_chrome.c").read_text(encoding="utf-8")
    code_only = strip_c_comments(chrome_src)
    literals = re.findall(r'"((?:[^"\\]|\\.)*)"', code_only)
    font_cps = extract_chrome_cjk_codepoints()

    missing: list[str] = []
    for lit in literals:
        # Ignore ESP_LOG format strings (not drawn on the LCD side rail).
        for ch in lit:
            cp = ord(ch)
            if cp >= 0x80 and cp not in font_cps:
                # Only allow non-ASCII outside chrome_font inside ESP_LOG* lines.
                missing.append(ch)
    # Filter to strings actually appearing outside ESP_LOG calls:
    rendered_lines = [
        line for line in code_only.splitlines() if "ESP_LOG" not in line
    ]
    rendered_literals = re.findall(r'"((?:[^"\\]|\\.)*)"', "\n".join(rendered_lines))
    rendered_missing = sorted(
        {ch for lit in rendered_literals for ch in lit if ord(ch) >= 0x80 and ord(ch) not in font_cps}
    )
    assert not rendered_missing, (
        f"panel chrome uses non-ASCII characters missing from pet_p4_chrome_font.h: {rendered_missing}"
    )


def test_c_harness_verifies_labels_widths_glyphs_and_gesture_fallback():
    chrome_src = (FW_ROOT / "main/pet_p4_panel_chrome.c").read_text(encoding="utf-8")
    input_src = (FW_ROOT / "main/pet_p4_input.c").read_text(encoding="utf-8")
    fw_actions = extract_c_array_strings(input_src, "action_is_allowed")

    cjk_lookup = static_function(chrome_src, "cjk_lookup")
    utf8_next = static_function(chrome_src, "utf8_next")
    text_w = static_function(chrome_src, "text_w")
    agent_name = static_function(chrome_src, "agent_display_name")
    agent_accent = static_function(chrome_src, "agent_accent")
    draw_badge = static_function(chrome_src, "draw_agent_badge")
    action_label = static_function(chrome_src, "action_display_label")
    redraw = static_function(chrome_src, "redraw")

    action_list_c = ",\n  ".join(f'"{a}"' for a in fw_actions)
    harness = f'''\
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "{FW_ROOT / "main/pet_p4_chrome_font.h"}"
#define W 160
#define H 480
#define PET_P4_INPUT_ACTION_MAX 64
#define C_BG 1
#define C_TEXT 2
#define C_DIM 3
#define C_ACCENT 4
#define C_OK 5
#define C_LINE 6
#define C_KEY_RED 7
#define C_KEY_YELLOW 8
#define C_KEY_BLUE 9
#define C_KEY_GREEN 10
#define C_KEY_NEUTRAL 11
static void put(int x,int y,unsigned short c){{(void)x;(void)y;(void)c;}}
static void fill(int x,int y,int w,int h,unsigned short c){{(void)x;(void)y;(void)w;(void)h;(void)c;}}
static void frame(int x,int y,int w,int h,unsigned short c){{(void)x;(void)y;(void)w;(void)h;(void)c;}}
static void text(const char *s,int x,int y,unsigned short c,int scale){{(void)s;(void)x;(void)y;(void)c;(void)scale;}}
static void text_center(const char *s,int x,int y,unsigned short c,int scale){{(void)s;(void)x;(void)y;(void)c;(void)scale;}}
static void draw_bars(int x,int y,int bars){{(void)x;(void)y;(void)bars;}}
static void draw_battery(int x,int y,int pct){{(void)x;(void)y;(void)pct;}}

static char row_names[6][64];
static int row_count;
static void draw_key_row(int x,int y,const char *label,const char *name,const char *gpio,unsigned short color,bool pressed){{
  (void)x;(void)y;(void)label;(void)gpio;(void)color;(void)pressed;
  if(row_count < 6) snprintf(row_names[row_count++], sizeof(row_names[0]), "%s", name);
}}

typedef struct {{ const char *event; const char *action; }} fake_binding_t;
static const fake_binding_t *g_bindings;
static size_t g_binding_count;
static bool pet_p4_input_action_for(const char *event, char *out, size_t out_size) {{
  for (size_t i = 0; i < g_binding_count; i++) {{
    if (strcmp(g_bindings[i].event, event) == 0) {{
      snprintf(out, out_size, "%s", g_bindings[i].action);
      return true;
    }}
  }}
  return false;
}}

{cjk_lookup}
{utf8_next}
{text_w}
{agent_name}
{agent_accent}
{draw_badge}
{action_label}
{redraw}

static void assert_renderable(const char *label) {{
  assert(label && label[0]);
  int w = text_w(label, 1);
  assert(w > 0 && w <= 80);
  const char *p = label;
  while (*p) {{
    uint32_t cp = utf8_next(&p);
    if (!cp) break;
    if (cp >= 0x80) assert(cjk_lookup(cp) != NULL);
  }}
}}

int main(void) {{
  static const char *const all_actions[] = {{
    {action_list_c}
  }};
  for (size_t i = 0; i < sizeof(all_actions) / sizeof(all_actions[0]); i++) {{
    const char *label = action_display_label(all_actions[i]);
    assert(strcmp(label, "已绑") != 0);
    assert_renderable(label);
  }}
  /* Fallback for unknown future actions must also render crisply, never blank. */
  assert(strcmp(action_display_label("future_unknown_action"), "已绑") == 0);
  assert_renderable(action_display_label("future_unknown_action"));

  /* Scenario 1: bottom two keys (K, B) bound to nes_emulator (short press & long press). */
  static const fake_binding_t s1[] = {{
    {{"button.1.short_press", "page_enter"}},
    {{"button.2.short_press", "component_center"}},
    {{"button.3.short_press", "page_back"}},
    {{"button.4.short_press", "disabled"}},
    {{"button.4.hold", "voice_ptt"}},
    {{"button.k.short_press", "nes_emulator"}},
    {{"button.b.short_press", "disabled"}},
    {{"button.b.long_press", "nes_emulator"}},
  }};
  g_bindings = s1; g_binding_count = sizeof(s1) / sizeof(s1[0]); row_count = 0;
  redraw("16:20","12/08 周二","USB","空闲","主页",80,3,1,0,"antigravity",0);
  assert(row_count == 6);
  assert(strcmp(row_names[0], "确认") == 0);
  assert(strcmp(row_names[1], "组件") == 0);
  assert(strcmp(row_names[2], "返回") == 0);
  assert(strcmp(row_names[3], "录音") == 0);
  assert(strcmp(row_names[4], "NES游戏") == 0);
  assert(strcmp(row_names[5], "NES游戏") == 0);

  /* Scenario 2: explicitly disabled key shows "--" instead of stale factory default. */
  static const fake_binding_t s2[] = {{
    {{"button.1.short_press", "disabled"}},
    {{"button.1.long_press", "disabled"}},
    {{"button.1.hold", "disabled"}},
    {{"button.k.short_press", "disabled"}},
    {{"button.b.short_press", "agent_next"}},
  }};
  g_bindings = s2; g_binding_count = sizeof(s2) / sizeof(s2[0]); row_count = 0;
  redraw("16:20","12/08 周二","USB","空闲","主页",80,3,1,0,"antigravity",0);
  assert(strcmp(row_names[0], "--") == 0);
  assert(strcmp(row_names[4], "--") == 0);
  assert(strcmp(row_names[5], "下Agent") == 0);

  /* Scenario 3: unconfigured keys fall back to defaults cleanly. */
  g_bindings = NULL; g_binding_count = 0; row_count = 0;
  redraw("16:20","12/08 周二","USB","空闲","主页",80,3,1,0,"antigravity",0);
  assert(strcmp(row_names[0], "确认") == 0);
  assert(strcmp(row_names[4], "确认") == 0);
  assert(strcmp(row_names[5], "--") == 0);

  /* Scenario 4: NES gameplay overrides side-rail key hints with NES controller labels. */
  g_bindings = s1; g_binding_count = sizeof(s1) / sizeof(s1[0]); row_count = 0;
  redraw("16:20","12/08 周二","USB","空闲","NES",80,3,1,0,"antigravity",0);
  assert(row_count == 6);
  assert(strcmp(row_names[0], "START") == 0);
  assert(strcmp(row_names[1], "SELECT") == 0);
  assert(strcmp(row_names[2], "B键") == 0);
  assert(strcmp(row_names[3], "A键") == 0);
  assert(strcmp(row_names[4], "长按返回") == 0);
  assert(strcmp(row_names[5], "--") == 0);
  for (int i = 0; i < 6; i++) assert_renderable(row_names[i]);

  /* Scenario 5: NES ROM picker shows picker-specific key hints. */
  row_count = 0;
  redraw("16:20","12/08 周二","USB","空闲","NES_PICK",80,3,1,0,"antigravity",0);
  assert(row_count == 6);
  assert(strcmp(row_names[0], "确认") == 0);
  assert(strcmp(row_names[1], "--") == 0);
  assert(strcmp(row_names[2], "确认") == 0);
  assert(strcmp(row_names[3], "确认") == 0);
  assert(strcmp(row_names[4], "确认/返回") == 0);
  assert(strcmp(row_names[5], "--") == 0);
  for (int i = 0; i < 6; i++) assert_renderable(row_names[i]);
  return 0;
}}
'''
    with tempfile.TemporaryDirectory() as tmp:
        c_path = Path(tmp) / "button_mapping_contract.c"
        exe_path = Path(tmp) / "button_mapping_contract"
        c_path.write_text(harness, encoding="utf-8")
        subprocess.run(
            ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", str(c_path), "-o", str(exe_path)],
            check=True,
        )
        subprocess.run([str(exe_path)], check=True)


def test_input_config_generation_and_hold_end_guard():
    input_src = (FW_ROOT / "main/pet_p4_input.c").read_text(encoding="utf-8")
    chrome_src = (FW_ROOT / "main/pet_p4_panel_chrome.c").read_text(encoding="utf-8")
    main_src = (FW_ROOT / "main/pet_p4_main.c").read_text(encoding="utf-8")

    assert "pet_p4_input_config_generation(void)" in input_src
    assert "pet_p4_input_config_generation()" in chrome_src
    assert "s_shown.input_gen == input_gen" in chrome_src
    assert 'event->gesture == PET_P4_INPUT_GESTURE_HOLD_END' in input_src
    assert 'strcmp(binding->action, "voice_ptt") != 0' in input_src
    nes_render_block = main_src.split('!strcmp(g_render_state->screen_page, "nes")', 1)[1].split("} else {", 1)[0]
    assert "pet_p4_panel_chrome_tick(" in nes_render_block
    assert "pet_p4_panel_chrome_flush()" in nes_render_block
