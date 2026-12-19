// CMSIS-DAP v2 commands over an injected packet transport (Arm CMSIS-DAP "Commands"): WebUSB bulk endpoints in the
// browser, a fake probe in scripts/check-swd.mts. Never DAP_ResetTarget or DAP_SWJ_Pins: nRESET powers the scope off.

export type Transport = {
  write(packet: Uint8Array): Promise<void>;
  read(max: number): Promise<Uint8Array>; // one response packet of at most max bytes
  close(): Promise<void>;
};

export class DapError extends Error {}

export const CMD = {
  INFO: 0x00, CONNECT: 0x02, DISCONNECT: 0x03, TRANSFER_CONFIGURE: 0x04, TRANSFER: 0x05, TRANSFER_BLOCK: 0x06,
  WRITE_ABORT: 0x08, SWJ_CLOCK: 0x11, SWJ_SEQUENCE: 0x12, SWD_CONFIGURE: 0x13,
} as const;
const ALLOWED = new Set<number>(Object.values(CMD));
const INFO = { PRODUCT: 0x02, FIRMWARE: 0x04, CAPABILITIES: 0xf0, PACKET_COUNT: 0xfe, PACKET_SIZE: 0xff };
const PORT_SWD = 1;
const DAP_OK = 0;
const REPLY_MS = 3000;
const MAX_IN_FLIGHT = 4; // packets sent ahead of their replies, at most the probe's own count

export const le32 = (v: number) => [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];

export class Dap {
  readonly t: Transport;
  packetSize = 64;
  packetCount = 1;
  product = '';
  private dead = ''; // set when a reply was late or out of step: later bytes could be misread

  constructor(t: Transport) {
    this.t = t;
  }

  private async send(p: Uint8Array) {
    if (this.dead) throw new DapError(this.dead);
    if (!ALLOWED.has(p[0])) throw new DapError(`DAP command 0x${p[0].toString(16)} is never sent`);
    await this.t.write(p);
  }

  private async reply(id: number): Promise<Uint8Array> {
    let timer: ReturnType<typeof setTimeout> | undefined;
    const late = new Promise<never>((_, no) => { timer = setTimeout(() => no(new DapError('the probe does not answer')), REPLY_MS); });
    try {
      const r = await Promise.race([this.t.read(this.packetSize), late]);
      if (r[0] !== id) throw new DapError(`the probe answered command 0x${r[0]?.toString(16)} for 0x${id.toString(16)}`);
      return r;
    } catch (e) {
      this.dead = `probe link lost (${(e as Error).message}): unplug the probe and connect again`;
      throw e;
    } finally {
      clearTimeout(timer);
    }
  }

  async command(p: Uint8Array): Promise<Uint8Array> {
    await this.send(p);
    return this.reply(p[0]);
  }

  // Sends PACKETS with up to the probe's packet count in flight; EACH checks a reply and throws to stop: the
  // packets already sent are drained before the error goes on.
  async pipeline(packets: Uint8Array[], each: (reply: Uint8Array, i: number) => void) {
    const window = Math.max(1, Math.min(this.packetCount, MAX_IN_FLIGHT));
    let sent = 0, got = 0;
    try {
      for (let i = 0; i < packets.length; i++) {
        while (sent < packets.length && sent < i + window) await this.send(packets[sent++]);
        const r = await this.reply(packets[i][0]);
        got++;
        each(r, i);
      }
    } catch (e) {
      for (; got < sent && !this.dead; got++) await this.reply(packets[got][0]).catch(() => {}); // drop what is owed
      throw e;
    }
  }

  async info(id: number): Promise<Uint8Array> {
    const r = await this.command(Uint8Array.of(CMD.INFO, id));
    return r.subarray(2, 2 + r[1]);
  }

  async init() {
    const size = await this.info(INFO.PACKET_SIZE);
    const count = await this.info(INFO.PACKET_COUNT);
    if (size.length === 2) this.packetSize = size[0] | (size[1] << 8);
    if (count.length === 1) this.packetCount = count[0];
    if (this.packetSize < 64) throw new DapError(`probe packet size ${this.packetSize}: expected 64 or more`);
    const caps = await this.info(INFO.CAPABILITIES);
    if (!(caps[0] & 1)) throw new DapError('the probe does not do SWD');
    const text = (b: Uint8Array) => new TextDecoder().decode(b).replace(/\0.*$/, '');
    const product = text(await this.info(INFO.PRODUCT)), fw = text(await this.info(INFO.FIRMWARE));
    this.product = `${product ? `${product}, ` : ''}CMSIS-DAP ${fw || '?'}`;
  }

  private async status(p: Uint8Array, what: string) {
    const r = await this.command(p);
    if (r[1] !== DAP_OK) throw new DapError(`${what} failed`);
  }

  async connect() {
    const r = await this.command(Uint8Array.of(CMD.CONNECT, PORT_SWD));
    if (r[1] !== PORT_SWD) throw new DapError('the probe did not switch to SWD');
  }

  disconnect = () => this.status(Uint8Array.of(CMD.DISCONNECT), 'DAP_Disconnect');
  clock = (hz: number) => this.status(Uint8Array.of(CMD.SWJ_CLOCK, ...le32(hz)), 'DAP_SWJ_Clock');
  swdConfigure = (cfg: number) => this.status(Uint8Array.of(CMD.SWD_CONFIGURE, cfg), 'DAP_SWD_Configure');
  writeAbort = (v: number) => this.status(Uint8Array.of(CMD.WRITE_ABORT, 0, ...le32(v)), 'DAP_WriteABORT');

  configureTransfer(idle: number, waitRetry: number, matchRetry: number) {
    return this.status(Uint8Array.of(CMD.TRANSFER_CONFIGURE, idle, waitRetry & 0xff, waitRetry >> 8, matchRetry & 0xff, matchRetry >> 8),
      'DAP_TransferConfigure');
  }

  // SWDIO bit sequence, LSB first; BITS 1-256
  sequence(bits: number, data: number[]) {
    return this.status(Uint8Array.of(CMD.SWJ_SEQUENCE, bits & 0xff, ...data), 'DAP_SWJ_Sequence');
  }
}
