/*!
 * @file cm_handler.h
 *
 *  Command handler for the S2 bootloader download protocol
 *  Ported from the CMS32 bootloader architecture
 */

#ifndef CM_HANDLER_H_
#define CM_HANDLER_H_

#include <stdint.h>
#include <stdbool.h>

//
// Global flash address pointer used by the SET_ADDRESS / READ_FLASH /
// LOAD_FLASH / PROBE commands. 0xFFFFFFFF means "not set yet".
//
extern uint32_t Write_Read_Address;

//
// Dispatch a received command. Only called while the bootloader is active.
//
void CM_Handler(uint16_t command);

#endif /* CM_HANDLER_H_ */
