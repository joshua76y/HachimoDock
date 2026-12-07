#include <assert.h>
#include "pet_p4_battery_core.h"

int main(void) {
  assert(pet_p4_battery_pack_mv(1200) == 3600);
  assert(pet_p4_battery_pack_mv(-1) == -1);
  assert(pet_p4_battery_percent(-1) == -1);
  assert(pet_p4_battery_percent(3375) == -1);
  assert(pet_p4_battery_percent(3600) == 20);
  assert(pet_p4_battery_percent(3800) == 60);
  assert(pet_p4_battery_percent(4200) == 100);
  return 0;
}
