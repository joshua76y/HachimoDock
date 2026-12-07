#pragma once

/* GPIO20 measures the battery through a 200k/100k divider. */
static inline int pet_p4_battery_pack_mv(int adc_mv) {
  return adc_mv < 0 ? -1 : adc_mv * 3;
}

/* The disconnected divider was observed floating near 3375 mV.  A low
 * reading is therefore ambiguous, not evidence of USB power. */
static inline int pet_p4_battery_percent(int mv) {
  static const int v[] = {3300, 3600, 3700, 3800, 3900, 4000, 4100, 4200};
  static const int p[] = {   0,   20,   40,   60,   75,   85,   95,  100};
  if (mv < 3450) return -1;
  if (mv >= v[7]) return 100;
  for (int i = 1; i < 8; ++i) {
    if (mv <= v[i]) return p[i - 1] + (mv - v[i - 1]) * (p[i] - p[i - 1]) / (v[i] - v[i - 1]);
  }
  return 100;
}
