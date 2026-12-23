/*!
 * @file main.c
 *
 *  S2 bootloader main entry point for F28E12 (C2000)
 *  Ported from the CMS32 bootloader architecture.
 *
 *  Bootloader for F28E12 using a single wire half duplex link on GPIO28
 *  (UARTA_TX for transmit, SCIA_RX for receive).
 *  - The 20ms handshake timer is started once after initialisation and is
 *    never restarted
 *  - 'B' received inside that window: the MCU echoes 'B', stops the timer
 *    and stays in command mode
 *  - No 'B' inside that window: HAL_SCI_GetChar() returns COMMAND_NACK, the
 *    loop exits and the application at 0x082000 is started
 */

#include "main.h"
#include "code_config.h"
#include "cm_handler.h"
#include "source/2_hal/hal_interface.h"

#include "driverlib.h"

//
// Main - bootloader main loop (same flow as the CMS32 bootloader)
//
// Protocol: the host sends an upper-case command, the MCU echoes the same
// upper-case character as acknowledgement, then the host sends the payload.
// Illegal commands are answered with COMMAND_ERROR ('?').
// COMMAND_NACK (0x01) - sent by the host after the download, or produced by
// the 20ms handshake timeout - ends the loop and starts the application.
//
    uint8_t command;

uint32_t main(void)
{
    uint8_t exit = 0U;

    HAL_Initialization();
    HAL_TimeOut_Start();

    while(exit == 0U)
    {
        command = (uint8_t)HAL_SCI_GetChar();

        if(CM_Handler(command) == true)
        {
            exit = 1U;
        }
    }

    CM_Jump_To_App();

    return(0);
}

//
// End of file
//
