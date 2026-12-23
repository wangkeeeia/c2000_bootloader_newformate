/*!
 * @file sci_driver.c
 *
 *  Serial driver for the F28E12 bootloader
 *  Receive  : SCIA  on GPIO28 (SCIA_RX)  - clocked from LSPCLK, 8-N-1
 *  Transmit : UARTA on GPIO224 (UARTA_TX) - clocked from SYSCLK, 8-N-1
 *  Two different peripherals are used because GPIO224 can only reach UARTA_TX
 *  and GPIO28 can only reach SCIA_RX.
 */

#include "sci_driver.h"
#include "time_driver.h"
#include "source/1_user/main.h"
#include "source/1_user/code_config.h"

#include "device.h"

//
// SCI_Init - Configure the RX pin (SCIA/GPIO28) and the TX pin (UARTA/GPIO224)
//   Starts at the slow handshake baud rate (BAUD_SLOW).
//
void SCI_Init(void)
{
    //
    // GPIO224 is an AGPIO pin (it comes out of reset in analog mode as well)
    // and its only serial multiplexing option is UARTA_TX, so the transmit
    // path is handled by the UART module instead of SCIA. Analog mode has to
    // be turned off first, otherwise the digital output driver is isolated
    // from the pad and nothing leaves the chip.
    //
    GPIO_setAnalogMode(224, GPIO_ANALOG_DISABLED);

    GPIO_setPinConfig(GPIO_224_UARTA_TX);
    GPIO_setDirectionMode(224, GPIO_DIR_MODE_OUT);
    GPIO_setPadConfig(224, GPIO_PIN_TYPE_STD);
    GPIO_setQualificationMode(224, GPIO_QUAL_ASYNC);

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

    //
    // Soft-reset both modules so they start from a known state. The PERCLKCR
    // writes keep the module clock gates enabled: the device header documents
    // only TBCLKSYNC in that register, so these bits follow the same layout as
    // the SOFTPRES_COMM_PERIPH enumeration (bit 3 was used by the previous
    // SCI-only driver, bit 4 covers UARTA) and are simply ignored if reserved.
    //
    EALLOW;
    SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_SCIA);
    SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_UARTA);
    HWREG(CPUSYS_BASE + SYSCTL_O_PERCLKCR + 2U) |= (1UL << 3U);
    HWREG(CPUSYS_BASE + SYSCTL_O_PERCLKCR + 2U) |= (1UL << 4U);
    EDIS;
    asm(" RPT #5 || NOP");

    //
    // SCIA (receive side). The SCI is clocked from LSPCLK (40MHz), so the
    // baud rate divider has to be computed from DEVICE_LSPCLK_FREQ.
    //
    SCI_resetChannels(SCIA_BASE);
    SCI_setConfig(SCIA_BASE, DEVICE_LSPCLK_FREQ, BAUD_SLOW,
                  SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE | SCI_CONFIG_PAR_NONE);
    SCI_enableModule(SCIA_BASE);
    SCI_performSoftwareReset(SCIA_BASE);

    //
    // UARTA (transmit side). Unlike the SCI, the UART is clocked from SYSCLK
    // (160MHz) rather than LSPCLK, so DEVICE_SYSCLK_FREQ must be passed here;
    // using DEVICE_LSPCLK_FREQ would give a baud rate four times too slow.
    //
    UART_setConfig(UARTA_BASE, DEVICE_SYSCLK_FREQ, BAUD_SLOW,
                   UART_CONFIG_WLEN_8 | UART_CONFIG_STOP_ONE | UART_CONFIG_PAR_NONE);
}

//
// SCI_Set_Baud - Reconfigure both baud rates (RX = SCIA, TX = UARTA)
//   SCI_setConfig() calls SCI_disableModule() and then SCI_enableModule(); TI
//   explicitly requires that "the user should ensure that all the data has been
//   sent before disable the module during transmission", otherwise the byte
//   currently being shifted out is truncated. This routine polls until the
//   transmitter is idle (with a timeout so a hardware fault cannot hang it),
//   then switches the baud rate of both peripherals.
//
void SCI_Set_Baud(uint32_t baud)
{
    SCI_Wait_Tx_Idle();

    SCI_setConfig(SCIA_BASE, DEVICE_LSPCLK_FREQ, baud,
                  SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE | SCI_CONFIG_PAR_NONE);

    UART_setConfig(UARTA_BASE, DEVICE_SYSCLK_FREQ, baud,
                   UART_CONFIG_WLEN_8 | UART_CONFIG_STOP_ONE | UART_CONFIG_PAR_NONE);
}

//
// SCI_Wait_Tx_Idle - Bounded wait until the transmitter is idle
//   The UART has a transmit FIFO, so UART_writeChar() returns as soon as the
//   byte has been pushed into the FIFO. Two conditions are therefore checked:
//   first the FIFO must be empty (FR.TXFE) and then the shift register must
//   have finished the last stop bit (FR.BUSY = 0). Checking only BUSY would
//   race with the very first byte, because the transmitter may not have
//   started yet when the poll is executed.
//
void SCI_Wait_Tx_Idle(void)
{
    uint32_t wait;

    for(wait = 0U; wait < BAUD_WAIT_TX_TIMEOUT; wait++)
    {
        if((HWREG(UARTA_BASE + UART_O_FR) & UART_FR_TXFE) == UART_FR_TXFE)
        {
            break;
        }
    }

    for(wait = 0U; wait < BAUD_WAIT_TX_TIMEOUT; wait++)
    {
        if(UART_isBusy(UARTA_BASE) == false)
        {
            break;
        }
    }
}

//
// SCI_Read - Blocking polled receive with timeout (SCIA, non-FIFO)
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
// SCI_Write - Send one byte through UARTA
//
void SCI_Write(uint16_t ch)
{
    UART_writeChar(UARTA_BASE, (uint8_t)ch);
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