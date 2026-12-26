/*
 * throttle.c
 *
 * Created: 10/06/2020 20:53:25
 *  Author: jonso
 */ 

#include "pio.h"

#include "throttle.h"
#include "spi_dac.h"

#define PIO_VTA		(PIN_PB05)
#define PIO_IDLE	(PIN_PB06)  // TODO - never made an output, so the ECU's IDL is not driven.
							// The ECU pulls IDL up, possibly to battery voltage: it needs
							// an open-collector stage, not a wire to this pin.

#define THROTTLE_MIN_MV		(1000)
#define THROTTLE_MAX_MV		(4000)

#define THROTTLE_IDLE		(10)

/* Throttle opening, percent. Write it over SWD and the main loop puts it on the
   DAC. Above 100 is treated as 100. */
volatile uint8_t Throttle_Percent = 0;

static uint8_t Throttle_Applied;


void Throttle_Init(void)
{
	PIO_Set(PIO_VTA);
	PIO_EnableOutput(PIO_VTA);
	Throttle_Applied = Throttle_Percent;
	Throttle_Set(Throttle_Applied);
}


/* Apply Throttle_Percent if it has changed. Main loop only: it waits on the
   SPI. */
void Throttle_Poll(void)
{
	const uint8_t Percent = Throttle_Percent;

	if (Percent != Throttle_Applied)
	{
		Throttle_Applied = Percent;
		Throttle_Set(Percent);
	}
}


void Throttle_Set(uint8_t Value)
{
	if (Value > 100)
		Value = 100;

	const uint16_t Voltage = ((THROTTLE_MAX_MV - THROTTLE_MIN_MV) * Value / 100) + THROTTLE_MIN_MV;
	SPIDAC_SetOutputVoltage(PIO_VTA, Voltage);
	
	if (Value <= THROTTLE_IDLE)
		PIO_Clear(PIO_IDLE);
	else
		PIO_Set(PIO_IDLE);
}
