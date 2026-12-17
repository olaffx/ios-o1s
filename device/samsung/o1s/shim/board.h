#pragma once
/*
 * Board constants for the Samsung Galaxy S21 5G (o1s), Exynos 2100 (S5E9840).
 *
 * Every value here was read from the actual SM-G991B running a recovery with
 * root adb: the live device tree (/sys/firmware/fdt), /proc/iomem, the boot
 * loader command line and /proc/interrupts. See docs/PORTING-ANALYSIS.md.
 */

#define O1S 1

/* Bootloader framebuffer: cmdline s3cfb.bootloaderfb=0xfa000000, 1080x2400 */
#define FB_BASE		0xfa000000UL
#define FB_PHYS		FB_BASE
#define FB_W		1080
#define FB_H		2400
#define FB_STRIDE	(FB_W * 4)	/* a8r8g8b8 */

/* GICv3: /proc/device-tree interrupt-controller@10200000 */
#define GICD_BASE	0x10200000UL
#define GICR_BASE	0x10240000UL
#define GICR_SIZE	0x200000UL
#define GICR_PE_SIZE	0x20000UL	/* 8 redistributors, 2 clusters */

/* Architected timer: clock-frequency 26 MHz; PPI 11 (virt) -> INTID 27.
 * /proc/interrupts shows GICv3 27 for arch_timer. */
#define TIMEBASE	26000000UL
#define VTIMER_INTID	27
#define PTIMER_INTID	30
#define SGI_INTID	1

/* Samsung Exynos UFS host (UFSHCI): ufs@0x13100000 */
#define UFS_BASE	0x13100000UL

/* Samsung debug UART (ttySAC0); console on the retail unit is "ram" */
#define UART_BASE	0x10540000UL

/* Samsung watchdog blocks (watchdog_cl0/cl1), from /proc/iomem */
#define WDT_CL0_BASE	0x10050000UL
#define WDT_CL1_BASE	0x10060000UL

/*
 * PSCI conduit: the Exynos EL2 firmware ("uh") is entered with hvc
 * (psci { method = "hvc"; } in the live device tree), unlike Qualcomm's smc.
 */
#define PSCI_USE_HVC	1
