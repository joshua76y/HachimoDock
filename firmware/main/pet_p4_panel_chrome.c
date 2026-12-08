/*
 * [Input] 运行时状态 / 宿主墙钟 / 电池电压。
 * [Output] 160x480 横屏状态栏的 RGB565 绘制与 270 度旋转推送。
 * [Pos] 面板 640~799 行的独占区域，不参与内容区每帧旋转。
 * [Sync] 文案字库由 tools/gen_chrome_font.py 生成 pet_p4_chrome_font.h。
 */

#include "pet_p4_panel_chrome.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_log.h"

#include "pet_p4_chrome_font.h"
#include "pet_p4_battery_core.h"
#include "pet_p4_input.h"
#include "pet_p4_lcd.h"
#include "pet_p4_nes.h"
#include "pet_p4_protocol.h"
#include "pet_p4_wifi_bsp.h"

static const char *TAG = "chrome";

#define W PET_P4_CHROME_W
#define H PET_P4_CHROME_H

/* 配色（RGB565）：深底 + 暖色强调，和内容区的深空调性一致 */
#define C_BG      0x10C4u  /* #10141C 左右 */
#define C_PANEL   0x1906u
#define C_TEXT    0xEF9Eu
#define C_DIM     0x8C92u
#define C_ACCENT  0xEB32u  /* 暖橙 */
#define C_OK      0x3C4Fu
#define C_LINE    0x3186u
/* 按键识别色：方框填充物理键颜色（1红 2黄 3蓝 4绿），K/B 用中性灰 */
#define C_KEY_RED    0xF800u
#define C_KEY_YELLOW 0xFFE0u
#define C_KEY_BLUE   0x021Fu
#define C_KEY_GREEN  0x07E0u
#define C_KEY_NEUTRAL 0x5AEBu
#define C_KEY_WHITE  0xFFFFu

static uint16_t *s_bar;   /* 160x480 横屏画布 */
static uint16_t *s_rot;   /* 480x160 旋转后缓冲 */
static bool s_dirty = true;
static bool s_ready;

/* 上次画上去的值，用来判断要不要重画 */
static struct {
  char clock[8];
  char date[16];
  char net[20];
  char state[20];
  char page[12];
  char agent[PET_P4_AGENT_MAX];
  int batt;
  int bars;
  int host;            /* 主机（PC）在线 0/1 */
  unsigned int keys;   /* 按键实时电平位图：bit i = 第 i 个键按下（低电平有效） */
  unsigned int unread;
  unsigned int input_gen; /* 按键配置代次：PC 同步配置后立即重绘侧栏 */
} s_shown = {.batt = -999, .bars = -1, .keys = 0xFFFFFFFFu, .input_gen = 0};

/* ── 基础绘制 ─────────────────────────────────────────────────────── */

static inline void put(int x, int y, uint16_t c) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  s_bar[(size_t) y * W + x] = c;
}

static void fill(int x, int y, int w, int h, uint16_t c) {
  for (int yy = y; yy < y + h; yy += 1)
    for (int xx = x; xx < x + w; xx += 1) put(xx, yy, c);
}

static void frame(int x, int y, int w, int h, uint16_t c) {
  for (int xx = x; xx < x + w; xx += 1) { put(xx, y, c); put(xx, y + h - 1, c); }
  for (int yy = y; yy < y + h; yy += 1) { put(x, yy, c); put(x + w - 1, yy, c); }
}

/* ASCII 8x16，MSB 在左 */
static int draw_ascii(char ch, int x, int y, uint16_t c, int scale) {
  int idx = (unsigned char) ch - CHROME_ASCII_FIRST;
  if (idx < 0 || idx >= CHROME_ASCII_COUNT) return 8 * scale;
  const uint8_t *rows = chrome_ascii_bits[idx];
  for (int ry = 0; ry < 16; ry += 1) {
    uint8_t bits = rows[ry];
    for (int rx = 0; rx < 8; rx += 1) {
      if ((bits >> (7 - rx)) & 1) fill(x + rx * scale, y + ry * scale, scale, scale, c);
    }
  }
  return 8 * scale;
}

/* 中文字形查表：线性扫描（只有几十个字，比二分还快） */
static const uint8_t *cjk_lookup(uint32_t cp) {
  for (int i = 0; i < CHROME_CJK_COUNT; i += 1) {
    if (chrome_cjk_cp[i] == cp) return chrome_cjk_bits[i];
  }
  return NULL;
}

static int draw_cjk(uint32_t cp, int x, int y, uint16_t c) {
  const uint8_t *g = cjk_lookup(cp);
  if (!g) {
    draw_ascii('?', x + 4, y, c, 1);
    return 16;
  }
  for (int ry = 0; ry < 16; ry += 1) {
    uint16_t bits = (uint16_t) ((g[ry * 2] << 8) | g[ry * 2 + 1]);
    for (int rx = 0; rx < 16; rx += 1) {
      if ((bits >> (15 - rx)) & 1) put(x + rx, y + ry, c);
    }
  }
  return 16;
}

/* 极简 UTF-8 解码（只处理 1~3 字节，够用） */
static uint32_t utf8_next(const char **p) {
  const unsigned char *s = (const unsigned char *) *p;
  if (!s || !*s) return 0;
  if (s[0] < 0x80) { *p += 1; return s[0]; }
  if ((s[0] & 0xE0) == 0xC0 && s[1]) { *p += 2; return ((s[0] & 0x1F) << 6) | (s[1] & 0x3F); }
  if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
    *p += 3;
    return ((uint32_t) (s[0] & 0x0F) << 12) | ((uint32_t) (s[1] & 0x3F) << 6) | (s[2] & 0x3F);
  }
  *p += 1;
  return '?';
}

static int text_w(const char *s, int scale) {
  int w = 0;
  const char *p = s;
  while (*p) {
    uint32_t cp = utf8_next(&p);
    if (!cp) break;
    w += (cp < 0x80 ? 8 * scale : 16);
    if (cp < 0x80) w += scale;   /* 半角之间的 1px 间距 */
  }
  return w;
}

static void text(const char *s, int x, int y, uint16_t c, int scale) {
  const char *p = s;
  int cx = x;
  while (*p) {
    uint32_t cp = utf8_next(&p);
    if (!cp) break;
    if (cp < 0x80) {
      cx += draw_ascii((char) cp, cx, y, c, scale) + scale;
    } else {
      cx += draw_cjk(cp, cx, y, c);
    }
  }
}

static void text_center(const char *s, int cx, int y, uint16_t c, int scale) {
  text(s, cx - text_w(s, scale) / 2, y, c, scale);
}

/* ── 小组件 ───────────────────────────────────────────────────────── */

static void draw_battery(int x, int y, int pct) {
  frame(x, y, 30, 15, C_TEXT);
  fill(x + 30, y + 5, 3, 6, C_TEXT);
  if (pct >= 0) {
    int inner = (28 * (pct > 100 ? 100 : pct)) / 100;
    if (inner > 0) fill(x + 1, y + 1, inner, 13, pct <= 20 ? C_ACCENT : C_OK);
  }
}

static void draw_bars(int x, int y, int bars) {
  for (int i = 0; i < 4; i += 1) {
    int h = 3 + i * 3;
    fill(x + i * 5, y + 12 - h, 3, h, i < bars ? C_TEXT : C_LINE);
  }
}

/* The panel font only needs stable, product-facing ASCII labels here.  Keep
 * the protocol ID private so an unknown future channel cannot overflow the
 * narrow side rail or render as missing glyphs. */
static const char *agent_display_name(const char *agent) {
  if (!agent || !agent[0]) return "WAITING";
  if (!strcmp(agent, "codex")) return "CODEX";
  if (!strcmp(agent, "claude-code")) return "CLAUDE";
  if (!strcmp(agent, "openclaw")) return "OPENCLAW";
  if (!strcmp(agent, "mimocode")) return "MIMOCODE";
  if (!strcmp(agent, "deepseek-harness")) return "DEEPSEEK";
  if (!strcmp(agent, "workbuddy")) return "WORKBUDDY";
  if (!strcmp(agent, "antigravity")) return "ANTIGRAVITY";
  if (!strcmp(agent, "gemini-app")) return "GEMINI";
  return "AGENT";
}

static uint16_t agent_accent(const char *agent) {
  if (!strcmp(agent ? agent : "", "codex")) return C_OK;
  if (!strcmp(agent ? agent : "", "claude-code")) return C_ACCENT;
  if (!strcmp(agent ? agent : "", "openclaw")) return C_KEY_BLUE;
  if (!strcmp(agent ? agent : "", "deepseek-harness")) return C_KEY_YELLOW;
  if (!strcmp(agent ? agent : "", "workbuddy")) return C_KEY_GREEN;
  if (!strcmp(agent ? agent : "", "antigravity")) return C_KEY_BLUE;
  if (!strcmp(agent ? agent : "", "gemini-app")) return C_ACCENT;
  return C_DIM;
}

static const char *followed_agent_for_badge(const pet_p4_runtime_state_t *state) {
  if (!state) return "";
  return state->followed_agent[0] ? state->followed_agent : state->active_agent;
}

/* A compact neutral robot mark makes the followed channel scannable without
 * pretending to reproduce third-party product logos. */
static void draw_agent_badge(const char *agent, unsigned int unread) {
  const int x = 14, y = 442;
  const uint16_t accent = agent_accent(agent);
  fill(14, 414, W - 28, 1, C_LINE);
  text("AGENT", x, 423, C_DIM, 1);
  if (unread) {
    /* Envelope: a quiet indicator that another Agent has unseen activity. */
    frame(120, 423, 20, 13, C_ACCENT);
    for (int i = 0; i < 8; i++) { put(121 + i, 424 + i / 2, C_ACCENT); put(138 - i, 424 + i / 2, C_ACCENT); }
  }
  frame(x + 1, y + 3, 25, 19, accent);
  fill(x + 12, y, 3, 4, accent);       /* antenna */
  fill(x + 5, y + 9, 4, 4, accent);    /* left eye */
  fill(x + 18, y + 9, 4, 4, accent);   /* right eye */
  fill(x + 9, y + 17, 9, 2, accent);   /* mouth */
  text(agent_display_name(agent), x + 36, y + 5, C_TEXT, 1);
}

/* 按键行：方框直接填充物理键颜色（1红/2黄/3蓝/4绿，K/B 中性灰），
 * 框内是键名、右侧是用途与 GPIO 号。按下时方框反白（白底+键色字），
 * 用途文字提亮——按哪个键看哪个方框立刻反白，就是接线自检。 */
static void draw_key_row(int x, int y, const char *label, const char *name,
                         const char *gpio, uint16_t color, bool pressed) {
  /* 按 RGB565 感知亮度选文字色：亮底（黄/绿）用深色字，暗底（红/蓝/灰）用亮色字 */
  const unsigned int luma =
    ((color >> 11) & 0x1Fu) * 3u + ((color >> 5) & 0x3Fu) * 3u + (color & 0x1Fu);
  const uint16_t base_fg = (luma >= 160u) ? C_BG : C_TEXT;
  if (pressed) {
    fill(x, y, 19, 19, C_KEY_WHITE);
    frame(x, y, 19, 19, color);
    text_center(label, x + 9, y + 2, color, 1);
    text(name, x + 25, y + 2, C_KEY_WHITE, 1);
    text(gpio, x + 112, y + 2, C_TEXT, 1);
    return;
  }
  fill(x, y, 19, 19, color);
  text_center(label, x + 9, y + 2, base_fg, 1);
  text(name, x + 25, y + 2, C_DIM, 1);
  text(gpio, x + 112, y + 2, C_DIM, 1);
}

/* 将按键动作 ID 映射为侧栏短标签（宽度 <= 72px，所有非 ASCII 字均由
 * tools/gen_chrome_font.py 收录到 pet_p4_chrome_font.h，禁止 silent 空白）。 */
static const char *action_display_label(const char *action) {
  if (!action || !action[0] || !strcmp(action, "disabled")) return "--";
  if (!strcmp(action, "page_enter")) return "确认";
  if (!strcmp(action, "component_center")) return "组件";
  if (!strcmp(action, "page_back")) return "返回";
  if (!strcmp(action, "voice_ptt")) return "录音";
  if (!strcmp(action, "realtime_chat")) return "对话";
  if (!strcmp(action, "nes_emulator")) return "NES游戏";
  if (!strcmp(action, "session_next")) return "下会话";
  if (!strcmp(action, "session_previous")) return "上会话";
  if (!strcmp(action, "agent_next")) return "下Agent";
  if (!strcmp(action, "agent_previous")) return "上Agent";
  if (!strcmp(action, "agent_prompt")) return "发指令";
  if (!strcmp(action, "session_clear")) return "清消息";
  if (!strcmp(action, "message_page_previous")) return "上翻页";
  if (!strcmp(action, "message_page_next")) return "下翻页";
  if (!strcmp(action, "dsh_interrupt")) return "打断";
  if (!strcmp(action, "agent_enter")) return "继续";
  if (!strcmp(action, "miniapp_screen_tap")) return "点屏";
  if (!strcmp(action, "miniapp_screen_long_press")) return "长按屏";
  if (!strcmp(action, "miniapp_action")) return "组件键";
  if (!strcmp(action, "page_toggle")) return "切页";
  if (!strcmp(action, "page_main")) return "主页";
  if (!strcmp(action, "page_app")) return "应用";
  return "已绑";
}

/* ── 数据换算 ─────────────────────────────────────────────────────── */

/* epoch ms → 北京时间（UTC+8）时/分、月/日、星期 */
static void split_local_time(unsigned long long epoch_ms, char *clock, size_t ck,
                             char *date, size_t dt) {
  if (epoch_ms == 0) {
    snprintf(clock, ck, "--:--");
    snprintf(date, dt, "--/--");
    return;
  }
  unsigned long long secs = epoch_ms / 1000ULL + 8ULL * 3600ULL;
  unsigned int sod = (unsigned int) (secs % 86400ULL);
  unsigned long long days = secs / 86400ULL;

  int hh = (int) (sod / 3600), mm = (int) ((sod / 60) % 60);
  /* 1970-01-01 是周四；蔡勒式太绕，这里直接算儒略日余数 */
  int weekday = (int) ((days + 4ULL) % 7ULL);   /* 0=周日 */
  static const char *const wd[] = {"日", "一", "二", "三", "四", "五", "六"};

  /* 公历年月日换算（days since 1970-01-01） */
  unsigned long long z = days + 719468ULL;
  unsigned long long era = z / 146097ULL;
  unsigned int doe = (unsigned int) (z - era * 146097ULL);
  unsigned int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  unsigned int y = (unsigned int) (yoe + era * 400ULL);
  unsigned int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned int mp = (5 * doy + 2) / 153;
  unsigned int d = doy - (153 * mp + 2) / 5 + 1;
  unsigned int m = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) y += 1;

  snprintf(clock, ck, "%02d:%02d", hh, mm);
  snprintf(date, dt, "%02u/%02u 周%s", m, d, wd[weekday]);
}

static const char *state_word(const pet_p4_runtime_state_t *st, bool connected) {
  if (st->conversation_state[0] && strcmp(st->conversation_state, "ended") != 0) return "对话中";
  const char *s = st->current_state;
  if (!s[0]) return connected ? "空闲" : "断开";
  if (!strcmp(s, "running") || !strcmp(s, "thinking")) return "工作中";
  if (!strcmp(s, "done")) return "完成";
  if (!strcmp(s, "error")) return "错误";
  if (!strcmp(s, "idle")) return "空闲";
  if (!strcmp(s, "waiting")) return "等待";
  return s;   /* 未知状态原样显示（走 ASCII 路径） */
}

static const char *page_word(const pet_p4_runtime_state_t *st) {
  if (!strcmp(st->screen_page, "components")) return "组件";
  if (!strcmp(st->screen_page, "app")) return "应用";
  if (!strcmp(st->screen_page, "nes")) {
    if (pet_p4_nes_active() && pet_p4_nes_picker_active()) return "NES_PICK";
    return "NES";
  }
  return "主页";
}

/* ── 整幅重绘 ─────────────────────────────────────────────────────── */

static void redraw(const char *clock, const char *date, const char *net,
                   const char *state, const char *page, int batt, int bars,
                   int host_online, unsigned int keys, const char *agent, unsigned int unread) {
  fill(0, 0, W, H, C_BG);

  /* 精简版：只留时间/日期/网络/电量/按键。
   * 「主机」「状态」「页面」三行信息密度低、屏幕上本来就看得出来，已移除；
   * 腾出的空间给时钟和按键区。 */
  text_center(clock, W / 2, 16, C_TEXT, 2);
  text_center(date, W / 2, 56, C_DIM, 1);
  fill(14, 82, W - 28, 1, C_LINE);

  draw_bars(16, 92, bars);
  text(net, 44, 90, C_TEXT, 1);

  fill(14, 118, W - 28, 1, C_LINE);

  text("电量", 14, 130, C_DIM, 1);
  draw_battery(14, 154, batt);
  if (batt >= 0) {
    /* Keep this safe even when a host/test caller supplies an unchecked int.
     * A signed 32-bit decimal value plus '%' and NUL needs 13 bytes. */
    char buf[16];
    snprintf(buf, sizeof(buf), "%d%%", batt);
    text(buf, 54, 153, C_TEXT, 1);
  } else {
    text("--", 54, 153, C_TEXT, 1);   /* 电池状态未知，并不能证明 USB 供电 */
  }

  fill(14, 186, W - 28, 1, C_LINE);

  const bool nes_play = page && strcmp(page, "NES") == 0;
  const bool nes_pick = page && strcmp(page, "NES_PICK") == 0;
  text((nes_play || nes_pick) ? "NES按键" : "按键", 14, 196,
       (nes_play || nes_pick) ? C_ACCENT : C_DIM, 1);
  /* 接线自检视图（物理命名）：方框填键色 —— 1红 2黄 3蓝 4绿，K=摇杆按下
   * （中性灰），B=BOOT（中性灰）。框内键名、右侧用途 + 实际 GPIO 号，
   * 按下时方框反白。 */
  static const char *const labels[] = {"1", "2", "3", "4", "K", "B"};
  /* 侧栏用途跟着设备当前绑定走，不再写死 —— 同步配置后这里立刻变化。
   * 进入 NES 模拟器后，按键由模拟器独立接管，侧栏切换为对应的 NES 手柄/选卡定义。 */
  static const char *const key_events[] = {
    "button.1.short_press", "button.2.short_press", "button.3.short_press",
    "button.4.short_press", "button.k.short_press", "button.b.short_press",
  };
  static const char *const key_long_events[] = {
    "button.1.long_press", "button.2.long_press", "button.3.long_press",
    "button.4.long_press", "button.k.long_press", "button.b.long_press",
  };
  static const char *const key_hold_events[] = {
    "button.1.hold", "button.2.hold", "button.3.hold",
    "button.4.hold", "button.k.hold", "button.b.hold",
  };
  static const char *const key_default_names[] = {"确认", "组件", "返回", "录音", "确认", "--"};
  static const char *const nes_play_names[] = {"START", "SELECT", "B键", "A键", "长按返回", "--"};
  static const char *const nes_pick_names[] = {"确认", "--", "确认", "确认", "确认/返回", "--"};
  const char *names[6];
  if (nes_play) {
    for (int i = 0; i < 6; i += 1) names[i] = nes_play_names[i];
  } else if (nes_pick) {
    for (int i = 0; i < 6; i += 1) names[i] = nes_pick_names[i];
  } else {
    for (int i = 0; i < 6; i += 1) {
      char action[PET_P4_INPUT_ACTION_MAX] = {0};
      bool configured = false;
      bool found_active = false;
      const char *const candidates[3] = {
        key_events[i], key_long_events[i], key_hold_events[i]
      };
      for (int g = 0; g < 3; g += 1) {
        memset(action, 0, sizeof(action));
        if (pet_p4_input_action_for(candidates[g], action, sizeof(action))) {
          configured = true;
          if (action[0] && strcmp(action, "disabled") != 0) {
            found_active = true;
            break;
          }
        }
      }
      if (found_active) {
        names[i] = action_display_label(action);
      } else if (configured) {
        names[i] = "--";
      } else {
        names[i] = key_default_names[i];
      }
    }
  }
  static const char *const gpios[] = {"29", "30", "25", "24", "28", "35"};
  static const uint16_t colors[] = {
    C_KEY_RED, C_KEY_YELLOW, C_KEY_BLUE, C_KEY_GREEN, C_KEY_NEUTRAL, C_KEY_NEUTRAL
  };
  /* 实测：画布 y 递增在屏幕上就是从上到下，正序即 1红 在最上。 */
  static const int bits[] = {0, 1, 2, 3, 4, 5};
  for (int i = 0; i < 6; i += 1) {
    draw_key_row(14, 224 + i * 30, labels[i], names[i], gpios[i], colors[i],
                 (keys & (1u << bits[i])) != 0);
  }

  draw_agent_badge(agent, unread);
  fill(0, H - 1, W, 1, C_LINE);
}

/* ── 对外接口 ─────────────────────────────────────────────────────── */

esp_err_t pet_p4_panel_chrome_init(void) {
  if (s_ready) return ESP_OK;
  s_bar = (uint16_t *) heap_caps_calloc((size_t) W * H, sizeof(uint16_t),
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_bar) s_bar = (uint16_t *) heap_caps_calloc((size_t) W * H, sizeof(uint16_t),
                                                    MALLOC_CAP_8BIT);
  s_rot = (uint16_t *) heap_caps_calloc((size_t) 480 * 160, sizeof(uint16_t),
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_rot) s_rot = (uint16_t *) heap_caps_calloc((size_t) 480 * 160, sizeof(uint16_t),
                                                    MALLOC_CAP_8BIT);
  if (!s_bar || !s_rot) {
    if (s_bar) { heap_caps_free(s_bar); s_bar = NULL; }
    if (s_rot) { heap_caps_free(s_rot); s_rot = NULL; }
    ESP_LOGE(TAG, "状态栏缓冲分配失败");
    return ESP_ERR_NO_MEM;
  }
  fill(0, 0, W, H, C_BG);
  s_ready = true;
  s_dirty = true;
  ESP_LOGI(TAG, "侧栏缓冲就绪 %dx%d", W, H);
  return ESP_OK;
}

void pet_p4_panel_chrome_tick(const pet_p4_runtime_state_t *state, unsigned long long now_ms) {
  if (!state) return;
  if (!s_ready && pet_p4_panel_chrome_init() != ESP_OK) return;

  char clock[8], date[16];
  /* 时间来源优先级：PC 心跳锚点 → SNTP/系统时钟 → 占位 */
  unsigned long long wall_ms = pet_p4_host_wall_clock_ms(now_ms);
  if (!wall_ms) {
    time_t sys_now = time(NULL);
    if (sys_now > 1700000000) wall_ms = (unsigned long long) sys_now * 1000ULL;
  }
  split_local_time(wall_ms, clock, sizeof(clock), date, sizeof(date));

  const bool connected = state->host_last_seen_ms > 0 &&
                         now_ms >= state->host_last_seen_ms &&
                         now_ms - state->host_last_seen_ms < 5000ULL;
  const bool wifi_up = pet_p4_wifi_is_connected();
  char wifi_label[20];
  pet_p4_wifi_describe(wifi_label, sizeof(wifi_label));
  const char *net = wifi_label[0] ? wifi_label : (connected ? "USB" : "断开");
  const int bars = wifi_up ? 3 : (connected ? 3 : 0);
  const char *word = state_word(state, connected);
  if (!connected) word = wifi_up ? "等待" : "断开";
  const char *page = page_word(state);
  const char *agent = followed_agent_for_badge(state);
  const int batt = pet_p4_battery_percent(pet_p4_battery_millivolts());
  const int host_online = connected ? 1 : 0;

  /* 按键实时电平（自检用）：低位=按下，打包成位图，变化才重绘 */
  int levels[6] = {0};
  pet_p4_input_gpio_levels(levels);
  unsigned int keys = 0;
  for (int i = 0; i < 6; i += 1) {
    if (levels[i] == 0) keys |= 1u << i;
  }

  const unsigned int input_gen = pet_p4_input_config_generation();

  if (strcmp(s_shown.clock, clock) == 0 && strcmp(s_shown.date, date) == 0 &&
      strcmp(s_shown.net, net) == 0 && strcmp(s_shown.state, word) == 0 &&
      strcmp(s_shown.page, page) == 0 && s_shown.batt == batt && s_shown.bars == bars &&
      strcmp(s_shown.agent, agent) == 0 && s_shown.host == host_online && s_shown.keys == keys &&
      s_shown.unread == state->unread_other_agents && s_shown.input_gen == input_gen) {
    return;
  }

  snprintf(s_shown.clock, sizeof(s_shown.clock), "%s", clock);
  snprintf(s_shown.date, sizeof(s_shown.date), "%s", date);
  snprintf(s_shown.net, sizeof(s_shown.net), "%s", net);
  snprintf(s_shown.state, sizeof(s_shown.state), "%s", word);
  snprintf(s_shown.page, sizeof(s_shown.page), "%s", page);
  snprintf(s_shown.agent, sizeof(s_shown.agent), "%s", agent);
  s_shown.batt = batt;
  s_shown.bars = bars;
  s_shown.host = host_online;
  s_shown.keys = keys;
  s_shown.unread = state->unread_other_agents;
  s_shown.input_gen = input_gen;

  redraw(clock, date, net, word, page, batt, bars, host_online, keys, agent, state->unread_other_agents);
  s_dirty = true;
}

void pet_p4_panel_chrome_flush(void) {
  if (!s_ready || !s_dirty) return;

  /* 270 度旋转，与内容区同一套映射：panel_x = 479 - y，panel_y = 640 + x */
  for (int y = 0; y < H; y += 1) {
    const uint16_t *src = s_bar + (size_t) y * W;
    const int px = (H - 1) - y;
    for (int x = 0; x < W; x += 1) {
      s_rot[(size_t) x * 480 + px] = src[x];
    }
  }

  esp_err_t err = pet_p4_lcd_draw_rgb565(0, PET_P4_CHROME_PANEL_Y, 480, W, s_rot);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "侧栏推送失败: %s", esp_err_to_name(err));
    return;   /* 保持 dirty，下帧重试 */
  }
  s_dirty = false;
}

const uint16_t *pet_p4_panel_chrome_screen_pixels(void) {
  return s_rot;
}

bool pet_p4_panel_chrome_dirty(void) {
  return s_dirty;
}
