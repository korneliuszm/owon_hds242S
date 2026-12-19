MEMORY { RAM (rwx) : ORIGIN = 0x20010000, LENGTH = 1K }
SECTIONS { .text : { *(.entry) *(.text*) *(.rodata*) } > RAM
           /DISCARD/ : { *(.data*) *(.bss*) *(.ARM.*) *(.comment) } }
