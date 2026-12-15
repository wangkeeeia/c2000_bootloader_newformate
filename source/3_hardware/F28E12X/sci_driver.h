/*!
 * @file sci_driver.h
 *
 *  SCI (UART) driver for the F28E12 bootloader
 *  Uses SCIB on GPIO18 (TX) / GPIO19 (RX)
 */

#ifndef SCI_DRIVER_H_
#define SCI_DRIVER_H_

#include <stdint.h>
#include <stdbool.h>

void SCI_Init(void);

//
// Blocking polled receive with timeout.
// Stores the received byte in *ch, or COMMAND_NACK when the timeout timer
// overflows while waiting.
//
void SCI_Read(uint16_t *ch);

void SCI_Write(uint16_t ch);
void SCI_Write_Buffer(const char *str, uint16_t len);

//
// Reconfigure the baud rate. Waits until the transmitter is idle first
// (bounded by BAUD_WAIT_TX_TIMEOUT), then applies the new configuration.
//
void SCI_Set_Baud(uint32_t baud);

//
// Wait (bounded) until the transmitter has finished shifting out its byte.
//
void SCI_Wait_Tx_Idle(void);

#endif /* SCI_DRIVER_H_ */
