// Host test of the OTA self-test's identity check (main/idn.h); ctest bridge_idn.
#include <stdio.h>

#include "idn.h"

int main(void) {
  static const char *const yes[] = {"OWON,HDS25S,SN123,V8.8.0\r\n", "OpenScopemeter,HDS25S,SER,0.5\r\n",
                                    "OpenScopemeter,HDS25S,SER,loader V9 slot A\r\n", "OpenHDS,HDS25S,SER,0.6\r\n",
                                    "OpenHDS,HDS25S,SER,loader V9 slot B\r\n", "\r\nOpenHDS,HDS2D5S,1,2\r\n",
                                    "OpenHDS,HDS25S,SER,0.15.0\r\n", "FreeHDS,HDS25S,SER,0.16.0\r\n",
                                    "FreeHDS,HDS25S,SER,loader V17 slot A\r\n"};  // X.Y.Z from 0.15.0, X.Y before
  static const char *const no[] = {"", "error\r\n", "OWON,DS1054Z,1,2\r\n", "OpenHDX,HDS25S,1,2\r\n", "Open,HDS25S,1,2\r\n",
                                   "OpenHDS,DSO,1,2\r\n", "FreeHDS,DSO,1,2\r\n", "HDS25S\r\n",
                                   "OpenOSC,ZT703S,SER,0.22.5\r\n",  // a real OpenOSC unit
                                   "OpenOSC,DS1052,SER,0.23.7+FreeHDS.0.19.0\r\n",  // 2026-12-11's brief form, reverted
                                   "OpenOSC,XDM1041,SER,0.23.7+FreeHDS.0.19.0\r\n", "\r\nOpenOSC,DS1052,1,0.24+FreeHDS.1"};
  int fails = 0;
  for (unsigned i = 0; i < sizeof yes / sizeof yes[0]; i++) {
    if (!idn_ok(yes[i])) {
      printf("FAIL accepts %s", yes[i]);
      fails++;
    }
  }
  for (unsigned i = 0; i < sizeof no / sizeof no[0]; i++) {
    if (idn_ok(no[i])) {
      printf("FAIL refuses %s", no[i]);
      fails++;
    }
  }
  printf("%s\n", fails ? "bridge idn: FAILED" : "bridge idn: OK");
  return fails != 0;
}
