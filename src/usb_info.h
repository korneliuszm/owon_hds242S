// INFO.TXT of the USB drive: firmware, serial, layout, the loader slots and the data flash. Target only (reads the flash).
#ifndef USB_INFO_H
#define USB_INFO_H

#include "textwin.h"

void usb_info_init(const char *model, const char *version);  // both kept by pointer
void usb_info_refresh(void);  // scans the loader slots (their CRCs take a few ms): at each new mount, not each sector
void usb_info_text(struct tw *w);

#endif
