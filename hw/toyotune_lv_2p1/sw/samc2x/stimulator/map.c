/*
 * map.c
 *
 * Created: 10/06/2020 21:27:57
 *  Author: jonso
 */ 

#include <sam.h>

#include "pio.h"

#include "map.h"
#include "spi_dac.h"


// from http://gtfour.supras.org.nz/mapsensor.htm
// ST205:    V = 0.1025*psi + 2.3293  up to a maximum of 5V




#define PIO_PIM		(PIN_PA27)

#define MAP_MIN_MV		(50)
#define MAP_MAX_MV		(4950)

/* Past full scale either way, and keeps the arithmetic in MAP_Set() inside 32
   bits. */
#define MAP_MAX_MILLIBAR	(3000)

/* Manifold pressure, millibar ABSOLUTE: 1000 is atmospheric. Write it over SWD
   and the main loop puts it on the DAC. The ECU calls anything above 4.51 V,
   about 2460 millibar, a failed sensor. */
volatile uint16_t MAP_Millibar = 500;

static uint16_t MAP_Applied;


void MAP_Init(void)
{
	PIO_Set(PIO_PIM);
	PIO_EnableOutput(PIO_PIM);
	MAP_Applied = MAP_Millibar;
	MAP_Set(MAP_Applied);
}


/* Apply MAP_Millibar if it has changed. Main loop only: it waits on the SPI. */
void MAP_Poll(void)
{
	const uint16_t Millibar = MAP_Millibar;

	if (Millibar != MAP_Applied)
	{
		MAP_Applied = Millibar;
		MAP_Set(Millibar);
	}
}


void MAP_Set(uint16_t Millibar)
{
	// 1 bar = 14.5038 psi
	// 1000 millibar = 1 bar
	// 1000 millibar = 14.5038 psi
	// 1 psi = 1000 / 14.5038 = 68.9476 millibar
	// 1 millibar = 1 / 68.9476 psi
	// v = 0.1025 * psi + 2.3293
	//mv =  102.5 * psi + 2329.3
	//mv =  (102.5 * mb / 68.9476) + 2329.3
	//mv =  (1025000 * mb / 689476) + 2329
	
	if (Millibar > MAP_MAX_MILLIBAR)
		Millibar = MAP_MAX_MILLIBAR;

	int32_t Voltage = 2329 + (1025000 * ((int32_t)Millibar - 1000) / 689476);
	if (Voltage < MAP_MIN_MV)
		Voltage = MAP_MIN_MV;
	else if (Voltage > MAP_MAX_MV)
		Voltage = MAP_MAX_MV;

	SPIDAC_SetOutputVoltage(PIO_PIM, (uint16_t)Voltage);
}

