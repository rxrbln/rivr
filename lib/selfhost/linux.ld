/* rivr - static x86-64 Linux compiler
 * Copyright (C) 2026 René Rebe <rene@exactco.de>
 * SPDX-License-Identifier: GPL-2.0-only
 */
ENTRY(_start)
SECTIONS {
  .text : ALIGN(4096) { *(.text .text.*) }
  .rodata : ALIGN(4096) { *(.rodata .rodata.*) }
  .data : ALIGN(4096) {
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array))
    PROVIDE_HIDDEN(__init_array_end = .);
    PROVIDE_HIDDEN(__fini_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
    KEEP(*(.fini_array))
    PROVIDE_HIDDEN(__fini_array_end = .);
    *(.got .got.* .data .data.*)
  }
  .tdata : ALIGN(64) {
    *(.tdata .tdata.*)
  }
  .tbss : ALIGN(64) {
    *(.tbss .tbss.*)
  }
  .bss : ALIGN(64) { *(.bss.tcb) *(.bss .bss.* COMMON) }
  ASSERT(MAX(ALIGNOF(.tdata), ALIGNOF(.tbss)) <= 64, "unsupported TLS alignment")
}
