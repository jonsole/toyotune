/*
 * throttle.h
 *
 * Throttle position (VTA) output, driven out through the SPI DAC. The idle
 * contact is NOT driven yet - see throttle.c. Value is a percentage, 0 to 100.
 */


#ifndef THROTTLE_H_
#define THROTTLE_H_

#include <stdint.h>

extern volatile uint8_t Throttle_Percent;	/* Live over SWD */

void Throttle_Init(void);
void Throttle_Poll(void);
void Throttle_Set(uint8_t Value);


#endif /* THROTTLE_H_ */
