/*!
 * @file sci_driver.c
 *
 *  SCI (UART) driver for the F28E12 bootloader
 *  Uses SCIB on GPIO18 (TX) / GPIO19 (RX), 8-N-1, no FIFO
 */

#include "sci_driver.h"
#include "time_driver.h"
#include "source/1_user/main.h"
#include "source/1_user/code_config.h"

#include "device.h"

//
// SCI_Init - Configure the SCIB pins, peripheral clock and module
//   Starts at the slow handshake baud rate (BAUD_SLOW).
//
void SCI_Init(void)
{
    GPIO_setPinConfig(GPIO_18_SCIB_TX);
    GPIO_setDirectionMode(18, GPIO_DIR_MODE_OUT);
    GPIO_setPadConfig(18, GPIO_PIN_TYPE_STD);
    GPIO_setQualificationMode(18, GPIO_QUAL_ASYNC);

    GPIO_setPinConfig(GPIO_19_SCIB_RX);
    GPIO_setDirectionMode(19, GPIO_DIR_MODE_IN);
    GPIO_setPadConfig(19, GPIO_PIN_TYPE_STD);
    GPIO_setQualificationMode(19, GPIO_QUAL_ASYNC);

    EALLOW;
    SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_SCIB);
    HWREG(CPUSYS_BASE + SYSCTL_O_PERCLKCR + 2U) |= (1UL << 3U);
    EDIS;
    asm(" RPT #5 || NOP");

    SCI_resetChannels(SCIB_BASE);
    SCI_setConfig(SCIB_BASE, DEVICE_LSPCLK_FREQ, BAUD_SLOW,
                  SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE | SCI_CONFIG_PAR_NONE);
    SCI_enableModule(SCIB_BASE);
    SCI_performSoftwareReset(SCIB_BASE);
}

//
// SCI_Set_Baud - Reconfigure the SCIB baud rate
//   SCI_setConfig() calls SCI_disableModule() and then SCI_enableModule(); TI
//   explicitly requires that "the user should ensure that all the data has been
//   sent before disable the module during transmission", otherwise the byte
//   currently being shifted out is truncated. This routine polls until the
//   transmitter is idle (with a timeout so a hardware fault cannot hang it),
//   then switches the baud rate.
//
void SCI_Set_Baud(uint32_t baud)
{
    SCI_Wait_Tx_Idle();

    SCI_setConfig(SCIB_BASE, DEVICE_LSPCLK_FREQ, baud,
                  SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE | SCI_CONFIG_PAR_NONE);
}

//
// SCI_Wait_Tx_Idle - Bounded wait until the transmitter is idle
//
void SCI_Wait_Tx_Idle(void)
{
    uint32_t wait;

    for(wait = 0U; wait < BAUD_WAIT_TX_TIMEOUT; wait++)
    {
        if(SCI_isTransmitterBusy(SCIB_BASE) == false)
        {
            break;
        }
    }
}

//
// SCI_Read - Blocking polled SCI receive with timeout
//   Stores the received byte in *ch, or COMMAND_NACK when the timeout timer
//   overflows while waiting.
//
void SCI_Read(uint16_t *ch)
{
    uint16_t rxData;

    while(1)
    {
        if(TMR_Is_TimeOut())
        {
            *ch = COMMAND_NACK;
            return;
        }

        if(SCI_isDataAvailableNonFIFO(SCIB_BASE))
        {
            rxData = SCI_readCharBlockingNonFIFO(SCIB_BASE);
            *ch = (uint8_t)rxData;
            return;
        }
    }
}

//
// SCI_Write - Send one byte
//
void SCI_Write(uint16_t ch)
{
    SCI_writeCharBlockingNonFIFO(SCIB_BASE, ch);
}

//
// SCI_Write_Buffer - Send a fixed-length string (no trailing '\0')
//
void SCI_Write_Buffer(const char *str, uint16_t len)
{
    uint16_t i;
    for(i = 0U; i < len; i++)
    {
        SCI_Write((uint8_t)str[i]);
    }
}

//
// End of file
//
