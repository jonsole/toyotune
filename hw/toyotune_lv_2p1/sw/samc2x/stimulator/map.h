/*
 * map.h
 *
 * Manifold absolute pressure output, driven out through the SPI DAC.
 */


#ifndef MAP_H_
#define MAP_H_

#include <stdint.h>

extern volatile uint16_t MAP_Millibar;	/* Absolute. Live over SWD */

void MAP_Init(void);
void MAP_Poll(void);
void MAP_Set(uint16_t Millibar);


#endif /* MAP_H_ */
