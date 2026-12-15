/*!
 * @file hal_interface.c
 *
 *  HAL interface implementation
 *  Thin wrapper that delegates all calls to the F28E12 hardware_interface
 *  Ported from the CMS32 bootloader architecture
 */

#include "hal_interface.h"
#include "source/3_hardware/F28E12X/hardware_interface.h"
#include "source/3_hardware/F28E12X/sci_driver.h"
#include "source/3_hardware/F28E12X/time_driver.h"

//********************* System ************************************************

void HAL_Initialization(void)
{
    Hardware_Initialization();
    TMR_Init();
}

//********************* Timeout timer *****************************************

void HAL_TimeOut_Start(void)
{
    TMR_Start();
}

void HAL_TimeOut_Stop(void)
{
    TMR_Stop();
}

//********************* UART (SCIB) *******************************************

uint16_t HAL_SCI_GetChar(void)
{
    uint16_t ch;

    SCI_Read(&ch);
    return ch;
}

void HAL_SCI_PutChar(uint16_t ch)
{
    SCI_Write(ch);
}

void HAL_SCI_PutString(const char *str, uint16_t len)
{
    SCI_Write_Buffer(str, len);
}

void HAL_SCI_SetBaud(uint32_t baud)
{
    SCI_Set_Baud(baud);
}

void HAL_SCI_Wait_Tx_Idle(void)
{
    SCI_Wait_Tx_Idle();
}

//********************* System control ****************************************

void HAL_Jump_To_App(void)
{
    HW_Jump_To_App();
}

//
// End of file
//
