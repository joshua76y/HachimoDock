/**
 * [Input] Static device-control guide content for the first-launch + re-openable
 *         modal in DeviceDashboard.
 * [Output] Card data + storage key + canonical labels used by DeviceGuideModal,
 *          including compact screen/physical-control labels, all twelve P4
 *          gestures, 1红-confirm/2黄-page-toggle/3蓝-back defaults, and
 *          install-time widget button functions.
 * [Pos] lib helper for pc/src/DeviceGuideModal.jsx
 * [Sync] If `firmware/main/pet_p4_input.c` or legacy device input maps
 *        change meaning, update CARDS here. No hardcoded copy in the JSX.
 */

import {
  ONBOARDING_PAGE_IDS,
  onboardingStorageKey,
} from "./onboarding-state.js";

// localStorage key — single source of truth so we don't drift if the modal is
// opened/closed/reset from multiple places later.
export const DEVICE_GUIDE_SEEN_KEY = onboardingStorageKey(ONBOARDING_PAGE_IDS.DEVICE);

// Canonical labels for the physical controls. Used by every card so the
// emoji + name stays consistent across the carousel.
export const CONTROLS = {
  encoder: { emoji: "旋", shortLabel: "旋钮", name: "屏幕前编码旋钮" },
  touch: { emoji: "屏", shortLabel: "屏幕", name: "触摸屏" },
  p4Joystick: { emoji: "杆", shortLabel: "摇杆", name: "ESP32-P4 四向摇杆" },
  sw1: { emoji: "1", shortLabel: "1红", name: "1红（红色键·上）" },
  sw2: { emoji: "2", shortLabel: "2黄", name: "2黄（黄色键·左）" },
  sw3: { emoji: "3", shortLabel: "3蓝", name: "3蓝（蓝色键·下）" },
  sw4: { emoji: "4", shortLabel: "4绿", name: "4绿（绿色键·右）" },
  boot: { emoji: "B", shortLabel: "B键", name: "B键（BOOT）" },
};

// Canonical labels for the two device screen pages. Source-of-truth mapping
// from board-runtime src/screen_page.c (main = pet animation, stats = widget).
export const SCREENS = {
  main: { icon: "pet", name: "桌宠主屏", id: "main" },
  components: { icon: "components", name: "组件菜单", id: "components" },
  stats: { icon: "stats", name: "负一屏", id: "stats" },
};

// Guide cards. Keep copy short so the compact modal does not need internal scrolling.
// Each card has a title (rendered in modal header) + content (a list of rows
// or a free-form node id the modal switches on).
export const CARDS = [
  {
    id: "screen-switch",
    title: "🎉 设备绑定完成，先看下基础操作",
    shortTitle: "页面切换",
    headline: "设备屏幕有两个 \"页面\"，随时可以切换",
    canonicalControl: "encoder",
    canonicalActionText: "短按屏幕前红色编码旋钮 = 切到另一页",
    otherWays: [
      {
        control: "encoder",
        text: "转动屏幕前红色编码旋钮 — 调节系统音量",
      },
      {
        control: "touch",
        text: "屏幕滑动 — 任意方向都能触发切屏",
      },
    ],
  },
  {
    id: "controls",
    title: "🎮 设备上的可用控件",
    shortTitle: "设备控件",
    controls: [
      {
        control: "encoder",
        rows: [
          { gesture: "短按", action: "切屏 main ↔ stats" },
          { gesture: "长按", action: "重启设备运行时" },
          { gesture: "顺时针 / 逆时针旋转", action: "调节系统音量" },
          { gesture: "按住 8 秒", action: "⚠️ 重置配网（删 WiFi）", warning: true },
        ],
      },
      {
        control: "touch",
        rows: [
          { gesture: "任意方向滑动", action: "切屏" },
          { gesture: "点击 / 长按", action: "上报给客户端（统计用）" },
        ],
      },
    ],
  },
  {
    id: "widget-takeover",
    title: "🧩 装上 widget 之后，按钮功能跟着组件走",
    shortTitle: "组件按键",
    headline: "组件中心安装时可把屏幕点击/长按绑定给当前 widget；屏幕滑动仍用于切屏。",
    example: {
      name: "Token 消耗",
      rows: [
        { control: "touch", gesture: "点击", action: "查看统计拆分 / 执行主操作" },
        { control: "touch", gesture: "长按", action: "刷新或打开更多操作" },
        { control: "encoder", gesture: "旋转", action: "固定调节系统音量" },
      ],
    },
    footnotes: [
      "不同组件的按钮功能可以不同，安装前在【组件中心】的按钮功能面板里确认。",
      "每个 widget 会把 buttons.json 随安装下发，action 与 runtime/widget.json transitions 对齐。",
    ],
  },
];

export const P4_CARDS = [
  {
    id: "screen-switch",
    title: "用摇杆导航，用 2黄 切换页面",
    shortTitle: "摇杆导航",
    headline: "左右选择当前内容，2黄 在宠物与组件页面间切换。",
    screenIds: ["main", "components"],
    canonicalControl: "p4Joystick",
    canonicalActionText: "宠物界面左右切换会话气泡，组件中心左右切换组件；2黄 短按切换两个页面。",
    otherWays: [
      { control: "p4Joystick", text: "向右默认：下一个" },
      { control: "p4Joystick", text: "向左默认：上一个" },
      { control: "p4Joystick", text: "向上 / 向下默认：翻页与弹窗选择" },
      { control: "p4Joystick", text: "K（摇杆按下）短按默认：确认 / 进入" },
      { control: "p4Joystick", text: "K（摇杆按下）长按默认：暂不绑定（NES 中长按退出）" },
    ],
    gestures: [
      { gesture: "向上", action: "可独立配置" },
      { gesture: "向下", action: "可独立配置" },
      { gesture: "向左", action: "上一个" },
      { gesture: "向右", action: "下一个" },
      { gesture: "K 短按", action: "确认 / 进入" },
      { gesture: "K 长按", action: "暂不绑定" },
    ],
    supportingText: "6 个物理控件的默认动作均可在 PC 端独立调整；3蓝 短按默认承担清晰的返回路径。",
  },
  {
    id: "controls",
    title: "六颗控件，各自承担清晰角色",
    shortTitle: "六颗控件",
    headline: "短按、长按与按住互不冲突；先使用 v11 默认映射，再按习惯修改。",
    controls: [
      {
        control: "sw1",
        rows: [
          { gesture: "短按", action: "确认 / 进入" },
          { gesture: "长按", action: "暂不绑定" },
        ],
      },
      {
        control: "sw2",
        rows: [
          { gesture: "短按", action: "切换宠物/组件" },
          { gesture: "长按", action: "开始 / 结束实时对话" },
        ],
      },
      {
        control: "sw3",
        rows: [
          { gesture: "短按", action: "返回（取消）" },
          { gesture: "长按", action: "暂不绑定" },
        ],
      },
      {
        control: "sw4",
        rows: [
          { gesture: "短按", action: "暂不绑定" },
          { gesture: "按住", action: "按住说话（语音输入）" },
        ],
      },
      {
        control: "boot",
        rows: [
          { gesture: "短按", action: "可自定义（如 NES 模拟器）" },
          { gesture: "长按", action: "可独立配置" },
        ],
      },
    ],
  },
  {
    id: "widget-takeover",
    title: "把 16 个手势调成你的习惯",
    shortTitle: "个性配置",
    headline: "设备导航、组件动作与 NES 手柄分层独立，修改一个场景不会打乱全局操作。",
    example: {
      name: "推荐起点",
      rows: [
        { control: "sw1", gesture: "短按", action: "确认 / 进入" },
        { control: "sw2", gesture: "短按", action: "切换宠物/组件" },
        { control: "sw3", gesture: "短按", action: "返回 / 取消" },
        { control: "sw4", gesture: "按住", action: "按住说话（语音输入）" },
        { control: "p4Joystick", gesture: "K 短按", action: "确认 / 进入" },
        { control: "p4Joystick", gesture: "向左 / 向右", action: "上一个 / 下一个" },
      ],
    },
    footnotes: [
      "1红/2黄/3蓝/4绿、B 键的短按与长按/按住，加上摇杆六种手势，共 16 个独立入口。",
      "组件按键与 NES 模拟器按键只在对应页面生效，退出后自动恢复全局配置。",
    ],
  },
];
