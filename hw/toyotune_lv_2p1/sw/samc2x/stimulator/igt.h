/*
 * igt.h
 *
 * Created: 09/02/2019 12:16:18
 *  Author: WinUser
 */ 


#ifndef IGT_H_
#define IGT_H_

#include <stdint.h>

/* Read these over SWD: see igt.c, and bench_log.py which does it. */
extern volatile uint32_t IGT_TimingPeriod;
extern volatile uint32_t IGT_TimingCount;

void IGT_Init(void);

#endif /* IGT_H_ */