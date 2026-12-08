#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define PET_QUESTION_MAX_OPTIONS 6

/* A single bounded PC-rendered question page. The full question stays on the
 * desktop. The device emits one action per revision, never an answer guess. */
typedef struct {
  bool active, waiting, selected, multi_select;
  uint64_t revision;
  unsigned page_index, page_count, question_index, question_count, option_count;
  int option_index;
  char request_id[64], session_id[257], kind[16], title[97], text[385];
  unsigned option_labels_count;
  char option_labels[PET_QUESTION_MAX_OPTIONS][65];
  bool option_selected[PET_QUESTION_MAX_OPTIONS];
} pet_question_screen_t;

/* Shared geometry between renderer and touch hit-testing on the 640x480 canvas:
 * Card: x=20, y=16, w=600, h=448; inner x=42..598 (w=556). */
static inline bool pet_question_option_rect(
    const pet_question_screen_t *page, unsigned idx,
    int *rx, int *ry, int *rw, int *rh) {
  if (!page || !page->active) return false;
  unsigned count = page->option_labels_count;
  if (count == 0 || count > PET_QUESTION_MAX_OPTIONS || idx >= count) return false;
  if (page->option_index >= 0) {
    /* Option focus mode: full numbered option list at top (y=80..224). */
    if (count <= 3) {
      *rx = 42;
      *rw = 556;
      *rh = 42;
      *ry = 80 + (int)idx * 50;
    } else if (count == 4) {
      int col = (int)(idx % 2), row = (int)(idx / 2);
      *rx = 42 + col * 284;
      *rw = 272;
      *rh = 52;
      *ry = 82 + row * 62;
    } else {
      int col = (int)(idx % 2), row = (int)(idx / 2);
      *rx = 42 + col * 284;
      *rw = 272;
      *rh = 42;
      *ry = 80 + row * 50;
    }
    return true;
  }
  /* Question/detail mode: compact option preview strip below body (y=298..362). */
  if (count <= 3) {
    int gap = 10;
    int col_w = (556 - gap * (int)(count - 1)) / (int)count;
    *rx = 42 + (int)idx * (col_w + gap);
    *ry = 310;
    *rw = col_w;
    *rh = 46;
  } else {
    unsigned cols = (count + 1) / 2;
    int gap = 10;
    int col_w = (556 - gap * (int)(cols - 1)) / (int)cols;
    int col = (int)(idx % cols), row = (int)(idx / cols);
    *rx = 42 + col * (col_w + gap);
    *ry = 296 + row * 36;
    *rw = col_w;
    *rh = 30;
  }
  return true;
}

/* Bottom bar has ONLY 2 wide buttons (no redundant prev/next buttons):
 *   1 = left  (x=42..308,  y=398..444): cancel (single) / select (multi)
 *   2 = right (x=332..598, y=398..444): confirm
 *   100..105 = direct option pill tap ("pick:0".."pick:5") */
static inline int pet_question_button_hit_for(const pet_question_screen_t *page, int x, int y) {
  if (y >= 398 && y < 444) {
    if (x >= 42 && x < 308) return 1;
    if (x >= 332 && x < 598) return 2;
    return 0;
  }
  if (page && page->active && page->option_labels_count > 0) {
    for (unsigned i = 0; i < page->option_labels_count && i < PET_QUESTION_MAX_OPTIONS; ++i) {
      int rx = 0, ry = 0, rw = 0, rh = 0;
      if (pet_question_option_rect(page, i, &rx, &ry, &rw, &rh) &&
          x >= rx && x < rx + rw && y >= ry && y < ry + rh) {
        return 100 + (int)i;
      }
    }
  }
  return 0;
}

static inline int pet_question_button_hit(int x, int y) {
  return pet_question_button_hit_for(NULL, x, y);
}

static inline bool pet_question_can_confirm(const pet_question_screen_t *page) {
  if (!page || !page->active) return false;
  if (page->multi_select) {
    if (page->selected) return true;
    unsigned limit = page->option_labels_count <= PET_QUESTION_MAX_OPTIONS
      ? page->option_labels_count : PET_QUESTION_MAX_OPTIONS;
    for (unsigned i = 0; i < limit; ++i) {
      if (page->option_selected[i]) return true;
    }
    return false;
  }
  return page->option_index >= 0;
}

static inline const char *pet_question_press_action(const pet_question_screen_t *page) {
  return page && page->multi_select ? "select" : "confirm";
}

static inline const char *pet_question_touch_action(const pet_question_screen_t *page, int button) {
  static const char *const k_picks[PET_QUESTION_MAX_OPTIONS] = {
    "pick:0", "pick:1", "pick:2", "pick:3", "pick:4", "pick:5"
  };
  if (button == 1) return (page && page->multi_select && page->option_index >= 0) ? "select" : "cancel";
  if (button == 2) return pet_question_can_confirm(page) ? "confirm" : NULL;
  if (button >= 100 && button < 100 + PET_QUESTION_MAX_OPTIONS) {
    unsigned idx = (unsigned)(button - 100);
    if (page && idx < page->option_count) return k_picks[idx];
  }
  return NULL;
}

static inline bool pet_question_text_valid(const char *s, size_t cap, bool required) {
  return s && memchr(s, '\0', cap) != NULL && (!required || s[0] != '\0');
}

static inline bool pet_question_screen_update(pet_question_screen_t *current, const pet_question_screen_t *page) {
  if (!current || !page || !page->active || !page->revision ||
      !pet_question_text_valid(page->request_id, sizeof(page->request_id), true) ||
      !pet_question_text_valid(page->session_id, sizeof(page->session_id), true) ||
      !pet_question_text_valid(page->kind, sizeof(page->kind), true) ||
      !pet_question_text_valid(page->title, sizeof(page->title), false) ||
      !pet_question_text_valid(page->text, sizeof(page->text), true) ||
      !page->page_count || page->page_count > 512 || page->page_index >= page->page_count ||
      !page->question_count || page->question_count > 3 || page->question_index >= page->question_count ||
      page->option_count > PET_QUESTION_MAX_OPTIONS ||
      page->option_labels_count > PET_QUESTION_MAX_OPTIONS ||
      page->option_index < -1 ||
      (page->option_index >= 0 && (unsigned)page->option_index >= page->option_count)) return false;
  const bool option = !strcmp(page->kind, "option") || !strcmp(page->kind, "option_detail");
  if ((!option && strcmp(page->kind, "header") && strcmp(page->kind, "question") && strcmp(page->kind, "detail")) ||
      (option != (page->option_index >= 0))) return false;
  if (current->active && (strcmp(current->request_id, page->request_id) ||
      strcmp(current->session_id, page->session_id) || page->revision <= current->revision)) return false;
  *current = *page;
  current->waiting = false;
  return true;
}

static inline bool pet_question_screen_action(pet_question_screen_t *current, const char *action) {
  if (!current || !current->active || !action || (current->waiting && strcmp(action, "cancel"))) return false;
  bool is_pick = strncmp(action, "pick:", 5) == 0 && action[5] >= '0' && action[5] <= '5' && action[6] == '\0'
      && (unsigned)(action[5] - '0') < current->option_count;
  if ((!strcmp(action, "next") && current->page_index + 1 < current->page_count) ||
      (!strcmp(action, "previous") && (current->page_index > 0 || current->question_index > 0)) ||
      (!strcmp(action, "select") && current->option_index >= 0) ||
      is_pick ||
      (!strcmp(action, "confirm") && pet_question_can_confirm(current)) ||
      !strcmp(action, "cancel")) {
    current->waiting = true;
    return true;
  }
  return false;
}

static inline bool pet_question_screen_clear(pet_question_screen_t *current, const char *request_id) {
  if (!current || !current->active || !request_id || strcmp(current->request_id, request_id)) return false;
  memset(current, 0, sizeof(*current));
  return true;
}
