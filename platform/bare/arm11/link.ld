/* ARM11 program. Two loaded parts, both inside what Luma3DS, boot9strap and fastboot3DS accept (facts-bare-arm11.md 1.2, facts-bare-arm9.md 1.1):
   AXI   = fast on-chip RAM: start code, exception vectors, kernel, drivers and the sound engine.
   FCRAM = everything else (interface, visuals, decoder), all .bss that is large, stacks. 0x22000000.. (64 MB) is the arena, not in the file. */
OUTPUT_FORMAT("elf32-littlearm") OUTPUT_ARCH(arm) ENTRY(_start)
MEMORY {
  AXI   (rwx) : ORIGIN = 0x1FF80000, LENGTH = 0x7FC00   /* ends below 0x1FFFFC00: the loader's stub and the boot words follow */
  FCRAM (rwx) : ORIGIN = 0x21000000, LENGTH = 0x01000000
}
PHDRS { axi PT_LOAD FLAGS(7); fcram PT_LOAD FLAGS(7); }
SECTIONS {
  .axi : ALIGN(32) {
    KEEP(*(.vectors)) KEEP(*(.start))
    *bare_*.o(.text .text.* .rodata .rodata.* .data .data.*)
    *core_engine.o(.text .text.* .rodata .rodata.* .data .data.*) *core_deck.o(.text .text.* .rodata .rodata.* .data .data.*)
    *core_mixer.o(.text .text.* .rodata .rodata.* .data .data.*) *core_fx.o(.text .text.* .rodata .rodata.* .data .data.*)
    *core_synth.o(.text .text.* .rodata .rodata.* .data .data.*) *core_sampler.o(.text .text.* .rodata .rodata.* .data .data.*)
    *core_seq.o(.text .text.* .rodata .rodata.* .data .data.*) *core_midi.o(.text .text.* .rodata .rodata.* .data .data.*)
    *core_adpcm.o(.text .text.* .rodata .rodata.* .data .data.*) *core_mathx.o(.text .text.* .rodata .rodata.* .data .data.*)
    . = ALIGN(32);
  } > AXI :axi
  .axibss (NOLOAD) : ALIGN(16384) { __axibss = .; *(.tables) *bare_*.o(.bss .bss.* COMMON) . = ALIGN(32); __axibss_end = .; } > AXI :NONE
  .axistack (NOLOAD) : ALIGN(32) { *(.axistack) } > AXI :NONE
  __axi_end = .;
  .fcram : ALIGN(32) { *(.text .text.*) *(.rodata .rodata.*) __vd = .; *core_viz_*.o(.data .data.*) __vde = .; *(.data .data.*) . = ALIGN(32); } > FCRAM :fcram
  .bss (NOLOAD) : ALIGN(32) { __bss = .;
    /* the variables of each set of visuals, together: viz.c keeps one copy per prepared visual */
    . = ALIGN(8); __vb_scope = .; *core_viz_scope*.o(.bss .bss.* COMMON) . = ALIGN(8); __ve_scope = .;
    . = ALIGN(8); __vb_zobel = .; *core_viz_zobel*.o(.bss .bss.* COMMON) . = ALIGN(8); __ve_zobel = .;
    . = ALIGN(8); __vb_ocampo = .; *core_viz_ocampo*.o(.bss .bss.* COMMON) . = ALIGN(8); __ve_ocampo = .;
    . = ALIGN(8); __vb_saguil = .; *core_viz_saguil*.o(.bss .bss.* COMMON) . = ALIGN(8); __ve_saguil = .;
    . = ALIGN(8); __vb_sanso = .; *core_viz_sanso*.o(.bss .bss.* COMMON) . = ALIGN(8); __ve_sanso = .;
    . = ALIGN(8); __vb_magi = .; *core_viz_magi*.o(.bss .bss.* COMMON) . = ALIGN(8); __ve_magi = .;
    . = ALIGN(8); __vb_mecha = .; *core_viz_mecha*.o(.bss .bss.* COMMON) . = ALIGN(8); __ve_mecha = .;
    . = ALIGN(8); __vb_tape = .; *core_viz_tape*.o(.bss .bss.* COMMON) . = ALIGN(8); __ve_tape = .;
    . = ALIGN(8); __vb_race = .; *core_viz_race*.o(.bss .bss.* COMMON) . = ALIGN(8); __ve_race = .;
    . = ALIGN(8); __vb_gen = .; *core_viz_gen*.o(.bss .bss.* COMMON) . = ALIGN(8); __ve_gen = .;
    . = ALIGN(8); __vb_glass = .; *core_viz_glass*.o(.bss .bss.* COMMON) . = ALIGN(8); __ve_glass = .;
    *(.bss .bss.* COMMON) . = ALIGN(32); __bss_end = .; } > FCRAM :NONE
  .stacks (NOLOAD) : ALIGN(32) { *(.stacks) *(.fcbss) } > FCRAM :NONE
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) }
}
ASSERT(_start < __axi_end, "entry not in AXI")
ASSERT(__vd == __vde, "a visual has an initialised variable: see viz.h")
