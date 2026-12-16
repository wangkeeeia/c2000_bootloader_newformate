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
// Dispatch a received command.
//   Returns true when the bootloader has to exit, i.e. on COMMAND_NACK: either
//   sent by the host after the download or produced by the 20ms handshake
//   timeout (same flow as the CMS32 bootloader).
//
bool CM_Handler(uint16_t command);

//
// Send the final acknowledgement and branch to the application.
//
void CM_Jump_To_App(void);

#endif /* CM_HANDLER_H_ */
