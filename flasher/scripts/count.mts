// From Fyfar's OpenOSC Panel v0.31.0 (05c0214), scripts/fake-device.mts: MIT, see flasher/LICENSE.
// Each check file counts its own asserts and prints them at the end.
let checks = 0;
export const check = (n = 1) => void (checks += n);
export const passed = (name: string) => console.log(`${name}: ${checks} checks passed`);
