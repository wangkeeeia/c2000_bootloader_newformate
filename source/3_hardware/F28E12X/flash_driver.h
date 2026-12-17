/*!
 * @file flash_driver.h
 *
 *  Flash driver for the F28E12 bootloader using the TI Flash API (FAPI)
 *  Erase / program / FSM handling, with the bootloader area (Sector 0~7)
 *  permanently protected.
 */

#ifndef FLASH_DRIVER_H_
#define FLASH_DRIVER_H_

#include <stdint.h>
#include <stdbool.h>

//
// Initialize the Flash API once (Fapi_initializeAPI at the 160MHz system
// clock). Subsequent calls return immediately.
//
void Flash_Drv_Init(void);

//
// True once Fapi_initializeAPI() has been called, so that the application
// jump code knows whether the Flash state machine can be polled safely.
//
bool Flash_Drv_Is_Api_Initialized(void);

//
// Bounded wait for the flash state machine to be idle.
// Returns true when the FSM reports ready, false on timeout (timeout_ms).
//
bool Flash_Drv_Wait_Fsm_Ready(uint32_t timeout_ms);

//
// Clear the Flash FSM status register.
// NOTE: must run inside the caller's EALLOW block; does not perform
// EALLOW/EDIS itself.
//
void Flash_Drv_Clear_FSM_Status(void);

//
// Set the sector erase mask for the sector containing the given address.
// Sector 0~7 (0x080000-0x081FFF) are always excluded; a target address inside
// the protected area falls back to Sector 8 (0x082000).
// NOTE: must run inside the caller's EALLOW block; does not perform
// EALLOW/EDIS itself.
//
void Flash_Drv_Set_Sector_Protection(uint32_t addr);

//
// Erase the sector that contains the given address.
// Returns true on success, false on failure.
//
bool Flash_Drv_Erase_Sector(uint32_t addr);

//
// Program count 16-bit words at the given address (512-bit blocks with ECC)
// and verify by read-back. Returns true on success, false on failure.
//
bool Flash_Drv_Program_Page(uint32_t addr, const uint16_t *data, uint16_t count);

//
// Restore write/erase protection on all sectors (EALLOW inside).
//
void Flash_Drv_Restore_Sector_Protection(void);

//
// Install the NMI handler that clears the flash uncorrectable ECC error flag.
// Call before reading flash regions that may contain partially programmed
// blocks (e.g. the APP's DataLog area).
//
void Flash_Drv_Enable_Ecc_Nmi_Recovery(void);

#endif /* FLASH_DRIVER_H_ */
