/*!
 * @file main.c
 *
 *  S2 bootloader main entry point for F28E12 (C2000)
 *  Ported from the CMS32 bootloader architecture.
 *
 *  Bootloader for F28E12 using SCIB (GPIO18/GPIO19).
 *  - Host sends 'B' every 20ms for handshake
 *  - MCU echoes 'B' back as 'b' on successful handshake
 *  - While waiting for the handshake, a 20ms timeout restarts the timer on
 *    every other received byte
 */

#include "main.h"
#include "code_config.h"
#include "cm_handler.h"
#include "source/2_hal/hal_interface.h"

#include "driverlib.h"

//
// Main - SCIB bootloader main loop
//
// Protocol: the host sends an upper-case command, the MCU replies with a
// lower-case acknowledgement, then the host sends the payload.
// Illegal commands are answered with COMMAND_ERROR ('?').
//
uint32_t main(void)
{
    uint8_t command;
    bool bootloader_active = false;
    HAL_Initialization();
    HAL_TimeOut_Start();

    while(1)
    {
        command = HAL_SCI_GetChar();

        if(bootloader_active == false)
        {
            if(command == COMMAND_HANDSHAKE)
            {
                HAL_SCI_PutChar('b');
                HAL_TimeOut_Stop();
                bootloader_active = true;
            }
            else
            {
                HAL_TimeOut_Start();
            }
            continue;
        }

        //
        // Bootloader is active: dispatch every command (including repeated
        // handshakes) to the command handler.
        //
        CM_Handler(command);
    }

    return(0);
}

//
// End of file
//
