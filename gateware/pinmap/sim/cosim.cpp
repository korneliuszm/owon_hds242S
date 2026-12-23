// The MCU's mapping code against the gateware on a made-up board: the lines go to balls in a random order, other balls
// carry clocks and noise. Counts every moment two parties drive one line. Usage: cosim SCENARIO SEED OSC_MHZ RESTS
// [RESULT]; RESTS: each ball's weak pull, U up, D down, F floating (played as up), from balls.py rests().
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>
#include "Vpinmap_core.h"
#include "verilated.h"
#include "../../../src/pinmap.h"

static const int N = 181;
static Vpinmap_core *dut;
static std::mt19937 rng;
static uint64_t now_ps, next_edge, half_ps, next_noise;
static int ball_of[PM_LINES], line_of[N], copy_of = -1, copy_ball = -1;
static uint32_t mcu = 0x07FFFFFF;
static bool data_out, level[N];
static int clock_ball = 60, errors, drives;
static uint64_t ticks;
static int reloads, reload_from;
static uint32_t burst_reg = 6;
static std::string what;
static std::string rest;
static bool up(int b) { return rest[b] != 'D'; }

static bool bit(const VlWide<6> &w, int i) { return w[i / 32] >> (i % 32) & 1; }
static void fail(const char *why) {
    if (errors++ < 5) printf("  %s at %.3f us\n", why, now_ps / 1e6);
}

static bool other_on() { return what == "other" && !(mcu >> 24 & 3); }  // gateware that answers at once

static void settle() {  // pads: the MCU, the FPGA or the weak pull
    for (int pass = 0; pass < 2; pass++) {
        for (int b = 0; b < N; b++) {
            int l = line_of[b];
            bool v = level[b];
            if (l >= 0) {
                v = up(l < 16 && ball_of[l] >= 0 ? ball_of[l] : b);    // the line rests where the MCU's ball is pulled
                for (int c : {b, l < 16 ? ball_of[l] : b}) {
                    if (c < 27 && dut->oe >> c & 1) v = dut->drv >> c & 1;
                }
                if (l < 16 && other_on()) v = 0x3C01 >> l & 1;
                if (l >= 16 || data_out) v = mcu >> l & 1;
            }
            if (v) dut->pin[b / 32] |= 1U << (b % 32);
            else dut->pin[b / 32] &= ~(1U << (b % 32));
        }
        dut->eval();
    }
    if (dut->oe) drives++;
    if (what == "other" && !(mcu >> 26 & 1)) fail("a write to other gateware");
    for (int b = 0; b < 27; b++) {
        if (!(dut->oe >> b & 1)) continue;
        if (line_of[b] < 0 || line_of[b] >= 16) fail("the FPGA drives a ball that is no data line");
        else if (data_out) fail("both drive a data line");
        if (mcu >> 24 & 3) fail("the FPGA drives without NE and NOE");
    }
}

static void pass(uint64_t ps) {
    uint64_t end = now_ps + ps;
    while (next_edge <= end) {
        now_ps = next_edge;
        next_edge += half_ps;
        dut->clk = !dut->clk;
        if (dut->clk) ticks++;
        dut->eval();
        if (dut->clk && dut->reload) {
            reloads++;
            reload_from = dut->reload_from;
        }
        bool moved = (now_ps / 50000 & 1) != level[clock_ball];  // 10 MHz
        level[clock_ball] = now_ps / 50000 & 1;
        if (now_ps >= next_noise) {
            next_noise = now_ps + 20000 + rng() % 3000000;
            for (int b = 61; b < 69; b++) level[b] = rng() & 1;
            moved = true;
        }
        if (what == "copy") {                                // codes of two lines in turn: neither repeats, so neither counts
            uint64_t t = now_ps / 1500000, f = t / 72;
            uint32_t id = f & 1 ? 8 : 3, code = 0xD40000 | id << 8 | (~id & 0xFF);
            bool v = t % 3 == 2 || (t % 3 == 1 && (code >> (23 - t / 3 % 24) & 1));
            moved |= v != level[171];
            level[171] = v;
        }
        if (moved) settle();
        else dut->eval();
    }
    now_ps = end;
}

extern "C" {
void hw_put(uint32_t lines) {  // two ports, the second some cycles later
    const uint32_t port_e = 0x00F81FF0;
    mcu = (mcu & ~port_e) | (lines & port_e);
    settle();
    pass(20000);
    mcu = lines;
    settle();
    pass(what == "slow" ? 600000 : 150000);                // slow: 90 cycles to switch the lines
}
void hw_data_out(int on) {
    data_out = on;
    settle();
    pass(400000);
}
uint16_t hw_get(void) {
    uint16_t v = 0;
    for (int l = 0; l < 16; l++) {
        bool on = bit(dut->pin, ball_of[l]);
        if (what == "dead" && l == 5) on = true;             // a line that never reaches the MCU
        v |= on << l;
    }
    return v;
}
uint32_t hw_now(void) {
    pass(50000);
    return (uint32_t)(now_ps * 3 / 25000);                   // 120 MHz
}
void hw_feed(void) {}
void hw_quiet(int) {}
void hw_burst(int write, uint32_t n) {                       // docs/gateware-registers.md "Bus timing"
    for (uint32_t i = 0; i < n; i++) {
        uint32_t lines = 0xFFFF | burst_reg << 16 | 1U << 26;
        if (write) {
            data_out = true;
            mcu = 0x1234 | burst_reg << 16 | 6U << 24;              // the data comes with NWE
            settle();
            pass(41700);
            mcu = 0x5AA5 | burst_reg << 16 | 2U << 24;
            settle();
            pass(75000);
            mcu |= 1U << 26;
            settle();
            pass(7300);
        } else {
            data_out = false;
            mcu = lines;
            settle();
            pass(141700);
        }
        mcu |= 7U << 24;
        settle();
        pass(write ? 8300 : 16700);
        data_out = false;
        settle();
        pass(write ? 8400 : 0);
    }
}
}

static void check(bool ok, const char *why) {
    if (!ok) fail(why);
}

static bool near(double got, double want, double part) { return got > want * (1 - part) && got < want * (1 + part); }

static void codes_differ() {  // no code may be read out of another one's bits, or out of two neighbours'
    for (uint32_t id = 0; id < 32; id++) {
        uint64_t f = 0xD40000 | id << 8 | (~id & 0xFF), twice = f << 24 | f;
        for (int s = 1; s < 24; s++) {
            uint32_t g = twice >> s & 0xFFFFFF;
            check(!(g >> 16 == 0xD4 && (g >> 8 & 0xFF) == (~g & 0xFF) && !(g >> 13 & 7)), "a shifted code is valid too");
        }
    }
}

int main(int argc, char **argv) {
    if (argc < 5 || strlen(argv[4]) != N) return 2;
    what = argv[1];
    rest = argv[4];
    rng.seed(atoi(argv[2]));
    double osc = atof(argv[3]);
    half_ps = (uint64_t)(2e6 / osc + 0.5);                   // the core runs at a quarter of the oscillator
    next_edge = rng() % half_ps;
    dut = new Vpinmap_core;
    dut->ready = 1;
    std::vector<int> order(27);
    for (int i = 0; i < 27; i++) order[i] = i;
    std::shuffle(order.begin(), order.end(), rng);
    for (int b = 0; b < N; b++) {
        line_of[b] = -1;
        level[b] = up(b);
    }
    for (int l = 0; l < PM_LINES; l++) ball_of[l] = order[l];
    int moved_to = 150;                     // a data line on a ball we can't drive, pulled up as a bus ball
    while (!up(moved_to)) moved_to++;
    if (what == "moved") ball_of[9] = moved_to;
    if (what == "missing") ball_of[19] = -1;                 // an address line that reaches no ball
    for (int l = 0; l < PM_LINES; l++) {
        if (ball_of[l] >= 0) line_of[ball_of[l]] = l;
    }
    if (what == "copy") line_of[copy_ball = 170] = copy_of = 7;  // a second ball on one line
    settle();
    codes_differ();
    pass(5000000);

    static pm_result_t r;
    if (what == "stock") {                                   // Owon's or our firmware running on this gateware
        for (int i = 0; i < 40; i++) {
            hw_burst(i & 1, 400);
            pass(rng() % 300000000);
        }
        check(drives == 0, "driven without a map");
    } else if (what == "alone") {                            // mapped, then forgotten, with the firmware still at work
        const double full = (1 << 25) * 4e12 / (osc * 1e6);
        pm_run(&r, 10000, 6);
        for (uint64_t end = now_ps + (uint64_t)(full * 0.7); now_ps < end; pass(5000000000ULL)) hw_burst(0, 10);
        check(r.state == PM_DONE && reloads == 0, "gone too early");
        pass((uint64_t)(full * 0.5));       // it counts from the last code, before the survey
        check(reloads == 1 && reload_from == 0x0D, "still there, or not back to the golden image");
        reloads = 0;
    } else if (what == "reload") {
        pm_run(&r, 10000, 6);
        burst_reg = 0x11;                                    // the key's register, but not the key
        hw_burst(1, 3);
        burst_reg = 6;
        check(r.state == PM_DONE && reloads == 0, "a reload without the key");
        check(pm_reload(0x00, 10000, 6) == PM_DONE, "no reload");
        pass(1000000);
        check(reloads == 1 && reload_from == 0, "not one reload from the primary image");
        check(pm_reload(0x0D, 10000, 6) == PM_DONE, "no second reload");
        pass(1000000);
        check(reloads == 2 && reload_from == 0x0D, "not one reload from the golden image");
        reloads = 0;
    } else if (what == "other") {
        check(pm_reload(0, 10000, 3) == PM_OTHER_GATEWARE, "a reload of other gateware");
        pm_run(&r, 10000, 3);
        check(r.state == PM_OTHER_GATEWARE, "other gateware not noticed");
        check(drives == 0, "driven without a map");
    } else if (what == "missing") {
        pm_run(&r, 10000, 3);
        check(r.state == PM_NO_ANSWER, "an answer from half a map");
        check(drives == 0, "driven without the whole map");
    } else {
        pm_run(&r, 10000, 6);
        if (what == "again") {                               // the MCU starts over, first at once, then after silence
            pm_run(&r, 10000, 6);
            check(r.state == PM_DONE, "no second answer");
            pass(40000000000ULL);
            int before = drives;
            hw_burst(0, 100);
            check(drives == before, "still armed after a long silence");
            std::swap(line_of[ball_of[0]], line_of[ball_of[1]]);
            std::swap(ball_of[0], ball_of[1]);
            pm_run(&r, 10000, 6);
        }
        uint32_t dead = what == "moved" ? 1U << 9 : what == "dead" ? 1U << 5 : 0;
        check(r.state == PM_DONE, "no answer");
        check(r.dead == dead, "wrong dead bits");
        check(r.version == (2U | dead) && r.balls == ((uint32_t)N | dead), "version or ball count");
        check(r.echo_errors == 0 && r.scratch_errors == 0, "echo or scratch errors");
        check(r.twice == (copy_of >= 0 ? 1U << copy_of : dead | dead << 16), "second balls");
        for (int l = 0; l < PM_LINES; l++) {
            uint32_t b = ball_of[l], m = r.map[l];
            if (copy_of == l && (m & 0xFF) == (uint32_t)copy_ball) b = copy_ball;
            check(((m ^ (b << 8 | b)) & ~dead & 0xFFFF) == 0, "a line on the wrong ball");
        }
        if (!dead) {
            for (int b = 0; b < N; b++) {
                pm_count_t &c = r.survey[b];
                double hz = (double)c.clocks * PM_HZ / c.cycles;
                check(near(hz, osc * 1e6 / 4, 0.01), "the FPGA's clock measured wrong");
                if (b == clock_ball) check(near(c.falls * hz / c.clocks, 10e6, 0.01), "10 MHz measured wrong");
                bool quiet = line_of[b] < 0 && (b < 60 || b >= 69) && !(what == "copy" && b == 171);
                if (quiet) check(c.falls == 0 && c.highs == (up(b) ? c.clocks : 0), "a quiet ball moves");
            }
            check(r.burst_read == 0x5AA5, "writes at full speed got lost");
            const double want[4] = {141.7, 141.7, 124.0, 75.0};
            for (int i = 0; i < 4; i++) {
                pm_count_t &c = r.burst[i];
                double low = (c.clocks - c.highs) * (c.cycles * 1e9 / PM_HZ / c.clocks) / r.burst_n;
                check(near(low, want[i], 0.02), "a bus time measured wrong");
            }
        }
    }
    check(reloads == 0, "a reload nobody asked for");
    if (argc > 5) {
        FILE *f = fopen(argv[5], "wb");
        fwrite(&r, sizeof r, 1, f);
        fclose(f);
    }
    printf("%s %s seed %s, oscillator %s MHz: %d errors, %.0f ms, %u rounds\n", errors ? "FAIL" : "PASS", argv[1], argv[2],
           argv[3], errors, now_ps / 1e9, r.rounds);
    return errors != 0;
}
