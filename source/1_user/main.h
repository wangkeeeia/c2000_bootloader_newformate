/*!
 * @file main.h
 *
 *  Bootloader main header - command definitions and public prototypes
 *  Ported from the CMS32 bootloader architecture for F28E12 (C2000)
 */

#ifndef MAIN_H_
#define MAIN_H_

#include <stdint.h>
#include <stdbool.h>

//********************* Command definitions ***********************************

#define COMMAND_NACK            0x01U
#define COMMAND_HANDSHAKE       'B'
#define COMMAND_READ_EEPROM     'F'
#define COMMAND_LOAD_EEPROM     'E'
#define COMMAND_READ_FLASH      'N'
#define COMMAND_LOAD_FLASH      'M'
#define COMMAND_SET_ADDRESS     'D'
#define COMMAND_CHANGE_BAUD     '*'
#define COMMAND_PROBE           'P'
#define ETX                     0x03U
#define COMMAND_ERROR           '?'

//********************* Public function prototypes ****************************

uint32_t main(void);

#endif /* MAIN_H_ */
