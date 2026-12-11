/* Linker script to configure memory regions. */

SEARCH_DIR(.)
GROUP(-lgcc -lc -lnosys)

MEMORY
{
  FLASH (rx)     : ORIGIN = 0x27000, LENGTH = 0xED000 - 0x27000

  /* SRAM required by Softdevice depend on
   * - Attribute Table Size (Number of Services and Characteristics)
   * - Vendor UUID count
   * - Max ATT MTU
   * - Concurrent connection peripheral + central + secure links
   * - Event Len, HVN queue, Write CMD queue
   */ 
  RAM (rwx) :  ORIGIN = 0x20006000, LENGTH = 0x20040000 - 0x20006000
}

SECTIONS
{
  . = ALIGN(4);
  .svc_data :
  {
    PROVIDE(__start_svc_data = .);
    KEEP(*(.svc_data))
    PROVIDE(__stop_svc_data = .);
  } > RAM
  
  .fs_data :
  {
    PROVIDE(__start_fs_data = .);
    KEEP(*(.fs_data))
    PROVIDE(__stop_fs_data = .);
  } > RAM
} INSERT AFTER .data;

/* RAM that survives warm resets (RetainedRTCClock): startup does not initialise it, and
 * the bootloader (which writes only from 0x20007F7C up) leaves the start of application
 * RAM alone. It sits below __data_start__, which Bluefruit hands to the SoftDevice as the
 * application RAM base, so it must not be written while the SoftDevice is enabled.
 * Empty unless something uses section(".noinit"). */
SECTIONS
{
  .noinit (NOLOAD) :
  {
    KEEP(*(.noinit*))
  } > RAM
} INSERT BEFORE .data;

INCLUDE "nrf52_common.ld"
