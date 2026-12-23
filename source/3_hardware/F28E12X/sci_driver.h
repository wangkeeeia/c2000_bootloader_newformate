/*!
 * @file sci_driver.h
 *
 *  SCI (UART) driver for the F28E12 bootloader
 *  Single wire half duplex link on GPIO28:
 *    TX -> GPIO28 = UARTA_TX (UART_A)
 *    RX -> GPIO28 = SCIA_RX  (SCI_A)
 *  The pin is switched back to the receive direction in the UART transmit
 *  (EOT) interrupt. The previous two-wire SCIB version (GPIO18/GPIO19) is
 *  kept commented out in sci_driver.c for reference.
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

//
// Release the link (modules back to reset, GPIO28 back to a plain input) before
// control is handed over to the application.
//
void SCI_DeInit(void);

#endif /* SCI_DRIVER_H_ */
