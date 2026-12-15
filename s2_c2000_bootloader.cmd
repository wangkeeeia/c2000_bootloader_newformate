/*
 * s2_c2000_bootloader.cmd
 *
 * Flash build linker script (CCS build configuration CPU1_FLASH)
 *
 * Differences from the RAM build script s2_c2000_bootloader_ram.cmd:
 *   1. BEGIN moved from 0x000000 to 0x080000. After reset the C28x Boot ROM
 *      always branches to the Flash entry 0x080000, so codestart must land
 *      exactly there.
 *   2. Read-only and code sections (.text / .cinit / .switch / .const /
 *      .init_array) are placed in FLASH_BL (0x080002 - 0x081FFF, Sector 0~7)
 *      instead of RAM.
 *   3. .TI.ramfunc changed from "RAM only" to LOAD = FLASH_BL / RUN = RAMM0:
 *      the flash erase/program helpers keep a load image in Flash and are
 *      copied into RAMM0 by the memcpy at the start of Hardware_Init() after
 *      power-up (the CPU cannot fetch from Flash while it is busy).
 *   4. .bss / .data / .sysmem / stack stay in RAM (RAMGS0_BL_DATA,
 *      RAMGS0_BL_STACK) because they are writable data.
 */

MEMORY
{
   /* BEGIN holds codestart (the first jump instruction after reset).
      It must match the Boot ROM power-on branch address 0x080000. */
   BEGIN            : origin = 0x080000, length = 0x000002
   BOOT_RSVD        : origin = 0x000002, length = 0x000126     /* Part of M0, BOOT rom will use this for stack */
   RAMM0            : origin = 0x000128, length = 0x0002D8
   RAMM1            : origin = 0x000400, length = 0x000400

   /* Bootloader dedicated RAM (kept apart from the APP image: load addresses
      must not overlap the application. APP uses RAMM1 (0x400) stack plus the
      low part of RAMGS0 (0xC000~0xC696); the bootloader uses the high part). */
   RAMGS0_BL_DATA   : origin = 0x00D000, length = 0x000400
   RAMGS0_BL_STACK  : origin = 0x00D400, length = 0x000400

   /* Flash Banks
      Bootloader reserved area : 0x080000 - 0x081FFF (Sector 0~7, 8K words)
      Application area         : 0x082000 - 0x08CFFF (Sector 8~51)
      DataLog/reserved area    : 0x08D000 - 0x08FFFF (Sector 52~63)
      Note: this build (CPU1_FLASH) runs from Flash. The two areas outside
            Sector 0~7 are only listed to document the address map; they are
            not referenced in SECTIONS and belong to the APP project. */
   FLASH_BL                  : origin = 0x080002, length = 0x001FFE
   FLASH_APP                 : origin = 0x082000, length = 0x00B000
   FLASH_BANK0_SEC_52_63     : origin = 0x08D000, length = 0x003000
   RESET            : origin = 0x3FFFC0, length = 0x000002
}


SECTIONS
{
   codestart        : > BEGIN
   .text            : > FLASH_BL
   .cinit           : > FLASH_BL
   .switch          : > FLASH_BL
   .reset           : > RESET, TYPE = DSECT /* not used, */

   .stack           : > RAMGS0_BL_STACK
#if defined(__TI_EABI__)
   .bss             : > RAMGS0_BL_DATA
   .bss:output      : > RAMGS0_BL_DATA
   .init_array      : > FLASH_BL
   .const           : > FLASH_BL
   .data            : > RAMGS0_BL_DATA
   .sysmem          : > RAMGS0_BL_DATA
#else
   .pinit           : > FLASH_BL
   .ebss            : > RAMGS0_BL_DATA
   .econst          : > FLASH_BL
   .esysmem         : > RAMGS0_BL_DATA
#endif

   ramgs0 : >> RAMGS0_BL_DATA

   /* Flash erase/program helper functions: load image in Flash (FLASH_BL),
      run address in RAMM0. RamfuncsLoadStart/LoadSize/RunStart are generated
      by the linker and consumed by the memcpy in Hardware_Init(). */
#if defined(__TI_EABI__)
   .TI.ramfunc : {} LOAD = FLASH_BL,
                    RUN = RAMM0,
                    LOAD_START(RamfuncsLoadStart),
                    LOAD_SIZE(RamfuncsLoadSize),
                    LOAD_END(RamfuncsLoadEnd),
                    RUN_START(RamfuncsRunStart),
                    RUN_SIZE(RamfuncsRunSize),
                    RUN_END(RamfuncsRunEnd),
                    ALIGN(8)
#else
   .TI.ramfunc : {} LOAD = FLASH_BL,
                    RUN = RAMM0,
                    LOAD_START(_RamfuncsLoadStart),
                    LOAD_SIZE(_RamfuncsLoadSize),
                    LOAD_END(_RamfuncsLoadEnd),
                    RUN_START(_RamfuncsRunStart),
                    RUN_SIZE(_RamfuncsRunSize),
                    RUN_END(_RamfuncsRunEnd),
                    ALIGN(8)
#endif

}

/*
//===========================================================================
// End of file.
//===========================================================================
*/
