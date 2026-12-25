/* ARM9 program in ARM9 RAM. 0x08006000 is inside what all three loaders accept (facts-bare-arm11.md 1.2); below 0x08000040 lie the exception vectors. */
OUTPUT_FORMAT("elf32-littlearm") OUTPUT_ARCH(arm) ENTRY(_start)
MEMORY { RAM (rwx) : ORIGIN = 0x08006000, LENGTH = 0x000F0000 }
PHDRS { all PT_LOAD FLAGS(7); }
SECTIONS {
  .image : ALIGN(32) { KEEP(*(.start)) *(.text .text.*) *(.rodata .rodata.*) *(.data .data.*) . = ALIGN(32); } > RAM :all
  .bss (NOLOAD) : ALIGN(32) { __bss = .; *(.bss .bss.* COMMON) . = ALIGN(32); __bss_end = .; } > RAM :NONE
  .stack (NOLOAD) : ALIGN(32) { . += 0x4000; __stack_top = .; . += 0x400; __exc_stack_top = .; } > RAM :NONE
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) }
}
ASSERT(_start == 0x08006000, "entry must come first")
