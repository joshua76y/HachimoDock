#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "pet_p4_question_screen.h"

int main(void) {
  pet_question_screen_t current = {0};
  pet_question_screen_t page = { .active = true, .revision = 1, .page_count = 3,
    .question_count = 1, .option_index = -1, .option_count = 2, .option_labels_count = 2 };
  strcpy(page.request_id, "question-1"); strcpy(page.session_id, "session-1");
  strcpy(page.kind, "question"); strcpy(page.title, "选择方案"); strcpy(page.text, "请选择部署方案");
  strcpy(page.option_labels[0], "方案甲"); strcpy(page.option_labels[1], "方案乙");
  assert(pet_question_screen_update(&current, &page));
  assert(pet_question_screen_action(&current, "next"));
  assert(!pet_question_screen_action(&current, "next"));
  assert(pet_question_screen_action(&current, "cancel"));
  assert(!pet_question_screen_update(&current, &page));
  page.revision = 2; page.page_index = 1; page.option_index = 0; page.option_count = 2;
  strcpy(page.kind, "option"); strcpy(page.text, "方案甲");
  assert(pet_question_screen_update(&current, &page));
  assert(pet_question_screen_action(&current, "select"));
  current.waiting = false;
  assert(pet_question_screen_action(&current, "pick:1"));
  assert(!pet_question_screen_action(&current, "pick:2"));
  strcpy(page.request_id, "other"); page.revision = 3;
  assert(!pet_question_screen_update(&current, &page));
  assert(!pet_question_screen_clear(&current, "other"));
  assert(pet_question_screen_clear(&current, "question-1"));
  assert(!current.active);
  /* 2-button bottom bar (no prev/next buttons): left=1, right=2 */
  assert(pet_question_button_hit(100, 410) == 1);
  assert(pet_question_button_hit(450, 410) == 2);
  assert(pet_question_button_hit(320, 410) == 0);
  /* Option card hit-testing in option mode */
  strcpy(page.request_id, "question-1"); page.revision = 3; page.active = true;
  assert(pet_question_screen_update(&current, &page));
  assert(pet_question_button_hit_for(&current, 120, 95) == 100);
  assert(pet_question_button_hit_for(&current, 120, 145) == 101);
  assert(!strcmp(pet_question_touch_action(&current, 100), "pick:0"));
  assert(!strcmp(pet_question_touch_action(&current, 101), "pick:1"));
  current.multi_select = false;
  assert(!strcmp(pet_question_press_action(&current), "confirm"));
  assert(!strcmp(pet_question_touch_action(&current, 1), "cancel"));
  assert(!strcmp(pet_question_touch_action(&current, 2), "confirm"));
  /* Disabled confirm on text-only page (option_index < 0) must not emit "confirm" */
  current.option_index = -1;
  assert(pet_question_touch_action(&current, 2) == NULL);
  assert(!pet_question_screen_action(&current, "confirm"));
  /* Multi-select: left button is "cancel" when option_index < 0, "select" on option page */
  current.multi_select = true;
  assert(!strcmp(pet_question_touch_action(&current, 1), "cancel"));
  assert(pet_question_touch_action(&current, 2) == NULL);
  current.option_index = 0;
  memset(current.option_selected, 0, sizeof(current.option_selected));
  current.selected = false;
  assert(!strcmp(pet_question_press_action(&current), "select"));
  assert(!strcmp(pet_question_touch_action(&current, 1), "select"));
  assert(pet_question_touch_action(&current, 2) == NULL);
  current.option_selected[0] = true;
  assert(!strcmp(pet_question_touch_action(&current, 2), "confirm"));
  page.active = true; page.revision = 4; page.page_count = 513;
  assert(!pet_question_screen_update(&current, &page));
  puts("question screen tests passed");
  return 0;
}
