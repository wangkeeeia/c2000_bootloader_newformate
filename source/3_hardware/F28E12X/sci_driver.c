/*!
 * @file sci_driver.c
 *
 *  Serial driver for the F28E12 bootloader. Two pin schemes share the same
 *  SCI_xxx API, selected with SCI_TWO_WIRE (see sci_driver.h):
 *
 *  SCI_TWO_WIRE = 1 (default, hardware verified):
 *    Receive : SCIA  on GPIO28  (SCIA_RX,  LSPCLK clock domain)
 *    Transmit: UARTA on GPIO224 (UARTA_TX, SYSCLK clock domain)
 *    Both directions are always connected, everything runs polled.
 *
 *  SCI_TWO_WIRE = 0 (single wire, half duplex):
 *    GPIO28 carries both directions: SCIA_RX for receive, UARTA_TX for
 *    transmit. Before every transmission the pad is switched to UARTA_TX,
 *    and the UARTA end-of-transmission (EOT) interrupt hands the pad back
 *    to SCIA_RX once the byte has completely left the shift register.
 */

#include "sci_driver.h"
#include "time_driver.h"
#include "source/1_user/main.h"
#include "source/1_user/code_config.h"

#include "device.h"

#if SCI_TWO_WIRE == 1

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

#else

//
// ==================== Single wire scheme (SCI_TWO_WIRE == 0) ====================
//
// GPIO28 is shared between SCIA_RX (receive) and UARTA_TX (transmit). The
// pad is switched to UARTA_TX before each transmission; the UARTA EOT
// interrupt switches it back to SCIA_RX when the transmitter is completely
// idle, so the receive path is ready again before the host replies.
//

static __interrupt void SCI_Tx_Isr(void);

//
// SCI_Init - Configure the shared pin (GPIO28) and both serial modules
//   Starts at the slow handshake baud rate (BAUD_SLOW).
//
void SCI_Init(void)
{
    //
    // GPIO28 is an analog-capable pin (GPAAMSEL.GPIO28) and comes out of
    // reset in analog mode, which disconnects the digital input buffer AND
    // the digital output driver from the pad. It must be switched to digital
    // mode before either direction can use the pin.
    //
    GPIO_setAnalogMode(28, GPIO_ANALOG_DISABLED);

    //
    // Default state of the shared pad: receive side. The pull-up makes an
    // idle line read high.
    //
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

    //
    // Pad switching runs inside the UARTA TX interrupt (EOT mode), so the
    // interrupt system is required in this scheme (the two-wire scheme never
    // enables interrupts). The PIE and the vector table are already
    // initialized by Hardware_Initialization(). Only the UARTA TX/EOT
    // sources are enabled, so no other maskable interrupt can reach the CPU.
    // At this point the transmitter is idle, so the TX interrupt fires once
    // immediately; the ISR just disarms it again (the pad is already on the
    // receive side) and clears the latched global flag.
    //
    UART_setTxIntMode(UARTA_BASE, UART_TXINT_MODE_EOT);
    UART_enableInterrupt(UARTA_BASE, UART_INT_TX | UART_INT_EOT);
    Interrupt_register(INT_UARTA, &SCI_Tx_Isr);
    Interrupt_enable(INT_UARTA);
    Interrupt_enableGlobal();
}

//
// SCI_Tx_Isr - UARTA end-of-transmission interrupt
//   Hands the shared GPIO28 pad back to SCIA_RX once the transmitter is
//   completely idle (FIFO empty AND shift register finished). If the FIFO
//   still holds bytes of a burst (SCI_Write_Buffer), the pad stays on the
//   transmit side and a later EOT performs the switch.
//
static __interrupt void SCI_Tx_Isr(void)
{
    //
    // End of transmission: in UART_TXINT_MODE_EOT the TX interrupt asserts
    // once the transmitter is completely idle (FIFO empty AND shift register
    // finished), so this is the safe point to hand the shared pad back to
    // SCIA_RX.
    //
    if(((HWREG(UARTA_BASE + UART_O_FR) & UART_FR_TXFE) == UART_FR_TXFE) &&
       (UART_isBusy(UARTA_BASE) == false))
    {
        GPIO_setPinConfig(GPIO_28_SCIA_RX);
    }

    //
    // Disarm the TX interrupt: the EOT-mode TX flag asserts on the "idle"
    // LEVEL, so leaving it enabled would make the ISR retrigger forever
    // while the line is idle. SCI_Write() re-arms it before every byte.
    //
    UART_disableInterrupt(UARTA_BASE, UART_INT_TX);
    UART_clearInterruptStatus(UARTA_BASE, UART_INT_TX | UART_INT_EOT);

    //
    // The UART latches a global interrupt flag whenever it raises an
    // interrupt. While that flag is set the UART cannot raise another one,
    // so it has to be cleared here on every pass (same pattern as TI's
    // uart_ex1_echoback example). Without this the next transmission's
    // interrupt never fires and the shared pad stays on UARTA_TX, which
    // permanently disconnects the SCIA receive path.
    //
    UART_clearGlobalInterruptFlag(UARTA_BASE);

    Interrupt_clearACKGroup(INTERRUPT_ACK_GROUP9);
}

//
// SCI_Wait_Tx_Idle - Bounded wait until the transmitter is idle
//   The UART has a transmit FIFO, so UART_writeChar() returns as soon as the
//   byte has been pushed into the FIFO. Two conditions are therefore checked:
//   first the FIFO must be empty (FR.TXFE) and then the shift register must
//   have finished the last stop bit (FR.BUSY = 0). Checking only BUSY would
//   race with the very first byte, because the transmitter may not have
//   started yet when the poll is executed.
//   At the end the shared pad is handed back to SCIA_RX deterministically,
//   which also covers the case where the EOT interrupt has not been serviced
//   yet (for example while the CPU interrupts are masked); a pending EOT
//   flag is cleared so no stray interrupt switches the pad afterwards.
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

    GPIO_setPinConfig(GPIO_28_SCIA_RX);
    //
    // Fully disarm and clear the TX interrupt path: a pending TX/EOT flag
    // or the latched global interrupt flag would otherwise fire a stray
    // interrupt (or silently block the next one) after the pad has already
    // been restored by this polling fallback.
    //
    UART_disableInterrupt(UARTA_BASE, UART_INT_TX);
    UART_clearInterruptStatus(UARTA_BASE, UART_INT_TX | UART_INT_EOT);
    UART_clearGlobalInterruptFlag(UARTA_BASE);
}

//
// SCI_Write - Send one byte through UARTA on the shared pad
//   The pad is switched to UARTA_TX first; it returns to SCIA_RX when the
//   TX interrupt (UART_TXINT_MODE_EOT) fires after the byte has completely
//   left the chip. The interrupt is armed only AFTER the byte sits in the
//   FIFO: the EOT-mode TX flag asserts whenever the transmitter is
//   completely idle, so enabling it before the write would fire immediately
//   and switch the pad back to RX before a single bit left the chip.
//   Disabling it first also kills any stale pending interrupt from the
//   previous transmission.
//
void SCI_Write(uint16_t ch)
{
    UART_disableInterrupt(UARTA_BASE, UART_INT_TX);
    GPIO_setPinConfig(GPIO_28_UARTA_TX);
    UART_clearInterruptStatus(UARTA_BASE, UART_INT_TX | UART_INT_EOT);
    UART_writeChar(UARTA_BASE, (uint8_t)ch);
    UART_enableInterrupt(UARTA_BASE, UART_INT_TX);
}

//
// SCI_Write_Buffer - Send a fixed-length string (no trailing '\0')
//   The pad is switched once for the whole burst: if the FIFO drains
//   between two bytes the TX interrupt would otherwise flap the pad.
//   The interrupt is armed after the last byte (the FIFO then still holds
//   data or the shift register is busy, so the idle assertion happens
//   exactly at the end of the burst). SCI_Wait_Tx_Idle() restores the
//   receive side at the end of the burst as a deterministic fallback.
//
void SCI_Write_Buffer(const char *str, uint16_t len)
{
    uint16_t i;

    UART_disableInterrupt(UARTA_BASE, UART_INT_TX);
    GPIO_setPinConfig(GPIO_28_UARTA_TX);
    UART_clearInterruptStatus(UARTA_BASE, UART_INT_TX | UART_INT_EOT);
    for(i = 0U; i < len; i++)
    {
        UART_writeChar(UARTA_BASE, (uint8_t)str[i]);
    }
    UART_enableInterrupt(UARTA_BASE, UART_INT_TX);
    SCI_Wait_Tx_Idle();
}

#endif /* SCI_TWO_WIRE == 1 */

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
// End of file
//
