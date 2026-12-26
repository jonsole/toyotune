/*
 * can.h
 *
 * CAN driver for the stimulator. Nothing calls CAN_Tx() at present, so the
 * board only listens and acknowledges.
 */


#ifndef CAN_H_
#define CAN_H_

#include <stdbool.h>
#include <stdint.h>

void CAN_Init(void);
bool CAN_Tx(uint32_t Id, void *Data, uint32_t DataSize);


#endif /* CAN_H_ */
