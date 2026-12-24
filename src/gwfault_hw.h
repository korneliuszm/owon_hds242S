// The fault recovery's hardware side (gwfault.h) and its command, :DEBug:GATEware:FAULt (docs/scpi.md)
#ifndef GWFAULT_HW_H
#define GWFAULT_HW_H

void gwfault_hw_init(void);        // once, when the scope, the screens and the generator are set up
void gwfault_scpi_register(void);

#endif
