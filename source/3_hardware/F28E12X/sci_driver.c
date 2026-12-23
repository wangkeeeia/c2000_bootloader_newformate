/*!
 * @file sci_driver.c
 *
 *  SCI/UART link driver for the F28E12 bootloader - two wire version
 *
 *  ACTIVE CONFIGURATION (both pins are already available on the board, no
 *  hardware change needed):
 *      RX : GPIO28  = SCIA_RX   (SCI_A module,  clocked from LSPCLK)
 *      TX : GPIO224 = UARTA_TX  (UART_A module, clocked from SYSCLK)
 *
 *  Both directions are polled, no interrupt is involved. The two peripherals
 *  are completely independent and each direction only needs matching baud
 *  rate and 8-N-1 format. The split between two different modules is forced
 *  by the pin mux: GPIO224 has an UARTA_TX mux but no SCIA_TX, and GPIO28 has
 *  SCIA_RX but no UARTA_RX.
 *
 *  Reference implementations kept commented out at the end of this file:
 *      1. Single wire half duplex on GPIO28 (SCIA_RX + UARTA_TX time
 *         multiplexed, pin switched back in the UART transmit EOT interrupt).
 *         Did not respond on the bench; kept for later debugging.
 *      2. Original two wire SCIB link on GPIO18 (TX) / GPIO19 (RX).
 */

#include "sci_driver.h"
#include "time_driver.h"
#include "source/1_user/main.h"
#include "source/1_user/code_config.h"

#include "device.h"

//
// Two wire configuration
//
#define SCI_RX_BASE                 SCIA_BASE
#define SCI_RX_CLK_FREQ             DEVICE_LSPCLK_FREQ

#define SCI_TX_BASE                 UARTA_BASE
#define SCI_TX_CLK_FREQ             DEVICE_SYSCLK_FREQ

#define SCI_RX_PIN                  28U
#define SCI_TX_PIN                  224U

//
// SCI_Init - Configure both link pins, both peripheral clocks and both modules
//   Starts at the slow handshake baud rate (BAUD_SLOW).
//
void SCI_Init(void)
{
    //
    // RX pin: GPIO28 as SCIA_RX, input with pull-up so the wire idles high
    //
    GPIO_setPinConfig(GPIO_28_SCIA_RX);
    GPIO_setDirectionMode(SCI_RX_PIN, GPIO_DIR_MODE_IN);
    GPIO_setPadConfig(SCI_RX_PIN, GPIO_PIN_TYPE_PULLUP);
    GPIO_setQualificationMode(SCI_RX_PIN, GPIO_QUAL_ASYNC);

    //
    // TX pin: GPIO224 as UARTA_TX, push-pull output
    //
    GPIO_setPinConfig(GPIO_224_UARTA_TX);
    GPIO_setDirectionMode(SCI_TX_PIN, GPIO_DIR_MODE_OUT);
    GPIO_setPadConfig(SCI_TX_PIN, GPIO_PIN_TYPE_STD);
    GPIO_setQualificationMode(SCI_TX_PIN, GPIO_QUAL_ASYNC);

    //
    // Bring SCI_A and UART_A out of reset and enable their clocks. Both are
    // communication peripherals: SYSCTL_PERIPH_RES_SCIA = 0x0201 and
    // SYSCTL_PERIPH_RES_UARTA = 0x0401, which the driverlib decodes into the
    // second word of the peripheral clock control register (SYSCTL_O_PERCLKCR
    // + 2) - SCI_A in bit 2 and UART_A in bit 4.
    //
    EALLOW;
    SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_SCIA);
    SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_UARTA);
    HWREG(CPUSYS_BASE + SYSCTL_O_PERCLKCR + 2U) |= ((1UL << 2U) | (1UL << 4U));
    EDIS;
    asm(" RPT #5 || NOP");

    //
    // Receive path: SCI_A, 8-N-1, non-FIFO polled mode
    //
    SCI_resetChannels(SCI_RX_BASE);
    SCI_setConfig(SCI_RX_BASE, SCI_RX_CLK_FREQ, BAUD_SLOW,
                  SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE | SCI_CONFIG_PAR_NONE);
    SCI_enableModule(SCI_RX_BASE);
    SCI_performSoftwareReset(SCI_RX_BASE);

    //
    // Transmit path: UART_A, 8-N-1, polled (no transmit interrupt used)
    //
    UART_setConfig(SCI_TX_BASE, SCI_TX_CLK_FREQ, BAUD_SLOW,
                   UART_CONFIG_WLEN_8 | UART_CONFIG_STOP_ONE | UART_CONFIG_PAR_NONE);
}

//
// SCI_Set_Baud - Reconfigure both directions to a new baud rate
//   SCI_setConfig()/UART_setConfig() call the module disable and enable; TI
//   explicitly requires that "the user should ensure that all the data has been
//   sent before disable the module during transmission", otherwise the byte
//   currently being shifted out is truncated. This routine polls until the
//   transmitter is idle (with a timeout so a hardware fault cannot hang it),
//   then switches the baud rate of the transmit and the receive path together.
//
void SCI_Set_Baud(uint32_t baud)
{
    SCI_Wait_Tx_Idle();

    SCI_setConfig(SCI_RX_BASE, SCI_RX_CLK_FREQ, baud,
                  SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE | SCI_CONFIG_PAR_NONE);

    UART_setConfig(SCI_TX_BASE, SCI_TX_CLK_FREQ, baud,
                   UART_CONFIG_WLEN_8 | UART_CONFIG_STOP_ONE | UART_CONFIG_PAR_NONE);
}

//
// SCI_Wait_Tx_Idle - Bounded wait until the transmitter is idle
//
void SCI_Wait_Tx_Idle(void)
{
    uint32_t wait;

    for(wait = 0U; wait < BAUD_WAIT_TX_TIMEOUT; wait++)
    {
        if(UART_isBusy(SCI_TX_BASE) == false)
        {
            break;
        }
    }
}

//
// SCI_Read - Blocking polled receive with timeout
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

        if(SCI_isDataAvailableNonFIFO(SCI_RX_BASE))
        {
            rxData = SCI_readCharBlockingNonFIFO(SCI_RX_BASE);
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
    UART_writeChar(SCI_TX_BASE, (uint8_t)ch);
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
// SCI_DeInit - Release the link before jumping to the application
//   Both modules go back to reset and both pins are left as plain inputs so
//   the application can configure them from scratch.
//
void SCI_DeInit(void)
{
    UART_disableModule(SCI_TX_BASE);

    EALLOW;
    SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_SCIA);
    SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_UARTA);
    EDIS;

    GPIO_setPinConfig(GPIO_28_GPIO28);
    GPIO_setDirectionMode(SCI_RX_PIN, GPIO_DIR_MODE_IN);
    GPIO_setPadConfig(SCI_RX_PIN, GPIO_PIN_TYPE_PULLUP);
    GPIO_setQualificationMode(SCI_RX_PIN, GPIO_QUAL_ASYNC);

    GPIO_setPinConfig(GPIO_224_GPIO224);
    GPIO_setDirectionMode(SCI_TX_PIN, GPIO_DIR_MODE_IN);
    GPIO_setPadConfig(SCI_TX_PIN, GPIO_PIN_TYPE_PULLUP);
    GPIO_setQualificationMode(SCI_TX_PIN, GPIO_QUAL_ASYNC);
}

/* ==========================================================================
 *  Reference only - single wire half duplex on GPIO28. Not compiled.
 *  Kept exactly as written, for later debugging of the one-wire scheme.
 *  SCI_Read() / SCI_Write_Buffer() are scheme independent and are already
 *  part of the active code above.
 * ==========================================================================
 *
 * //
 * // Single wire configuration
 * //
 * #define SCI_TX_BASE                 UARTA_BASE
 * #define SCI_TX_CLK_FREQ             DEVICE_SYSCLK_FREQ
 *
 * #define SCI_RX_BASE                 SCIA_BASE
 * #define SCI_RX_CLK_FREQ             DEVICE_LSPCLK_FREQ
 *
 * #define SCI_WIRE_PIN                28U
 *
 * //
 * // Set by SCI_Tx_ISR once GPIO28 is back in the receive direction
 * //
 * static volatile bool s_tx_done = true;
 *
 * static void SCI_Pin_Rx(void);
 * static void SCI_Pin_Tx(void);
 * static void SCI_Rx_Flush(void);
 *
 * __interrupt void SCI_Tx_ISR(void);
 *
 * //
 * // SCI_Pin_Rx - Park GPIO28 in the receive direction (SCIA_RX)
 * //   The pin becomes an input with the internal pull-up enabled, so the wire
 * //   idles high and the host can drive it.
 * //
 * static void SCI_Pin_Rx(void)
 * {
 *     GPIO_setPinConfig(GPIO_28_SCIA_RX);
 *     GPIO_setDirectionMode(SCI_WIRE_PIN, GPIO_DIR_MODE_IN);
 *     GPIO_setPadConfig(SCI_WIRE_PIN, GPIO_PIN_TYPE_PULLUP);
 *     GPIO_setQualificationMode(SCI_WIRE_PIN, GPIO_QUAL_ASYNC);
 * }
 *
 * //
 * // SCI_Pin_Tx - Drive GPIO28 from the UART_A transmitter (UARTA_TX)
 * //
 * static void SCI_Pin_Tx(void)
 * {
 *     GPIO_setPinConfig(GPIO_28_UARTA_TX);
 *     GPIO_setDirectionMode(SCI_WIRE_PIN, GPIO_DIR_MODE_OUT);
 *     GPIO_setPadConfig(SCI_WIRE_PIN, GPIO_PIN_TYPE_STD);
 *     GPIO_setQualificationMode(SCI_WIRE_PIN, GPIO_QUAL_ASYNC);
 * }
 *
 * //
 * // SCI_Rx_Flush - Drop whatever the receiver latched while the pin was in the
 * //   transmit direction. SCI_A is not connected to the pad during that time, so
 * //   its input floats and it can latch a spurious character, or be in the middle
 * //   of shifting in a bogus frame built from our own data bits. A software reset
 * //   aborts that half-received frame and clears the error flags, so the receiver
 * //   is byte aligned again when the host answers. Called right after the pin
 * //   returns to SCIA_RX, which is long before the host starts to respond.
 * //
 * static void SCI_Rx_Flush(void)
 * {
 *     while(SCI_isDataAvailableNonFIFO(SCI_RX_BASE))
 *     {
 *         (void)SCI_readCharNonBlocking(SCI_RX_BASE);
 *     }
 *
 *     SCI_performSoftwareReset(SCI_RX_BASE);
 * }
 *
 * //
 * // SCI_Tx_ISR - UART_A transmit interrupt (EOT mode)
 * //   Asserted once the byte has completely left the shifter. This is the only
 * //   place where the wire is given back, so the switch happens exactly one stop
 * //   bit after the last data bit - no fixed delay is involved.
 * //
 * //   A new byte may already have been queued by SCI_Write() before this handler
 * //   runs (the EOT flag is a level, so it stays pending while the transmitter
 * //   rests between two bytes). In that case the transmitter is busy again and
 * //   the pin has to stay in the transmit direction; the interrupt is re-armed
 * //   and fires at the real end of the new byte.
 * //
 * //   s_tx_done is set last, right before the interrupt is acknowledged, so
 * //   SCI_Write() knows the pin is released only when nothing is left to do.
 * //
 * __interrupt void SCI_Tx_ISR(void)
 * {
 *     UART_disableInterrupt(SCI_TX_BASE, UART_INT_TX);
 *     UART_clearInterruptStatus(SCI_TX_BASE, UART_INT_TX);
 *
 *     if(UART_isBusy(SCI_TX_BASE) == false)
 *     {
 *         SCI_Pin_Rx();
 *         SCI_Rx_Flush();
 *         s_tx_done = true;
 *     }
 *     else
 *     {
 *         UART_enableInterrupt(SCI_TX_BASE, UART_INT_TX);
 *     }
 *
 *     UART_clearGlobalInterruptFlag(SCI_TX_BASE);
 *     Interrupt_clearACKGroup(INTERRUPT_ACK_GROUP9);
 * }
 *
 * //
 * // SCI_Init - Configure GPIO28, both peripheral clocks and both modules
 * //   Starts at the slow handshake baud rate (BAUD_SLOW).
 * //
 * void SCI_Init(void)
 * {
 *     //
 *     // Start with the wire released (receive direction)
 *     //
 *     SCI_Pin_Rx();
 *
 *     //
 *     // Bring SCI_A and UART_A out of reset and enable their clocks. Both are
 *     // communication peripherals: SYSCTL_PERIPH_RES_SCIA = 0x0201 and
 *     // SYSCTL_PERIPH_RES_UARTA = 0x0401, which the driverlib decodes into the
 *     // second word of the peripheral clock control register (SYSCTL_O_PERCLKCR
 *     // + 2) - SCI_A in bit 2 and UART_A in bit 4, the same layout the old SCIB
 *     // code used for its bit 3.
 *     //
 *     EALLOW;
 *     SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_SCIA);
 *     SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_UARTA);
 *     HWREG(CPUSYS_BASE + SYSCTL_O_PERCLKCR + 2U) |= ((1UL << 2U) | (1UL << 4U));
 *     EDIS;
 *     asm(" RPT #5 || NOP");
 *
 *     //
 *     // Receive path: SCI_A, 8-N-1, non-FIFO polled mode (same as before)
 *     //
 *     SCI_resetChannels(SCI_RX_BASE);
 *     SCI_setConfig(SCI_RX_BASE, SCI_RX_CLK_FREQ, BAUD_SLOW,
 *                   SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE | SCI_CONFIG_PAR_NONE);
 *     SCI_enableModule(SCI_RX_BASE);
 *     SCI_performSoftwareReset(SCI_RX_BASE);
 *
 *     //
 *     // Transmit path: UART_A, 8-N-1, transmit interrupt in EOT mode so the pin
 *     // can be released as soon as the stop bit has been shifted out
 *     //
 *     UART_setConfig(SCI_TX_BASE, SCI_TX_CLK_FREQ, BAUD_SLOW,
 *                    UART_CONFIG_WLEN_8 | UART_CONFIG_STOP_ONE | UART_CONFIG_PAR_NONE);
 *     UART_setTxIntMode(SCI_TX_BASE, UART_TXINT_MODE_EOT);
 *     UART_disableInterrupt(SCI_TX_BASE, UART_INT_TX);
 *     UART_clearInterruptStatus(SCI_TX_BASE, UART_INT_TX);
 *
 *     //
 *     // Register the pin switch handler. The PIE has to be initialised before
 *     // this call (Hardware_Initialization() does that), and the UART interrupt
 *     // is only enabled around a transmission, never permanently.
 *     //
 *     Interrupt_register(INT_UARTA, &SCI_Tx_ISR);
 *     Interrupt_enable(INT_UARTA);
 * }
 *
 * //
 * // SCI_Set_Baud - Reconfigure both directions to a new baud rate
 * //   SCI_setConfig()/UART_setConfig() call the module disable and enable; TI
 * //   explicitly requires that "the user should ensure that all the data has been
 * //   sent before disable the module during transmission", otherwise the byte
 * //   currently being shifted out is truncated. This routine polls until the
 * //   transmitter is idle (with a timeout so a hardware fault cannot hang it),
 * //   then switches the baud rate of the transmit and the receive path together.
 * //
 * void SCI_Set_Baud(uint32_t baud)
 * {
 *     SCI_Wait_Tx_Idle();
 *
 *     SCI_setConfig(SCI_RX_BASE, SCI_RX_CLK_FREQ, baud,
 *                   SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE | SCI_CONFIG_PAR_NONE);
 *
 *     UART_setConfig(SCI_TX_BASE, SCI_TX_CLK_FREQ, baud,
 *                    UART_CONFIG_WLEN_8 | UART_CONFIG_STOP_ONE | UART_CONFIG_PAR_NONE);
 *     UART_setTxIntMode(SCI_TX_BASE, UART_TXINT_MODE_EOT);
 * }
 *
 * //
 * // SCI_Write - Send one byte over the single wire
 * //
 * void SCI_Write(uint16_t ch)
 * {
 *     bool intState;
 *     uint32_t wait;
 *
 *     //
 *     // The pin switch and the interrupt arming must not be split by a UART
 *     // interrupt: a stale EOT flag left over from the previous byte could
 *     // otherwise put the pin back into receive mode while this byte is being
 *     // shifted out.
 *     //
 *     intState = Interrupt_disableGlobal();
 *
 *     SCI_Wait_Tx_Idle();
 *
 *     UART_disableInterrupt(SCI_TX_BASE, UART_INT_TX);
 *     UART_clearInterruptStatus(SCI_TX_BASE, UART_INT_TX);
 *
 *     s_tx_done = false;
 *     SCI_Pin_Tx();
 *     UART_writeChar(SCI_TX_BASE, (uint8_t)ch);
 *
 *     if(intState == false)
 *     {
 *         //
 *         // Interrupts are available: the handler releases the wire at EOT
 *         //
 *         UART_enableInterrupt(SCI_TX_BASE, UART_INT_TX);
 *         Interrupt_enableGlobal();
 *
 *         //
 *         // Wait until the handler has actually switched the pin back. SCI_Write()
 *         // must never return with the transmit interrupt still armed: a command
 *         // byte is often followed immediately by a Flash erase or program, and
 *         // the handler (Flash resident code) has to be finished before the
 *         // Flash controller goes busy.
 *         //
 *         for(wait = 0U; wait < BAUD_WAIT_TX_TIMEOUT; wait++)
 *         {
 *             if(s_tx_done == true)
 *             {
 *                 break;
 *             }
 *         }
 *     }
 *
 *     if(s_tx_done == false)
 *     {
 *         //
 *         // Interrupts are masked or the handler never came back. Fall back to a
 *         // polled release so the wire is never left driven.
 *         //
 *         SCI_Wait_Tx_Idle();
 *         UART_disableInterrupt(SCI_TX_BASE, UART_INT_TX);
 *         UART_clearInterruptStatus(SCI_TX_BASE, UART_INT_TX);
 *         SCI_Pin_Rx();
 *         SCI_Rx_Flush();
 *         s_tx_done = true;
 *     }
 * }
 *
 * //
 * // SCI_DeInit - Release the link before jumping to the application
 * //   Both modules go back to reset, the interrupt is removed and GPIO28 is left
 * //   as a plain input so the application can configure it from scratch.
 * //
 * void SCI_DeInit(void)
 * {
 *     s_tx_done = true;
 *
 *     Interrupt_disable(INT_UARTA);
 *
 *     UART_disableInterrupt(SCI_TX_BASE, UART_INT_TX);
 *     UART_clearInterruptStatus(SCI_TX_BASE, UART_INT_TX);
 *     UART_disableModule(SCI_TX_BASE);
 *     Interrupt_unregister(INT_UARTA);
 *
 *     EALLOW;
 *     SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_SCIA);
 *     SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_UARTA);
 *     EDIS;
 *
 *     GPIO_setPinConfig(GPIO_28_GPIO28);
 *     GPIO_setDirectionMode(SCI_WIRE_PIN, GPIO_DIR_MODE_IN);
 *     GPIO_setPadConfig(SCI_WIRE_PIN, GPIO_PIN_TYPE_PULLUP);
 *     GPIO_setQualificationMode(SCI_WIRE_PIN, GPIO_QUAL_ASYNC);
 * }
 *
 * ========================================================================== */

/* ==========================================================================
 *  Reference only - previous two-wire version (SCIB on GPIO18 / GPIO19)
 *  Keep for the bench setup with two separate wires. Not compiled.
 * ==========================================================================
 *
 * void SCI_Init(void)
 * {
 *     GPIO_setPinConfig(GPIO_18_SCIB_TX);
 *     GPIO_setDirectionMode(18, GPIO_DIR_MODE_OUT);
 *     GPIO_setPadConfig(18, GPIO_PIN_TYPE_STD);
 *     GPIO_setQualificationMode(18, GPIO_QUAL_ASYNC);
 *
 *     GPIO_setPinConfig(GPIO_19_SCIB_RX);
 *     GPIO_setDirectionMode(19, GPIO_DIR_MODE_IN);
 *     GPIO_setPadConfig(19, GPIO_PIN_TYPE_STD);
 *     GPIO_setQualificationMode(19, GPIO_QUAL_ASYNC);
 *
 *     EALLOW;
 *     SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_SCIB);
 *     HWREG(CPUSYS_BASE + SYSCTL_O_PERCLKCR + 2U) |= (1UL << 3U);
 *     EDIS;
 *     asm(" RPT #5 || NOP");
 *
 *     SCI_resetChannels(SCIB_BASE);
 *     SCI_setConfig(SCIB_BASE, DEVICE_LSPCLK_FREQ, BAUD_SLOW,
 *                   SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE | SCI_CONFIG_PAR_NONE);
 *     SCI_enableModule(SCIB_BASE);
 *     SCI_performSoftwareReset(SCIB_BASE);
 * }
 *
 * void SCI_Set_Baud(uint32_t baud)
 * {
 *     SCI_Wait_Tx_Idle();
 *
 *     SCI_setConfig(SCIB_BASE, DEVICE_LSPCLK_FREQ, baud,
 *                   SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE | SCI_CONFIG_PAR_NONE);
 * }
 *
 * void SCI_Wait_Tx_Idle(void)
 * {
 *     uint32_t wait;
 *
 *     for(wait = 0U; wait < BAUD_WAIT_TX_TIMEOUT; wait++)
 *     {
 *         if(SCI_isTransmitterBusy(SCIB_BASE) == false)
 *         {
 *             break;
 *         }
 *     }
 * }
 *
 * void SCI_Read(uint16_t *ch)
 * {
 *     uint16_t rxData;
 *
 *     while(1)
 *     {
 *         if(TMR_Is_TimeOut())
 *         {
 *             *ch = COMMAND_NACK;
 *             return;
 *         }
 *
 *         if(SCI_isDataAvailableNonFIFO(SCIB_BASE))
 *         {
 *             rxData = SCI_readCharBlockingNonFIFO(SCIB_BASE);
 *             *ch = (uint8_t)rxData;
 *             return;
 *         }
 *     }
 * }
 *
 * void SCI_Write(uint16_t ch)
 * {
 *     SCI_writeCharBlockingNonFIFO(SCIB_BASE, ch);
 * }
 *
 * ========================================================================== */

//
// End of file
//
