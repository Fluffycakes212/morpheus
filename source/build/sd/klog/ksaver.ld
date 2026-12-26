SECTIONS { . = 0; .text : { *(.text.start) *(.text*) *(.rodata*) } /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) } }
