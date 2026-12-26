/*
 * toyotune_denso.c
 *
 * Created: 27/05/2016 20:20:53
 * Author : Jon
 */ 

#include <sam.h>

#include "debug.h"
#include "dmac.h"
#include "clk.h"
#include "pio.h"
#include "vrg.h"
#include "igt.h"
#include "can.h"
#include "knock.h"
#include "spi_dac.h"
#include "map.h"
#include "throttle.h"

void TC0_Handler(void)  __attribute__((__interrupt__));
void TC0_Handler(void)
{
	uint16_t cc0 = TC0->COUNT16.CC[0].reg;
	uint16_t cc1 = TC0->COUNT16.CC[1].reg;
	(void)cc0;
	(void)cc1;
}

void EIC_Handler(void) __attribute__ ((__interrupt__));
void EIC_Handler(void)
{
	uint32_t Status = EIC->INTFLAG.reg;
	EIC->INTFLAG.reg = Status;
}

void EVSYS_Handler(void) __attribute__ ((__interrupt__));
void EVSYS_Handler(void)
{
	while (1);
}



// PA18 - VRG Output
// PA19 - VRG Output
// PA20 - VRG Output - 10 BTDC - 12.5 ATDC
// PA22 - Debug TX
// PA23 - Debug Rx
// PA24	- CAN
// PA25 - CAN
// PA27 - PIM DAC CS - chip select, NOT the MAP voltage: that is the DAC's output pin

// PB00 - SPI_DAC PAD 2 - MOSI
// PB01 - SPI_DAC PAD 3 - CLK
// PB03 - SPI_DAC 
// PB05 - VTA DAC CS - likewise a chip select
// PB08 - IGT Input
// PB09 - IGT Sync - 10 BTDC - 12.5 ATDC Input
// PB16 - VRG Output
// PB17 - VRG Output
// PB30 - VRG Output
// PB31 - VRG Output


int main(void)
{
	PAC->WRCTRL.reg = PAC_WRCTRL_PERID(ID_DSU) | PAC_WRCTRL_KEY_CLR;
	MCLK->APBCMASK.reg |= MCLK_AHBMASK_NVMCTRL | MCLK_AHBMASK_DSU;
	MCLK->APBBMASK.reg |= MCLK_APBBMASK_NVMCTRL | MCLK_APBBMASK_DSU;
  	
	CLK_Init();

    /* Initialize the SAM system */
    SystemInit();

	CAN_Init();

	/* Initialise DMA controller */
	DMAC_Init();

	SPIDAC_Init();
	
	VRG_Init();

	Knock_Init();
	
	IGT_Init();

	/* Initialise debug output */
	//Debug_Init();
	//Debug("Stimulator SAMC21 v0.1\n");


	//SysTick_Config(48000000 / 1000);
	//NVIC_EnableIRQ(SysTick_IRQn);

	Throttle_Init();

	MAP_Init();
		
	VRG_SetRpm(1000);

	/* Everything time-critical runs from timers, DMA and interrupts. What is
	   left is to carry MAP_Millibar and Throttle_Percent, written over SWD, out
	   to the SPI DAC.

	   This loop used to transmit an unthrottled CAN test frame on an
	   incrementing identifier. With nothing on the bus to acknowledge it the
	   queue filled and the loop stuck there for good; with something there, it
	   flooded the bus. It also cleared IGT_TimingPeriod, which only the stall
	   kept from racing with whoever was reading it over SWD. Both are gone:
	   the stimulator now transmits nothing. */
    while (1)
	{
		MAP_Poll();
		Throttle_Poll();
	}
}
