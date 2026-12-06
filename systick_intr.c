#include "stdint.h"
#include <stdint.h>

typedef struct {
  uint32_t CTRL;
  uint32_t LOAD;
  uint32_t VAL;
  uint32_t CALIB;
} systemt_t;

#define SysTick_BASE (0xE000E010UL)

#define SysTick_CTRL_ENABLE (1UL << 0)
#define SysTick_CTRL_TICKINT (1UL << 1)
#define SysTick_CTRL_CLK_SOURCE (1UL << 2)
#define CYCLES_PER_TICKS 500

static volatile uint32_t *timer_ticks;

void Systick_init(volatile uint32_t *ticks){
    systemt_t *SysTick = (systemt_t *)SysTick_BASE;
    uint32_t reload = CYCLES_PER_TICKS;
  
    SysTick->VAL = 0;
    SysTick->LOAD = reload;
  
    SysTick->CTRL =
        SysTick_CTRL_TICKINT | SysTick_CTRL_ENABLE | SysTick_CTRL_CLK_SOURCE;

    timer_ticks = ticks;
}

void SysTick_Handler(void){
    (*timer_ticks)++;
    return;
}