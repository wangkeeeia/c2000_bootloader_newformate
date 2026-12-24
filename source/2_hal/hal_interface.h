/*!
 * @file hal_interface.h
 *
 *  HAL (Hardware Abstraction Layer) interface
 *  Thin wrapper over the F28E12 hardware_interface
 *  Ported from the CMS32 bootloader architecture
 */

#ifndef __HAL_INTERFACE_H_
#define __HAL_INTERFACE_H_

#include <stdint.h>
#include <stdbool.h>
#include "source/1_user/main.h"

//********************* System operations *************************************

//
// Full hardware initialization (clock, flash wait states, serial pins/SCIA+UARTA,
// timeout timer) followed by timeout timer setup.
//
void HAL_Initialization(void);

//********************* Timeout timer *****************************************

void HAL_TimeOut_Start(void);
void HAL_TimeOut_Stop(void);

//********************* UART (SCIA RX / UARTA TX) operations ******************

//
// Blocking polled receive with timeout.
// Returns the received byte, or COMMAND_NACK when the timeout timer overflows.
//
uint16_t HAL_SCI_GetChar(void);

void HAL_SCI_PutChar(uint16_t ch);
void HAL_SCI_PutString(const char *str, uint16_t len);

//
// Reconfigure the baud rate (waits until the transmitter is idle first).
//
void HAL_SCI_SetBaud(uint32_t baud);

//
// Wait (bounded) until the transmitter has finished shifting out its byte.
//
void HAL_SCI_Wait_Tx_Idle(void);

//********************* System control ****************************************

//
// Release every bootloader resource and branch to the application entry
// point (APP_ENTRY_POINT).
//
void HAL_Jump_To_App(void);

#endif /* __HAL_INTERFACE_H_ */
