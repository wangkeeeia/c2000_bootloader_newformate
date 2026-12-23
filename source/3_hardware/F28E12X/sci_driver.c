/*!
 * @file sci_driver.c
 *
 *  SCI (UART) driver for the F28E12 bootloader
 *  Uses SCIA on GPIO29 (TX) / GPIO28 (RX), 8-N-1, no FIFO
 */

#include "sci_driver.h"
#include "time_driver.h"
#include "source/1_user/main.h"
#include "source/1_user/code_config.h"

#include "device.h"

//
// SCI_Init - Configure the SCIA pins, peripheral clock and module
//   Starts at the slow handshake baud rate (BAUD_SLOW).
//
void SCI_Init(void)
{
    // GPIO_setAnalogMode(29, GPIO_ANALOG_DISABLED);
    GPIO_setPinConfig(GPIO_29_SCIA_TX);
    GPIO_setDirectionMode(29, GPIO_DIR_MODE_OUT);
    GPIO_setPadConfig(29, GPIO_PIN_TYPE_STD);
    GPIO_setQualificationMode(29, GPIO_QUAL_ASYNC);

    //
    // GPIO28 is an analog-capable pin (GPAAMSEL.GPIO28) and comes out of
    // reset in analog mode, which disconnects the digital input buffer. It
    // must be switched to digital mode before SCIA_RX can see anything.
    //
    GPIO_setAnalogMode(28, GPIO_ANALOG_DISABLED);

    GPIO_setPinConfig(GPIO_28_SCIA_RX);
    GPIO_setDirectionMode(28, GPIO_DIR_MODE_IN);
    GPIO_setPadConfig(28, GPIO_PIN_TYPE_PULLUP);
    GPIO_setQualificationMode(28, GPIO_QUAL_ASYNC);

    EALLOW;
    SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_SCIA);
    HWREG(CPUSYS_BASE + SYSCTL_O_PERCLKCR + 2U) |= (1UL << 3U);
    EDIS;
    asm(" RPT #5 || NOP");

    SCI_resetChannels(SCIA_BASE);
    SCI_setConfig(SCIA_BASE, DEVICE_LSPCLK_FREQ, BAUD_SLOW,
                  SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE | SCI_CONFIG_PAR_NONE);
    SCI_enableModule(SCIA_BASE);
    SCI_performSoftwareReset(SCIA_BASE);
}

//
// SCI_Set_Baud - Reconfigure the SCIA baud rate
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

    SCI_setConfig(SCIA_BASE, DEVICE_LSPCLK_FREQ, baud,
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
        if(SCI_isTransmitterBusy(SCIA_BASE) == false)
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

        if(SCI_isDataAvailableNonFIFO(SCIA_BASE))
        {
            rxData = SCI_readCharBlockingNonFIFO(SCIA_BASE);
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
    SCI_writeCharBlockingNonFIFO(SCIA_BASE, ch);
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