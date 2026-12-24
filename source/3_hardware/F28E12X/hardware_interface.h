/*!
 * @file hardware_interface.h
 *
 *  Hardware abstraction layer for the F28E12 bootloader (C2000)
 *  Ties all low-level drivers together
 */

#ifndef __HARDWARE_INTERFACE_H__
#define __HARDWARE_INTERFACE_H__

#include <stdint.h>
#include <stdbool.h>

//
// Full hardware bring-up: watchdog off, Flash wait states, 160MHz clock,
// interrupts masked, serial pins and modules (SCIA_RX / UARTA_TX via SCI_Init).
// In the Flash build this must also copy the .TI.ramfunc section to RAM
// before anything else.
//
void Hardware_Initialization(void);

//
// Release every bootloader resource and branch to the application.
//
void HW_Jump_To_App(void);

#endif /* __HARDWARE_INTERFACE_H__ */
