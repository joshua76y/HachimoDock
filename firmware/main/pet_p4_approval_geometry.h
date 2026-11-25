#pragma once
/* Shared logical 640x480 overlay geometry; touch and renderer must agree. */
#define PET_APPROVAL_X 60
#define PET_APPROVAL_Y 64
#define PET_APPROVAL_BUTTON_Y (PET_APPROVAL_Y + 290)
#define PET_APPROVAL_BUTTON_H 46
#define PET_APPROVAL_ALLOW_X (PET_APPROVAL_X + 28)
#define PET_APPROVAL_BUTTON_W 224
#define PET_APPROVAL_DENY_X (PET_APPROVAL_ALLOW_X + PET_APPROVAL_BUTTON_W + 16)
static inline int pet_approval_button_hit(int x, int y) {
  if (y < PET_APPROVAL_BUTTON_Y || y >= PET_APPROVAL_BUTTON_Y + PET_APPROVAL_BUTTON_H) return 0;
  if (x >= PET_APPROVAL_ALLOW_X && x < PET_APPROVAL_ALLOW_X + PET_APPROVAL_BUTTON_W) return 1;
  if (x >= PET_APPROVAL_DENY_X && x < PET_APPROVAL_DENY_X + PET_APPROVAL_BUTTON_W) return 2;
  return 0;
}
