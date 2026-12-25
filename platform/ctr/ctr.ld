/* Three page-aligned parts one after the other (docs/facts-app.md section 1). __base is given by the build tool. */
OUTPUT_ARCH(arm)
ENTRY(_start)
PHDRS { code PT_LOAD FLAGS(5); ro PT_LOAD FLAGS(4); rw PT_LOAD FLAGS(6); }
SECTIONS {
  . = __base;
  .text : { KEEP(*(.init)) *(.text .text.*) *(.glue_7 .glue_7t .vfp11_veneer .v4_bx .iplt) . = ALIGN(4096); } :code
  .rodata : { *(.rodata .rodata.*) *(.constdata*) . = ALIGN(4096); } :ro
  .data : { __vd = .; *core_viz_*.o(.data .data.*) __vde = .; *(.data .data.*) *(.igot.plt .rel.iplt) . = ALIGN(4); } :rw
  .bss (NOLOAD) : { . = ALIGN(8); __bss_start = .;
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
    *(.bss .bss.* COMMON) . = ALIGN(8); *(.stack) . = ALIGN(8); __bss_end = .; } :rw
  .ARM.attributes 0 : { *(.ARM.attributes) }
  /DISCARD/ : { *(.debug* .ARM.exidx* .ARM.extab* .comment .note* .eh_frame*) }
}
ASSERT(__vd == __vde, "a visual has an initialised variable: see viz.h")
