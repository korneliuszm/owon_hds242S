// SWD (Arm ADIv5) over CMSIS-DAP: line reset, DP power-up, AHB-AP memory access, the Cortex-M debug registers
// (ARMv7-M). A Batch is one DAP_Transfer; Swd runs them and keeps the AP's CSW and the DAP's match mask.
import { CMD, Dap, le32 } from './dap';

export class SwdError extends Error {}

// DAP_Transfer request bits and the DP/AP registers (bits 3:2 of the request are A[3:2])
const APnDP = 0x01, RnW = 0x02, MATCH_VALUE = 0x10, MATCH_MASK = 0x20;
const DP_DPIDR = 0x0, DP_CTRL_STAT = 0x4, DP_SELECT = 0x8;
const AP_CSW = 0x00, AP_TAR = 0x04, AP_DRW = 0x0c;
const SELECT_IDR_BANK = 0xf0; // AP bank 0xF: IDR at 0xFC
const POWER_REQ = 0x50000000, POWER_ACK = 0xa0000000; // CSYSPWRUPREQ|CDBGPWRUPREQ and their ACKs
const ABORT_CLEAR = 0x1e; // STKCMPCLR | STKERRCLR | WDERRCLR | ORUNERRCLR
const CSW_BASE = 0x23000000, CSW_HALF = 1, CSW_WORD = 2, CSW_INC = 0x10; // HPROT data/privileged, master debug
const ACK = ['', 'OK', 'WAIT', '', 'FAULT', '', '', 'NO_ACK'];
const MATCH_RETRY = 200; // value-match reads per BUSY poll (one read is ~25 µs at 2 MHz, a halfword ~40 µs)
const WAIT_RETRY = 100;

// Cortex-M debug (ARMv7-M C1.6)
const DHCSR = 0xe000edf0, DCRSR = 0xe000edf4, DCRDR = 0xe000edf8, DEMCR = 0xe000edfc, AIRCR = 0xe000ed0c;
const DBGKEY = 0xa05f0000, C_DEBUGEN = 1, C_HALT = 2, S_REGRDY = 1 << 16, S_HALT = 1 << 17;
const REGWNR = 1 << 16, VC_CORERESET = 1, VECTKEY = 0x05fa0000, VECTRESET = 1;
export const REG_PC = 15;
const REG_XPSR = 16, XPSR_T = 0x01000000, XPSR_IT = 0x0600fc00;
export const REG_SPECIAL = 0x14; // special: CONTROL, FAULTMASK, BASEPRI, PRIMASK (bits 7:0)
const HALT_MS = 500;

type State = { csw: number; mask: number };

export class Batch {
  readonly req: number[] = [];
  count = 0;
  reads = 0;
  csw: number;
  mask: number;
  private tar = -1; // TAR as this batch left it (CSW without auto-increment)

  constructor(s: State) {
    this.csw = s.csw;
    this.mask = s.mask;
  }

  private op(r: number, v?: number) {
    this.req.push(r);
    if (v !== undefined) this.req.push(...le32(v));
    this.count++;
  }

  dpWrite(a: number, v: number) { this.op(a & 0xc, v); }
  dpRead(a: number) { this.op(RnW | (a & 0xc)); this.reads++; }
  apWrite(a: number, v: number) { this.op(APnDP | (a & 0xc), v); }
  apRead(a: number) { this.op(APnDP | RnW | (a & 0xc)); this.reads++; }

  setCsw(v: number) {
    if (v !== this.csw) {
      this.apWrite(AP_CSW, v);
      this.csw = v;
    }
  }

  private at(addr: number, size: number) {
    this.setCsw(CSW_BASE | size);
    if (addr !== this.tar) {
      this.apWrite(AP_TAR, addr);
      this.tar = addr;
    }
  }

  // A halfword lands on the byte lanes of its address (ADIv5 MEM-AP)
  write16(addr: number, v: number) { this.at(addr, CSW_HALF); this.apWrite(AP_DRW, (v & 0xffff) << ((addr & 2) * 8)); }
  write32(addr: number, v: number) { this.at(addr, CSW_WORD); this.apWrite(AP_DRW, v >>> 0); }
  read32(addr: number) { this.at(addr, CSW_WORD); this.apRead(AP_DRW); }

  // Reads ADDR until (value & MASK) == VALUE, up to the DAP's match retry; no data in the reply
  until32(addr: number, mask: number, value: number) {
    this.at(addr, CSW_WORD);
    if (mask !== this.mask) {
      this.op(MATCH_MASK, mask);
      this.mask = mask;
    }
    this.op(APnDP | RnW | MATCH_VALUE | AP_DRW, value);
  }

  size() { return 3 + this.req.length; }
  replySize() { return 3 + 4 * this.reads; }
  packet() {
    if (this.count > 255) throw new SwdError('a DAP_Transfer takes at most 255 transfers');
    return Uint8Array.of(CMD.TRANSFER, 0, this.count, ...this.req);
  }
}

const u32 = (r: Uint8Array, o: number) => (r[o] | (r[o + 1] << 8) | (r[o + 2] << 16) | (r[o + 3] << 24)) >>> 0;

export class Swd {
  readonly dap: Dap;
  private state: State = { csw: -1, mask: -1 };
  dpidr = 0;
  apidr = 0;

  constructor(dap: Dap) {
    this.dap = dap;
  }

  // A batch that starts where AFTER (or the last batch run) left the AP
  batch(after?: Batch) { return new Batch(after ? { csw: after.csw, mask: after.mask } : this.state); }

  private parse(b: Batch, r: Uint8Array): number[] {
    const status = r[2];
    if (r[1] !== b.count || status !== 1) {
      this.state = { csw: -1, mask: -1 };
      const ack = status & 7, garbled = !ACK[ack] || ack === 7; // no reply, or bits no target sends
      const what = [garbled ? `no valid reply from the scope (ack ${ack}): check the wiring, GND and that the scope is on` : ACK[ack], status & 0x08 ? 'SWD parity error' : '', status & 0x10 ? 'value mismatch (timeout)' : '']
        .filter(Boolean).join(', ');
      throw new SwdError(`SWD transfer ${r[1] + 1} of ${b.count}: ${what}`);
    }
    this.state = { csw: b.csw, mask: b.mask };
    return Array.from({ length: b.reads }, (_, i) => u32(r, 3 + 4 * i));
  }

  async run(b: Batch): Promise<number[]> {
    if (b.size() > this.dap.packetSize || b.replySize() > this.dap.packetSize) throw new SwdError('batch larger than a probe packet');
    return this.parse(b, await this.dap.command(b.packet()));
  }

  // Runs BATCHES in order with packets in flight; EACH sees one batch's read words and may throw to stop
  async runAll(batches: Batch[], each?: (words: number[], i: number) => void) {
    if (batches.some((b) => b.size() > this.dap.packetSize || b.replySize() > this.dap.packetSize)) throw new SwdError('batch larger than a probe packet');
    await this.dap.pipeline(batches.map((b) => b.packet()), (r, i) => each?.(this.parse(batches[i], r), i));
  }

  // Connects SWD at HZ: line reset, JTAG-to-SWD, line reset, idle; DPIDR; debug and system power-up; AP 0
  async connect(hz: number) {
    await this.dap.connect();
    await this.dap.clock(hz);
    await this.dap.configureTransfer(0, WAIT_RETRY, MATCH_RETRY);
    await this.dap.swdConfigure(0); // 1-cycle turnaround, no data phase on WAIT/FAULT
    const ones = [0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff];
    await this.dap.sequence(56, ones);
    await this.dap.sequence(16, [0x9e, 0xe7]); // 0xE79E, LSB first
    await this.dap.sequence(56, ones);
    await this.dap.sequence(8, [0x00]);
    const id = this.batch();
    id.dpRead(DP_DPIDR);
    [this.dpidr] = await this.run(id);
    await this.dap.writeAbort(ABORT_CLEAR);
    const up = this.batch();
    up.dpWrite(DP_SELECT, 0);
    up.dpWrite(DP_CTRL_STAT, POWER_REQ);
    await this.run(up);
    for (const end = Date.now() + HALT_MS; ;) {
      const b = this.batch();
      b.dpRead(DP_CTRL_STAT);
      if (((await this.run(b))[0] & POWER_ACK) >>> 0 === POWER_ACK) break;
      if (Date.now() > end) throw new SwdError('the debug port did not power up');
    }
    const idr = this.batch();
    idr.dpWrite(DP_SELECT, SELECT_IDR_BANK);
    idr.apRead(0xfc);
    idr.dpWrite(DP_SELECT, 0);
    [this.apidr] = await this.run(idr);
  }

  // Clears sticky errors after a failed transfer
  async recover() {
    this.state = { csw: -1, mask: -1 };
    await this.dap.writeAbort(ABORT_CLEAR);
  }

  async read32(addr: number) {
    const b = this.batch();
    b.read32(addr);
    return (await this.run(b))[0];
  }

  async write32(addr: number, v: number) {
    const b = this.batch();
    b.write32(addr, v);
    await this.run(b);
  }

  async setMatchMask(mask: number) {
    if (this.state.mask === mask) return;
    const b = this.batch();
    b.req.push(MATCH_MASK, ...le32(mask));
    b.count++;
    b.mask = mask;
    await this.run(b);
  }

  // LEN bytes from ADDR (both word aligned) by DAP_TransferBlock, never across a 1 KB TAR wrap
  async readBlock(addr: number, len: number, progress?: (done: number) => void): Promise<Uint8Array> {
    if (addr % 4 || len % 4) throw new SwdError('readBlock: word-aligned only');
    const out = new Uint8Array(len);
    const most = Math.floor((this.dap.packetSize - 4) / 4);
    const packets: Uint8Array[] = [], tars: Batch[] = [], spans: [number, number][] = [];
    let prev: Batch | undefined;
    for (let off = 0; off < len;) {
      const a = addr + off, n = Math.min(most, (len - off) / 4, (0x400 - (a & 0x3ff)) / 4);
      const t = this.batch(prev);
      t.setCsw(CSW_BASE | CSW_WORD | CSW_INC);
      t.apWrite(AP_TAR, a);
      tars.push(t);
      packets.push(t.packet(), Uint8Array.of(CMD.TRANSFER_BLOCK, 0, n & 0xff, n >> 8, APnDP | RnW | AP_DRW));
      spans.push([off, n]);
      prev = t;
      off += 4 * n;
    }
    await this.dap.pipeline(packets, (r, i) => {
      const k = i >> 1;
      if (!(i & 1)) return void this.parse(tars[k], r);
      const [off, n] = spans[k];
      if ((r[1] | (r[2] << 8)) !== n || r[3] !== 1) {
        this.state = { csw: -1, mask: -1 };
        throw new SwdError(`block read at 0x${(addr + off).toString(16)}: ${ACK[r[3] & 7] || `status 0x${r[3].toString(16)}`}`);
      }
      out.set(r.subarray(4, 4 + 4 * n), off);
      progress?.(off + 4 * n);
    });
    return out;
  }

  // --- Cortex-M core

  private async untilDhcsr(bit: number, what: string, ms = HALT_MS) {
    for (const end = Date.now() + ms; ;) {
      const v = await this.read32(DHCSR);
      if (v & bit) return v;
      if (Date.now() > end) throw new SwdError(`${what}: timeout (DHCSR 0x${v.toString(16)})`);
    }
  }

  async halted() { return ((await this.read32(DHCSR)) & S_HALT) !== 0; }

  async resume() {
    await this.write32(DHCSR, DBGKEY | C_DEBUGEN);
    if (await this.halted()) throw new SwdError('the core did not start again: power-cycle the scope');
  }

  async halt() {
    await this.write32(DHCSR, DBGKEY | C_HALT | C_DEBUGEN);
    await this.untilDhcsr(S_HALT, 'halt');
  }

  async readCoreReg(sel: number) {
    await this.write32(DCRSR, sel);
    await this.untilDhcsr(S_REGRDY, 'core register read');
    return this.read32(DCRDR);
  }

  async writeCoreReg(sel: number, v: number) {
    await this.write32(DCRDR, v);
    await this.write32(DCRSR, sel | REGWNR);
    await this.untilDhcsr(S_REGRDY, 'core register write');
  }

  // Runs code in RAM at PC with r0-r3, interrupts masked, until its BKPT; the core must be halted
  async call(pc: number, args: number[], ms: number) {
    for (const [i, v] of args.entries()) await this.writeCoreReg(i, v);
    await this.writeCoreReg(REG_PC, pc);
    // The halted code's IT state would skip our first instructions
    await this.writeCoreReg(REG_XPSR, (((await this.readCoreReg(REG_XPSR)) & ~XPSR_IT) | XPSR_T) >>> 0);
    await this.writeCoreReg(REG_SPECIAL, ((await this.readCoreReg(REG_SPECIAL)) | 1) >>> 0);
    await this.write32(DHCSR, DBGKEY | C_DEBUGEN);
    await this.untilDhcsr(S_HALT, 'code in RAM', ms);
  }

  // Core-only reset into a halt at the reset vector (VC_CORERESET, then VECTRESET); returns the PC there.
  // Never SYSRESETREQ: a system reset releases the power hold (PA1).
  async resetHalt(): Promise<number> {
    await this.write32(DEMCR, (await this.read32(DEMCR)) | VC_CORERESET);
    await this.write32(AIRCR, VECTKEY | VECTRESET);
    await this.untilDhcsr(S_HALT, 'reset halt');
    return this.readCoreReg(REG_PC);
  }

  // Core-only reset with the catch cleared, then the halt released: the core starts at its reset vector
  async resetRun(): Promise<boolean> {
    await this.write32(DEMCR, ((await this.read32(DEMCR)) & ~VC_CORERESET) >>> 0);
    await this.write32(AIRCR, VECTKEY | VECTRESET);
    await this.write32(DHCSR, DBGKEY | C_DEBUGEN);
    return !((await this.read32(DHCSR)) & S_HALT);
  }
}
