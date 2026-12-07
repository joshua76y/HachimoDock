#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* A single bounded PC-rendered question page. The full question stays on the
 * desktop. The device emits one action per revision, never an answer guess. */
typedef struct {
  bool active, waiting, selected, multi_select;
  uint64_t revision;
  unsigned page_index, page_count, question_index, question_count, option_count;
  int option_index;
  char request_id[64], session_id[257], kind[16], text[97];
} pet_question_screen_t;

static inline int pet_question_button_hit(int x, int y) {
  if (y < 354 || y >= 400 || x < 88) return 0;
  int offset = x - 88, index = offset / 118;
  return index < 4 && offset % 118 < 108 ? index + 1 : 0;
}

static inline const char *pet_question_press_action(const pet_question_screen_t *page) {
  return page && page->multi_select ? "select" : "confirm";
}

static inline const char *pet_question_touch_action(const pet_question_screen_t *page, int button) {
  if (button == 1) return "previous";
  if (button == 2) return "next";
  if (button == 3) return page && page->multi_select ? "select" : "cancel";
  if (button == 4) return "confirm";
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
      !pet_question_text_valid(page->text, sizeof(page->text), true) ||
      !page->page_count || page->page_count > 512 || page->page_index >= page->page_count ||
      !page->question_count || page->question_count > 3 || page->question_index >= page->question_count ||
      page->option_count > 6 || page->option_index < -1 ||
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
  if ((!strcmp(action, "next") && current->page_index + 1 < current->page_count) ||
      (!strcmp(action, "previous") && (current->page_index > 0 || current->question_index > 0)) ||
      (!strcmp(action, "select") && current->option_index >= 0) ||
      !strcmp(action, "confirm") || !strcmp(action, "cancel")) {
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
