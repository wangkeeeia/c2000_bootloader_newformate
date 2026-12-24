/*!
 * @file sci_driver.h
 *
 *  Serial driver for the F28E12 bootloader.
 *
 *  Pin scheme selection (SCI_TWO_WIRE):
 *    1 (default, hardware verified): receive on SCIA/GPIO28, transmit on
 *      UARTA/GPIO224. Full duplex wiring, pure polling, no interrupts.
 *    0 (single wire, half duplex): GPIO28 carries both directions
 *      (SCIA_RX for receive, UARTA_TX for transmit). Before every
 *      transmission the pad is switched to UARTA_TX, and the UARTA
 *      end-of-transmission interrupt hands the pad back to SCIA_RX.
 *      Only this macro differs between the schemes; every other module
 *      uses the same SCI_xxx API.
 */

#ifndef SCI_DRIVER_H_
#define SCI_DRIVER_H_

#include <stdint.h>
#include <stdbool.h>

#ifndef SCI_TWO_WIRE
#define SCI_TWO_WIRE    0U
#endif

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
