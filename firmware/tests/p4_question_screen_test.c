#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "pet_p4_question_screen.h"

int main(void) {
  pet_question_screen_t current = {0};
  pet_question_screen_t page = { .active = true, .revision = 1, .page_count = 3,
    .question_count = 1, .option_index = -1 };
  strcpy(page.request_id, "question-1"); strcpy(page.session_id, "session-1");
  strcpy(page.kind, "question"); strcpy(page.text, "选择方案");
  assert(pet_question_screen_update(&current, &page));
  assert(pet_question_screen_action(&current, "next"));
  assert(!pet_question_screen_action(&current, "next"));
  assert(pet_question_screen_action(&current, "cancel"));
  assert(!pet_question_screen_update(&current, &page));
  page.revision = 2; page.page_index = 1; page.option_index = 0; page.option_count = 2;
  strcpy(page.kind, "option"); strcpy(page.text, "方案甲");
  assert(pet_question_screen_update(&current, &page));
  assert(pet_question_screen_action(&current, "select"));
  strcpy(page.request_id, "other"); page.revision = 3;
  assert(!pet_question_screen_update(&current, &page));
  assert(!pet_question_screen_clear(&current, "other"));
  assert(pet_question_screen_clear(&current, "question-1"));
  assert(!current.active);
  assert(pet_question_button_hit(88, 354) == 1);
  assert(pet_question_button_hit(206, 354) == 2);
  assert(pet_question_button_hit(324, 354) == 3);
  assert(pet_question_button_hit(442, 354) == 4);
  assert(pet_question_button_hit(196, 354) == 0);
  current.multi_select = false;
  assert(!strcmp(pet_question_press_action(&current), "confirm"));
  assert(!strcmp(pet_question_touch_action(&current, 3), "cancel"));
  assert(!strcmp(pet_question_touch_action(&current, 4), "confirm"));
  current.multi_select = true;
  assert(!strcmp(pet_question_press_action(&current), "select"));
  assert(!strcmp(pet_question_touch_action(&current, 3), "select"));
  assert(!strcmp(pet_question_touch_action(&current, 4), "confirm"));
  page.active = true; page.revision = 4; page.page_count = 513;
  assert(!pet_question_screen_update(&current, &page));
  puts("question screen tests passed");
  return 0;
}
