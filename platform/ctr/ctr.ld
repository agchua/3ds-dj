/* Three page-aligned parts one after the other (docs/facts-app.md section 1). __base is given by the build tool. */
OUTPUT_ARCH(arm)
ENTRY(_start)
PHDRS { code PT_LOAD FLAGS(5); ro PT_LOAD FLAGS(4); rw PT_LOAD FLAGS(6); }
SECTIONS {
  . = __base;
  .text : { KEEP(*(.init)) *(.text .text.*) *(.glue_7 .glue_7t .vfp11_veneer .v4_bx .iplt) . = ALIGN(4096); } :code
  .rodata : { *(.rodata .rodata.*) *(.constdata*) . = ALIGN(4096); } :ro
  .data : { *(.data .data.*) *(.igot.plt .rel.iplt) . = ALIGN(4); } :rw
  .bss (NOLOAD) : { . = ALIGN(8); __bss_start = .; *(.bss .bss.* COMMON) . = ALIGN(8); *(.stack) . = ALIGN(8); __bss_end = .; } :rw
  .ARM.attributes 0 : { *(.ARM.attributes) }
  /DISCARD/ : { *(.debug* .ARM.exidx* .ARM.extab* .comment .note* .eh_frame*) }
}
