#include <Hypervisor/Hypervisor.h>
#include <libkern/OSCacheControl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

extern const char guest_start[], guest_end[], guest_vectors[], guest_user[];
extern const char guest_after_first[], guest_after_second[], guest_loop[], guest_hvc[];
static hv_vcpu_t cpu;
static atomic_bool stop;
static atomic_uint requests;
static const uint64_t base = 0x40000000;

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
#define HV(c) do { hv_return_t hv_result = (c); if (hv_result != HV_SUCCESS) { fprintf(stderr, "FAIL %s: %#x\n", #c, hv_result); exit(1); } } while (0)

static uint64_t addr(const char *symbol) {
    return base + (uintptr_t)symbol - (uintptr_t)guest_start;
}
static uint64_t reg(hv_reg_t r) {
    uint64_t v;
    HV(hv_vcpu_get_reg(cpu, r, &v));
    return v;
}
static uint64_t sys(hv_sys_reg_t r) {
    uint64_t v;
    HV(hv_vcpu_get_sys_reg(cpu, r, &v));
    return v;
}
static uint64_t sentinel(unsigned i) {
    return UINT64_C(0x1234567800000000) + i * 0x10203;
}
static double seconds(void) {
    struct timespec t;
    REQUIRE(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
    return t.tv_sec + t.tv_nsec / 1e9;
}
static void *preempt(void *unused) {
    (void)unused;
    while (!atomic_load(&stop)) {
        struct timespec delay = {.tv_nsec = 20000000};
        nanosleep(&delay, NULL);
        if (atomic_load(&stop)) break;
        HV(hv_vcpus_exit(&cpu, 1));
        atomic_fetch_add(&requests, 1);
    }
    return NULL;
}
static void preserved(int looping) {
    for (unsigned i = 1; i <= 30; i++) {
        if (looping && i == 20) continue;
        REQUIRE(reg((hv_reg_t)(HV_REG_X0 + i)) == sentinel(i));
    }
    REQUIRE(sys(HV_SYS_REG_SP_EL0) == base + 0xf000);
}

int main(void) {
    // A process-wide fail-safe: broken exit delivery must not leave a spinning VM.
    alarm(10);
    setvbuf(stdout, NULL, _IOLBF, 0);
    const size_t size = 65536;
    size_t code_size = (uintptr_t)guest_end - (uintptr_t)guest_start;
    REQUIRE(code_size < size);
    void *memory = mmap(NULL, size, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANON, -1, 0);
    REQUIRE(memory != MAP_FAILED);
    memcpy(memory, guest_start, code_size);
    sys_icache_invalidate(memory, code_size);
    HV(hv_vm_create(NULL));
    HV(hv_vm_map(memory, base, size, HV_MEMORY_READ | HV_MEMORY_WRITE | HV_MEMORY_EXEC));
    hv_vcpu_exit_t *exit_info;
    HV(hv_vcpu_create(&cpu, &exit_info, NULL));
    HV(hv_vcpu_set_vtimer_mask(cpu, true));
    // MMU off in this first mechanism probe. Stage-2 still bounds guest memory.
    HV(hv_vcpu_set_sys_reg(cpu, HV_SYS_REG_SCTLR_EL1, 0x30d00800));
    HV(hv_vcpu_set_sys_reg(cpu, HV_SYS_REG_VBAR_EL1, addr(guest_vectors)));
    HV(hv_vcpu_set_sys_reg(cpu, HV_SYS_REG_ELR_EL1, addr(guest_user)));
    HV(hv_vcpu_set_sys_reg(cpu, HV_SYS_REG_SPSR_EL1, 0)); // EL0t
    HV(hv_vcpu_set_sys_reg(cpu, HV_SYS_REG_SP_EL0, base + 0xf000));
    HV(hv_vcpu_set_sys_reg(cpu, HV_SYS_REG_SP_EL1, base + 0xe000));
    HV(hv_vcpu_set_reg(cpu, HV_REG_PC, base));
    HV(hv_vcpu_set_reg(cpu, HV_REG_CPSR, 0x3c5)); // EL1h, interrupts masked
    for (unsigned i = 0; i <= 30; i++)
        HV(hv_vcpu_set_reg(cpu, (hv_reg_t)(HV_REG_X0 + i), sentinel(i)));

    pthread_t timer;
    REQUIRE(pthread_create(&timer, NULL, preempt, NULL) == 0);
    unsigned calls = 0, slices = 0;
    uint64_t previous = sentinel(20);
    while (calls < 2 || slices < 5) {
        double before = seconds();
        HV(hv_vcpu_run(cpu));
        double elapsed = seconds() - before;
        uint64_t pc = reg(HV_REG_PC);
        if (exit_info->reason == HV_EXIT_REASON_CANCELED) {
            // A request can race with guest entry; count only demonstrated progress.
            if (calls != 2 || (pc != addr(guest_loop) && pc != addr(guest_loop) + 4))
                continue;
            uint64_t counter = reg(HV_REG_X20);
            if (counter == previous) continue;
            REQUIRE(counter > previous);
            REQUIRE((reg(HV_REG_CPSR) & 15) == 0);
            REQUIRE(reg(HV_REG_X0) == 0xcafe);
            preserved(1);
            printf("PASS preemption %u: EL0 pc=%#llx progress=%llu run=%.3f ms\n",
                   ++slices, (unsigned long long)pc,
                   (unsigned long long)(counter - previous), elapsed * 1000);
            previous = counter;
            continue;
        }
        printf("exit reason=%u syndrome=%#llx pc=%#llx\n", exit_info->reason,
               (unsigned long long)exit_info->exception.syndrome, (unsigned long long)pc);
        REQUIRE(exit_info->reason == HV_EXIT_REASON_EXCEPTION);
        REQUIRE((exit_info->exception.syndrome >> 26) == 0x16); // HVC64
        REQUIRE((exit_info->exception.syndrome & 0xffff) == 1);
        REQUIRE(calls < 2);
        REQUIRE((reg(HV_REG_CPSR) & 15) == 5); // Bridge is EL1h
        uint64_t esr = sys(HV_SYS_REG_ESR_EL1);
        REQUIRE((esr >> 26) == 0x15); // Original exception is SVC64
        REQUIRE((esr & 0xffff) == 0x42 + calls);
        REQUIRE((sys(HV_SYS_REG_SPSR_EL1) & 15) == 0); // Origin is EL0t
        REQUIRE(sys(HV_SYS_REG_ELR_EL1) == addr(calls ? guest_after_second : guest_after_first));
        REQUIRE(reg(HV_REG_X0) == (calls ? 0xbeef + 7 : sentinel(0)));
        preserved(0);
        // HVC exit PC semantics are checked explicitly, not confused with ELR_EL1.
        REQUIRE(pc == addr(guest_hvc) || pc == addr(guest_hvc) + 4);
        HV(hv_vcpu_set_reg(cpu, HV_REG_PC, addr(guest_hvc) + 4));
        HV(hv_vcpu_set_reg(cpu, HV_REG_X0, calls ? 0xcafe : 0xbeef));
        printf("PASS syscall %u: EL0 SVC -> EL1 HVC -> host; x1-x30 and SP preserved\n", ++calls);
    }
    atomic_store(&stop, true);
    REQUIRE(pthread_join(timer, NULL) == 0);
    HV(hv_vcpu_destroy(cpu));
    HV(hv_vm_unmap(base, size));
    HV(hv_vm_destroy());
    REQUIRE(munmap(memory, size) == 0);
    alarm(0);
    printf("PASS all: 2 syscall round trips, 5 progressing EL0 slices, %u exit requests\n", atomic_load(&requests));
    return 0;
}
