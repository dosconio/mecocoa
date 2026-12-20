
#ifndef BOARD_DETAIL
#warning Recommend define BOARD_DETAIL and do init_specific
#endif

#include <cpp/Device/_Video.hpp>

using namespace uni;

extern bool init_clock(void);

#define init_specific() StrAppend(_IDN_BOARD, BOARD_DETAIL)

// #include "stm32mp13xx_hal.h"

#undef RCC
#undef PLL1
#undef PLL2
#undef PLL3
#undef PLL4

#undef GPIO


// (No ADVERTISEMENT!) Openedv(R) Board [1o2o3x]
// LED
GPIN& LED = GPIOI[3];
// KEY
//    : ! The Pin also CONNECT the JTAG TCK. So using this is bad while debugging !
//    :   If you'd like to make EXTI Interrupt, use another GPIN connected with the RuptPIN
GPIN& KEY = GPIOF[14];

extern VideoControlBlock LCD;
extern VideoConsole VConsole;

