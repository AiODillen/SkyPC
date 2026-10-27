// Synthetic cooperative tasks on the real runtime. The ROM is supplied locally, never embedded in this test.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>

#include "ntr/nitro.h"
#include "ntr/runtime.hpp"

#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "%d: CHECK failed: %s\n", __LINE__, #cond); std::abort(); \
} } while (0)

namespace {
uint32_t caller_sp, task_sp[2];
unsigned starts[2] = {}, resumes[2] = {};
bool completed = false;
constexpr uint32_t entries[] = {0x02000040, 0x02000044};

void fill(NtrCpu* c, uint32_t seed) {
    for (unsigned i = 0; i < 13; ++i) c->r[i] = seed + i;
    c->r[14] = seed + 14;
}

void check_regs(NtrCpu* c, uint32_t seed, uint32_t sp) {
    for (unsigned i = 0; i < 13; ++i) CHECK(c->r[i] == seed + i);
    CHECK(c->r[14] == seed + 14);
    CHECK(c->r[13] == sp);
}

void task(NtrCpu* c, unsigned id) {
    ++starts[id];
    // This local must survive each switch, including while another task uses its own C stack.
    volatile unsigned local = 0;
    for (;;) {
        const uint32_t seed = 0x20000000 + id * 0x10000 + local * 32;
        const uint32_t sp = c->r[13];
        fill(c, seed);
        ntr::nitro::save_stack_context(c);
        task_sp[id] = c->r[13];
        c->r[13] = caller_sp;
        ntr::nitro::restore_stack_context(c);
        check_regs(c, seed, sp);
        CHECK(local == resumes[id]);
        local = local + 1;
        ++resumes[id];
    }
}
void task0(NtrCpu* c) { task(c, 0); }
void task1(NtrCpu* c) { task(c, 1); }

void main_task(NtrCpu* c) {
    c->cpsr_ctrl |= 0x80;  // No guest IRQ handlers are installed by this synthetic program.
    c->r[13] = 0x02200000;
    for (unsigned generation = 0; generation < 3; ++generation) {
        for (unsigned turn = 0; turn < 40; ++turn) {
            const unsigned id = turn % 2;
            const uint32_t seed = 0x10000000 + generation * 0x10000 + turn * 32;
            fill(c, seed);
            ntr::nitro::save_stack_context(c);
            caller_sp = c->r[13];
            if (turn < 2) {
                c->r[13] = 0x02210000 + id * 0x10000;
                ntr::nitro::start_stack_context(c, entries[id]);
            } else {
                c->r[13] = task_sp[id];
                ntr::nitro::restore_stack_context(c);
            }
            check_regs(c, seed, 0x02200000);
        }
        for (unsigned id = 0; id < 2; ++id) {
            CHECK(starts[id] == generation + 1);
            CHECK(resumes[id] == (generation == 1 && id == 1 ? 20u : 19u));
            if (generation == 1) {
                // An overlay reload erases its saved-SP descriptor before scheduler reinitialisation.
                task_sp[id] = 0;
                const uint32_t top = 0x02210000 + id * 0x10000;
                ntr::nitro::discard_stack_contexts(c, top - 0x1000, top);
                if (id == 0) {
                    // Discarding one allocation must leave a task on another allocation resumable.
                    fill(c, 0x40000000);
                    ntr::nitro::save_stack_context(c);
                    caller_sp = c->r[13];
                    c->r[13] = task_sp[1];
                    ntr::nitro::restore_stack_context(c);
                    check_regs(c, 0x40000000, 0x02200000);
                }
            } else ntr::nitro::discard_stack_context(c, task_sp[id]);
            resumes[id] = 0;
        }
    }
    // The no-runnable-task path restores its own frame without switching fibers.
    fill(c, 0x30000000);
    ntr::nitro::save_stack_context(c);
    ntr::nitro::restore_stack_context(c);
    check_regs(c, 0x30000000, 0x02200000);
    completed = true;
    for (;;) { c->cycles = c->next_event + 1; ntr_poll(c); }
}

struct Host : ntr::Host {
    bool on_frame(const ntr::Frame&) override { CHECK(completed); return false; }
};
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(f)), {});
    CHECK(rom.size() >= 0x200);
    uint32_t entry = 0;
    for (unsigned i = 0; i < 4; ++i) entry |= uint32_t(rom[0x24 + i]) << (8 * i);
    const NtrFuncEntry functions[] = {{entry, 0, main_task}, {entries[0], 0, task0}, {entries[1], 0, task1}};
    const ntr::GameCode code{functions, 3};
    Host host;
    auto runtime = ntr::Runtime::create(std::move(rom), code, host);
    CHECK(runtime->run() == 0 && completed);
    std::puts("stack contexts: 121 task visits, 3 generations, range isolation and host locals preserved");
}
