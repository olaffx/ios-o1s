/*
 * o1s bring-up probe, adapted from ios-sweet's shim/shim.c (sweet/SM7150).
 *
 * One boot answers the questions that decide the o1s port:
 *   - CPU/exception level, MPIDR, 16K granule support, PARange
 *   - timer: CNTFRQ, CNTVOFF (virtual vs physical count)
 *   - PSCI/SMCCC version over the Exynos conduit (hvc)
 *   - SMP: PSCI CPU_ON for the secondaries, each reports its MPIDR
 *   - GICv3 Group 1 IRQ from the virtual timer (INTID 27) and SGI1
 *   - the state the bootloader leaves the UFS host in (read-only)
 * Any unexpected exception paints a blue panic screen.
 */
#include <stdint.h>
#include "console.h"
#include "mmu.h"
#include "loader.h"
#include "ufs.h"
#include "board.h"

#define PSCI_VERSION		0x84000000UL
#define PSCI_CPU_SUSPEND	0xc4000001UL
#define PSCI_CPU_OFF		0x84000002UL
#define PSCI_CPU_ON		0xc4000003UL
#define PSCI_MIGRATE_INFO_TYPE	0x84000006UL
#define PSCI_SYSTEM_RESET	0x84000009UL
#define PSCI_FEATURES		0x8400000aUL
#define PSCI_SYSTEM_SUSPEND	0xc400000eUL
#define PSCI_SYSTEM_RESET2	0xc4000012UL
#define SMCCC_VERSION		0x80000000UL

#define NR_CPUS			8

#define rsr(r) ({ uint64_t _v; __asm__ volatile("mrs %0, " r : "=r"(_v)); _v; })
#define wsr(r, v) __asm__ volatile("msr " r ", %0" : : "r"((uint64_t)(v)))
#define isb() __asm__ volatile("isb" ::: "memory")

static inline uint32_t rd32(uintptr_t a) { return *(volatile uint32_t *)a; }
static inline uint64_t rd64(uintptr_t a) { return *(volatile uint64_t *)a; }
static inline void wr32(uintptr_t a, uint32_t v) { *(volatile uint32_t *)a = v; }
static inline void wr8(uintptr_t a, uint8_t v) { *(volatile uint8_t *)a = v; }

extern char secondary_entry[];

static const char *stage;	/* set at runtime: no absolute pointers in data */
static volatile uint64_t sec_mpidr[NR_CPUS];
static volatile uint64_t sec_probe[4];	/* CPU1 redistributor write test */
static volatile uint32_t irq_count, irq_other, irq_last;
static volatile int irq_src;

/* ICC_SGI1R_EL1 value targeting the calling core only. */
static uint64_t sgi_self(unsigned id)
{
	uint64_t m = rsr("mpidr_el1");
	return ((m >> 16) & 0xff) << 32 |	/* Aff2 */
	       ((m >> 8) & 0xff) << 16 |	/* Aff1 */
	       (uint64_t)id << 24 |
	       (1U << (m & 0xf));		/* target list: Aff0 */
}

/* PSCI/SMCCC on the Exynos EL2 firmware: hvc, not Qualcomm's smc. */
static uint64_t psci(uint64_t fn, uint64_t a1, uint64_t a2, uint64_t a3)
{
	register uint64_t x0 __asm__("x0") = fn;
	register uint64_t x1 __asm__("x1") = a1;
	register uint64_t x2 __asm__("x2") = a2;
	register uint64_t x3 __asm__("x3") = a3;
#if PSCI_USE_HVC
	__asm__ volatile("hvc #0"
#else
	__asm__ volatile("smc #0"
#endif
			 : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
			 :
			 : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
			   "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	return x0;
}

static uint64_t now(void)
{
	isb();
	return rsr("cntpct_el0");
}

static void delay_ms(unsigned ms)
{
	uint64_t end = now() + rsr("cntfrq_el0") / 1000 * ms;
	while (now() < end)
		;
}

static void __attribute__((noreturn)) reset(unsigned after_s)
{
	con_skip();
	con_str("RESET", after_s > 20 ? "in 40s" : "in 20s");
	delay_ms(after_s * 1000);
	psci(PSCI_SYSTEM_RESET, 0, 0, 0);
	/*
	 * PSCI reset did not take. Re-arm the Samsung watchdog as a hardware
	 * guarantee so the phone can never be left stuck: prescaler 255,
	 * divider 128, reset enable, watchdog enable.
	 */
	con_str("RESET", "psci failed; arming watchdog");
	wr32(WDT_CL0_BASE, (1u << 5) | 1u | (0xffu << 8) | (3u << 3));
	wr32(WDT_CL0_BASE + 4, 0x1000);
	wr32(WDT_CL0_BASE + 8, 0x1000);
	for (;;)
		__asm__ volatile("wfe");
}

/* Progress markers survive the reset in the unused BOOT partition tail. */
static void mark(uint32_t code)
{
	uint32_t rc = ufs_mark(code);
	con_hex2("MARK", "code=", code, "rc=", rc);
}

/* Same marker with four u32 probe results (read back from TWRP). */
static void mark4(uint32_t code, uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3)
{
	uint32_t rc = ufs_mark4(code, v0, v1, v2, v3);
	con_hex2("MARK", "code=", code, "rc=", rc);
}

/* ---- exceptions ---- */

static void irq_handler(void)
{
	uint64_t iar = rsr("icc_iar1_el1");
	uint32_t id = iar & 0xffffff;

	if (id >= 1020 && id <= 1023)
		return;	/* spurious */
	irq_last = id;
	if (id == (uint32_t)irq_src)
		irq_count++;
	else
		irq_other++;
	if (id == VTIMER_INTID)
		wsr("cntv_tval_el0", rsr("cntfrq_el0") / 100);	/* 10 ms */
	else if (id == PTIMER_INTID)
		wsr("cntp_tval_el0", rsr("cntfrq_el0") / 100);
	wsr("icc_eoir1_el1", iar);
	isb();
}

void exc_handler(uint64_t slot, uint64_t *regs)
{
	if (slot == 5) {	/* IRQ from current EL, SPx */
		irq_handler();
		return;
	}
	con_clear(BLUE);
	switch (slot & 3) {
	case 0: con_str("PANIC", "SYNC"); break;
	case 1: con_str("PANIC", "IRQ"); break;
	case 2: con_str("PANIC", "FIQ"); break;
	default: con_str("PANIC", "SERROR"); break;
	}
	con_hex2("SLOT", "n=", slot, "cpu=", rsr("mpidr_el1"));
	con_str("STAGE", stage);
	con_hex("ESR", rsr("esr_el1"));
	con_hex("ELR", rsr("elr_el1"));
	con_hex("FAR", rsr("far_el1"));
	con_hex("SPSR", rsr("spsr_el1"));
	con_hex("X0", regs[0]);
	con_hex("X1", regs[1]);
	con_hex("X30", regs[29]);	/* stashed lr is just above the frame */
	reset(40);
}

/* ---- watchdog ---- */

/*
 * S-Boot arms the Samsung watchdog (s3c2410-style: WTCON 0x0, WTDAT 0x4,
 * WTCNT 0x8). It resets the phone within seconds if nobody takes care of it,
 * so report the state and disable it while we own the CPU.
 */
static void watchdog_quiet(void)
{
	static const struct { const char *name; uintptr_t base; } w[] = {
		{ "cl0", WDT_CL0_BASE }, { "cl1", WDT_CL1_BASE },
	};
	for (unsigned i = 0; i < sizeof(w) / sizeof(w[0]); i++) {
		uint32_t con = rd32(w[i].base);
		uint32_t cnt = rd32(w[i].base + 8);
		con_hex2("WDT", w[i].name, con, "cnt=", cnt);
		if (con & 1) {
			wr32(w[i].base, 0);	/* disable */
			wr32(w[i].base + 0xc, 1);	/* clear pending interrupt if any */
			con_str("WDT", "was enabled -> disabled");
		}
	}
}

/* ---- SMP ---- */

static uintptr_t find_gicr(void);

void secondary_main(uint64_t idx)
{
	sec_mpidr[idx] = rsr("mpidr_el1") | (1ULL << 63);
	if (idx == 1) {
		uintptr_t r = find_gicr();
		if (r) {
			sec_probe[0] = rd32(r + 0x10080);	/* GICR_IGROUPR0 */
			wr32(r + 0x10080, 0xffffffff);
			sec_probe[1] = rd32(r + 0x10080);
			wr8(r + 0x10400 + 27, 0xa0);	/* priority of INTID 27 */
			sec_probe[2] = rd32(r + 0x10400 + 24);
		}
		sec_probe[3] = r ? 1 : 0xdead;
	}
	__asm__ volatile("dsb sy" ::: "memory");
	psci(PSCI_CPU_OFF, 0, 0, 0);
}

static void test_smp(void)
{
	stage = "smp";
	uint64_t self = rsr("mpidr_el1") & 0xffffff;
	int64_t ret[NR_CPUS];

	for (int i = 1; i < NR_CPUS; i++)
		ret[i] = psci(PSCI_CPU_ON, (uint64_t)i << 8, (uintptr_t)secondary_entry, i);
	delay_ms(500);
	for (int i = 1; i < NR_CPUS; i++) {
		char label[] = "CPU0";
		label[3] = '0' + i;
		if (((uint64_t)i << 8) == self)
			con_str(label, "is boot cpu");
		else
			con_hex2(label, "ret=", (uint32_t)ret[i], "mpidr=",
				 (uint32_t)sec_mpidr[i] | (sec_mpidr[i] ? 0 : 0xdead0000));
	}
	con_hex2("GICR cpu1", "grp=", (uint32_t)sec_probe[0], "now=", (uint32_t)sec_probe[1]);
	con_hex2("GICR cpu1", "pri=", (uint32_t)sec_probe[2], "found=", (uint32_t)sec_probe[3]);
}

/* ---- GIC + timer ---- */

static uintptr_t find_gicr(void)
{
	uint64_t aff = rsr("mpidr_el1");
	uint32_t want = (aff & 0xffffff) | ((aff >> 8) & 0xff000000);

	for (uintptr_t off = 0; off < GICR_SIZE; off += GICR_PE_SIZE) {
		uint64_t typer = rd64(GICR_BASE + off + 8);
		if ((uint32_t)(typer >> 32) == want)
			return GICR_BASE + off;
		if (typer & (1 << 4))	/* Last */
			break;
	}
	return 0;
}

static void gicd_wait_rwp(void)
{
	for (int i = 0; i < 1000000 && (rd32(GICD_BASE) & (1U << 31)); i++)
		;
}

/* Run one interrupt source for ~300 ms and report what the GIC saw. */
static void irq_window(const char *label, uintptr_t r, int src)
{
	uint64_t f = rsr("cntfrq_el0");
	uint32_t pend = 0, act = 0, isr = 0, hppi = 0x3ff, ist = 0;

	irq_count = irq_other = 0;
	irq_last = 0x3ff;
	irq_src = src;
	if (src == VTIMER_INTID) {
		wsr("cntv_tval_el0", f / 100);
		wsr("cntv_ctl_el0", 1);
	} else if (src == PTIMER_INTID) {
		wsr("cntp_tval_el0", f / 100);
		wsr("cntp_ctl_el0", 1);
	}
	isb();
	/* sample state with IRQs still masked, after the first period */
	uint64_t t = now() + f / 50;
	while (now() < t)
		;
	if (src == SGI_INTID)
		wsr("icc_sgi1r_el1", sgi_self(SGI_INTID));
	isb();
	ist = src == PTIMER_INTID ? rsr("cntp_ctl_el0") : rsr("cntv_ctl_el0");
	pend = rd32(r + 0x200);	/* GICR_ISPENDR0 */
	act = rd32(r + 0x300);	/* GICR_ISACTIVER0 */
	isr = rsr("isr_el1");
	hppi = rsr("icc_hppir1_el1");

	__asm__ volatile("msr daifclr, #2" ::: "memory");
	t = now() + f * 3 / 10;
	/* SGI: one already sent above, send 9 more 10 ms apart -> expect 10 */
	uint64_t next = now() + f / 100;
	for (int sent = 1; now() < t;)
		if (src == SGI_INTID && sent < 10 && now() >= next) {
			wsr("icc_sgi1r_el1", sgi_self(SGI_INTID));
			isb();
			sent++;
			next += f / 100;
		}
	__asm__ volatile("msr daifset, #2" ::: "memory");
	wsr("cntv_ctl_el0", 0);
	wsr("cntp_ctl_el0", 0);
	isb();

	con_hex2(label, "irqs=", irq_count, "other=", irq_other);
	con_hex2(" pre", "pend=", pend, "act=", act);
	con_hex2(" pre", "isr=", isr, "hppi=", hppi);
	con_hex2(" pre", "tctl=", ist, "last=", irq_last);
}

static void test_gic(void)
{
	stage = "gic sre";
	uint64_t sre = rsr("icc_sre_el1");
	if (!(sre & 1)) {
		wsr("icc_sre_el1", sre | 1);
		isb();
	}
	if (!(rsr("icc_sre_el1") & 1)) {
		con_str("GIC", "no sysreg iface, skip");
		return;
	}

	stage = "gic dist";
	uint32_t dctlr = rd32(GICD_BASE);
	/* Non-secure view: bit0 EnableGrp1, bit1 EnableGrp1A, bit4 ARE_NS. */
	wr32(GICD_BASE, dctlr | 0x13);
	gicd_wait_rwp();
	con_hex2("GICD", "was=", dctlr, "now=", rd32(GICD_BASE));

	stage = "gic redist";
	uintptr_t r = find_gicr();
	if (!r) {
		con_str("GICR", "not found");
		return;
	}
	uint32_t waker = rd32(r + 0x14);	/* GICR_WAKER */
	if (waker & 2) {
		wr32(r + 0x14, waker & ~2U);
		for (int i = 0; i < 100000 && (rd32(r + 0x14) & 4); i++)
			;
	}
	con_hex2("GICR", "base=", r, "waker=", rd32(r + 0x14));

	stage = "gic config";
	wr32(r + 0x10080, 0xffffffff);	/* GICR_IGROUPR0 */
	uint32_t en_before = rd32(r + 0x10100);
	for (int id = 0; id < 32; id++)
		wr8(r + 0x10400 + id, 0xa0);
	wr32(r + 0x10100, (1U << VTIMER_INTID) | (1U << PTIMER_INTID) | (1U << SGI_INTID));
	con_hex2("ENABLE", "was=", en_before, "now=", rd32(r + 0x10100));

	uint64_t ctlr = rsr("icc_ctlr_el1");
	wsr("icc_ctlr_el1", ctlr & ~2ULL);	/* EOImode 0: EOIR also deactivates */
	wsr("icc_pmr_el1", 0xf0);
	wsr("icc_bpr1_el1", 0);
	wsr("icc_igrpen1_el1", 1);
	isb();
	con_hex2("ICC", "ctlr=", ctlr, "grpen1=", rsr("icc_igrpen1_el1"));

	stage = "gic vtimer";
	irq_window("VTIMER", r, VTIMER_INTID);
	stage = "gic ptimer";
	irq_window("PTIMER", r, PTIMER_INTID);
	stage = "gic sgi";
	irq_window("SGI1", r, SGI_INTID);
	wr32(r + 0x10180, 0xffffffff);	/* GICR_ICENABLER0 */
	isb();
}

/* ---- main ---- */

static uint64_t scratch[8192];	/* 64KB, lives in our (later cacheable) image */

static uint64_t ticks_fill(uint32_t c)
{
	uint64_t t = now();
	con_clear(c);
	return now() - t;
}

static uint64_t ticks_mem(void)
{
	uint64_t t = now();
	for (int pass = 0; pass < 16; pass++)
		for (int i = 0; i < 8192; i++)
			scratch[i] = scratch[i] * 3 + i;
	return now() - t;
}

static uint32_t to_us(uint64_t ticks)
{
	return (uint32_t)(ticks * 1000000 / (rsr("cntfrq_el0") ? rsr("cntfrq_el0") : 1));
}

void shim_main(uint64_t dtb)
{
	struct mmu_info mi;

	stage = "main";
	con_clear(RED);
	con_str("SHIM", "o1s: Galaxy S21 / Exynos 2100 bring-up");

	uint64_t el = rsr("CurrentEL");
	uint64_t mmfr0 = rsr("id_aa64mmfr0_el1");
	uint64_t frq = rsr("cntfrq_el0");
	uint64_t pct = rsr("cntpct_el0");
	uint64_t vct = rsr("cntvct_el0");
	con_hex2("CPU", "el=", (uint32_t)(el >> 2), "mpidr=", (uint32_t)rsr("mpidr_el1"));
	con_hex2("MMFR0", "parange=", (uint32_t)(mmfr0 & 0xf), "tg16=", (uint32_t)((mmfr0 >> 20) & 0xf));
	con_hex2("TIMER", "cntfrq=", (uint32_t)frq, "cntvoff=", (uint32_t)(vct - pct));
	con_hex2("DAIF", "raw=", (uint32_t)rsr("daif"), "sctlr=", (uint32_t)rsr("sctlr_el1"));
	con_skip();
	watchdog_quiet();
	con_skip();

	/* Probe the internal UFS while the MMU is still off: it also records
	 * the BOOT partition for the persistent markers, which is what makes
	 * a userspace boot diagnosable without any display output. */
	stage = "ufs";
	test_ufs();
	mark(0x30);	/* UFS probe done (also records the BOOT partition) */
	/*
	 * Is DECON still scanning out the bootloader's framebuffer? FRAME_COUNT
	 * at 0x19F00004 advances if it is. Reading a gated block could hang, so
	 * the marker before this line is the last thing written if it does.
	 */
	stage = "decon probe";
	uint32_t fc0 = rd32(0x19F00004u);
	delay_ms(20);
	uint32_t fc1 = rd32(0x19F00004u);
	/*
	 * Re-commit the bootloader's configuration (no register values change):
	 * global + all window shadow update request. On a command-mode panel
	 * this is what makes the panel show the updated framebuffer content.
	 */
	uint32_t up = rd32(0x19F00050u);
	wr32(0x19F00050u, up | 0x8000FFFFu);
	delay_ms(20);
	uint32_t fc2 = rd32(0x19F00004u);
	mark4(0x31, fc1 - fc0, fc2 - fc1, up, rd32(0x19F00050u));
	con_skip();

	/* A payload in the initrd means: boot it (MMU stays off). */
	stage = "loader";
	const char *why = loader_boot(dtb);
	con_str("LOADER", why);
	con_skip();

	stage = "fill off";
	uint64_t fill_off = ticks_fill(RED);
	uint64_t mem_off = ticks_mem();

	stage = "mmu enable";
	int rc = mmu_enable(&mi);
	mark(0x40);	/* MMU test done; UFS markers now rely on coherent DMA */

	stage = "fill on";
	uint64_t fill_on = rc ? 0 : ticks_fill(RED);
	uint64_t mem_on = rc ? 0 : ticks_mem();
	if (rc)
		con_clear(RED);

	con_str("SHIM", "o1s milestone 3");
	con_skip();
	con_hex2("DTB", "at=", (uint32_t)dtb, "magic=", dtb ? __builtin_bswap32(rd32(dtb)) : 0);
	con_hex2("IMAGE", "lo=", (uint32_t)mi.img_lo, "hi=", (uint32_t)mi.img_hi);
	con_hex2("MMU", "rc=", rc, "l3=", mi.n_l3);
	con_hex2("TTBR0", "pa=", (uint32_t)mi.ttbr, "pa_hi=", (uint32_t)(mi.ttbr >> 32));
	con_hex("SCTLR0", mi.sctlr_before);
	con_hex("SCTLR1", mi.sctlr_after);
	con_hex2("PAR img", "v=", (uint32_t)mmu_probe((uintptr_t)shim_main), "", 0);
	con_hex2("PAR fb", "v=", (uint32_t)mmu_probe(FB_PHYS + 0x1000), "", 0);
	con_hex2("PAR gic", "v=", (uint32_t)mmu_probe(GICD_BASE), "", 0);
	con_skip();
	con_hex2("FILL us", "off=", to_us(fill_off), "on=", to_us(fill_on));
	con_hex2("MEM us", "off=", to_us(mem_off), "on=", to_us(mem_on));
	con_skip();

	stage = "psci";
	con_hex2("PSCI", "ver=", (uint32_t)psci(PSCI_VERSION, 0, 0, 0), "smccc=", (uint32_t)psci(SMCCC_VERSION, 0, 0, 0));
	mark(0x50);
	con_skip();
	test_gic();
	mark(0x60);
	con_skip();
	test_smp();
	mark(0x70);

	stage = "done";
	mark(0x7f);
	reset(40);
}
