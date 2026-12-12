// SPDX-License-Identifier: GPL-2.0-only
/*
 * Secondary CPU bring-up for Exynos5433 (trelte/N910) without TF-A/PSCI.
 *
 * There is no PSCI firmware on this platform: S-Boot (via bnuuyloader)
 * drops the boot core into AArch64 EL1 and the Samsung EL3 monitor holds
 * the secondary cores powered off.  Booting a secondary core therefore
 * requires, in order:
 *
 *  1. Power the core (and, for the first core of a cluster, the cluster
 *     non-CPU/L2 domain) up through the Exynos PMU at 0x105c0000.
 *  2. Write the address of an AArch32 trampoline stub into the SYSRAM
 *     boot registers the EL3 holding pen branches through.
 *  3. Release the core with Samsung's legacy CPU1BOOT SMC (-4, physical
 *     CPU id in r1) and a SEV.
 *  4. The core executes the trampoline in AArch32, which performs the
 *     same monitor call bnuuyloader uses on the boot core
 *     (SMC 0x82000400, r1 = AArch64 entry, r2 = 0x800, r3 = 1) to switch
 *     it to AArch64 at the kernel's secondary_entry.
 *
 * MPIDR/cluster layout on Exynos5433 (per exynos5433.dtsi):
 *   aff1 = 0, aff0 = 0..3  ->  A57 cores (logical cpu4..7)
 *   aff1 = 1, aff0 = 0..3  ->  A53 cores (logical cpu0..3)
 * The PMU core block index is aff0 + 4 * aff1 (see Samsung's
 * exynos5433_cpu_up()), i.e. blocks at PMU+0x2000 + idx * 0x80.
 */

#define pr_fmt(fmt) "smp: exynos5433: " fmt

#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/types.h>

#include <asm/barrier.h>
#include <asm/cacheflush.h>
#include <asm/cpu_ops.h>
#include <asm/cputype.h>
#include <asm/memory.h>
#include <asm/smp_plat.h>

extern void secondary_entry(void);

/* Exynos5433 PMU (system-controller@105c0000 in exynos5433.dtsi) */
#define EXYNOS5433_PMU_BASE_PHYS	0x105c0000ULL
#define EXYNOS5433_PMU_SIZE		0x5008
#define EXYNOS5433_ARM_CORE_CFG_BASE	0x2000
#define EXYNOS5433_ARM_CORE_CFG(_idx) \
	(EXYNOS5433_ARM_CORE_CFG_BASE + (_idx) * 0x80)
#define EXYNOS5433_ARM_CORE_STATUS(_idx) \
	(EXYNOS5433_ARM_CORE_CFG(_idx) + 0x04)
#define EXYNOS5433_CORE_PWR_EN		0xf

/* Cluster non-CPU (L2/SCI) domain config regs, indexed by MPIDR aff1. */
static const unsigned int exynos5433_noncpu_cfg[2] = { 0x2400, 0x2420 };

/*
 * SYSRAM boot registers read by the EL3 holding pen.  The per-CPU array
 * in non-secure SYSRAM is described by the DT cpu-release-addr property;
 * Samsung's firmware also uses a single global register at
 * SYSRAM_NS + 0x1c, and a secure-SYSRAM array at 0x02020000 indexed by
 * (aff1 ? 0 : 0x10) + 4 * aff0.  The trampoline address is the same for
 * every core, so write all of them.
 */
#define EXYNOS5433_SYSRAM_NS_PHYS	0x0207b000ULL
#define EXYNOS5433_SYSRAM_NS_BOOT_REG	(EXYNOS5433_SYSRAM_NS_PHYS + 0x1c)
#define EXYNOS5433_SYSRAM_PHYS		0x02020000ULL

/* Samsung legacy SMC commands (see arch/arm/mach-exynos/smc.h). */
#define EXYNOS_SMC_CMD_CPU1BOOT		0xfffffffcU	/* -4 */
#define EXYNOS_SMC_CPU1BOOT_A64		0x82000400U

#define EXYNOS5433_POWER_TIMEOUT_US	10000

static void __iomem *pmu_base;
static u64 cpu_hwid[NR_CPUS];
static phys_addr_t cpu_release_addr[NR_CPUS];
static void *trampoline_va;
static phys_addr_t trampoline_pa;

static unsigned int cpu_aff0(u64 hwid)
{
	return hwid & 0xff;
}

static unsigned int cpu_aff1(u64 hwid)
{
	return (hwid >> 8) & 0xff;
}

static void exynos_smc(u64 cmd, u64 arg1, u64 arg2, u64 arg3)
{
	u64 x0 = cmd, x1 = arg1, x2 = arg2, x3 = arg3;

	asm volatile("smc #0"
		     : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
		     : : "memory");
}

/* AArch32 encodings (the aarch64 assembler cannot emit AArch32 code). */
static u32 arm32_movw(unsigned int rd, unsigned int imm16)
{
	return 0xe3000000U | ((imm16 >> 12) << 16) | (rd << 12) |
		(imm16 & 0xfff);
}

static u32 arm32_movt(unsigned int rd, unsigned int imm16)
{
	return 0xe3400000U | ((imm16 >> 12) << 16) | (rd << 12) |
		(imm16 & 0xfff);
}

static int exynos5433_prepare_trampoline(void)
{
	struct page *page;
	phys_addr_t entry;
	void *va;
	u32 code[8];

	if (trampoline_va)
		return 0;

	page = alloc_page(GFP_KERNEL | __GFP_ZERO);
	if (!page)
		return -ENOMEM;

	va = page_address(page);
	trampoline_pa = page_to_phys(page);
	if (trampoline_pa > U32_MAX) {
		free_page((unsigned long)va);
		trampoline_pa = 0;
		return -EOVERFLOW;
	}

	/*
	 * AArch32 trampoline: the same monitor call bnuuyloader uses on
	 * the boot core switches this core to AArch64 EL2/EL1 at r1.
	 *   movw r1, #entry_lo ; movt r1, #entry_hi
	 *   movw r2, #0x800    ; movw r3, #1
	 *   movw r0, #0x0400   ; movt r0, #0x8200
	 *   smc #0             ; b .
	 */
	entry = __pa_symbol(secondary_entry);
	code[0] = arm32_movw(1, entry & 0xffff);
	code[1] = arm32_movt(1, (entry >> 16) & 0xffff);
	code[2] = arm32_movw(2, 0x800);
	code[3] = arm32_movw(3, 1);
	code[4] = arm32_movw(0, 0x0400);
	code[5] = arm32_movt(0, 0x8200);
	code[6] = 0xe1600070;	/* smc #0 */
	code[7] = 0xeafffffe;	/* b . */
	memcpy(va, code, sizeof(code));

	/* Clean to PoC for the EL3 fetch, invalidate the I-cache lines. */
	dcache_clean_inval_poc((unsigned long)va,
			       (unsigned long)va + sizeof(code));
	icache_inval_pou((unsigned long)va, (unsigned long)va + sizeof(code));
	asm volatile("dsb sy" ::: "memory");
	asm volatile("isb" ::: "memory");

	trampoline_va = va;
	return 0;
}

static int write_boot_reg(phys_addr_t reg_pa, phys_addr_t tramp_pa)
{
	void __iomem *addr;
	int ret = 0;

	addr = ioremap_cache(reg_pa, sizeof(u32));
	if (!addr)
		return -ENOMEM;

	writel((u32)tramp_pa, addr);
	dcache_clean_inval_poc((unsigned long)addr,
			       (unsigned long)addr + sizeof(u32));
	iounmap(addr);
	return ret;
}

static int exynos5433_write_trampoline_addr(unsigned int cpu)
{
	phys_addr_t regs[3];
	phys_addr_t prev = ~(phys_addr_t)0;
	unsigned int aff0 = cpu_aff0(cpu_hwid[cpu]);
	unsigned int aff1 = cpu_aff1(cpu_hwid[cpu]);
	int ret = 0;
	int i;

	regs[0] = cpu_release_addr[cpu];
	regs[1] = EXYNOS5433_SYSRAM_NS_BOOT_REG;
	regs[2] = EXYNOS5433_SYSRAM_PHYS + (aff1 ? 0 : 0x10) + 4 * aff0;

	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		if (!regs[i] || regs[i] == prev)
			continue;
		prev = regs[i];
		ret = write_boot_reg(regs[i], trampoline_pa);
		if (ret)
			pr_warn("CPU%u: writing boot reg %pa failed: %d\n",
				cpu, &regs[i], ret);
	}

	return ret;
}

static int exynos5433_cpu_init(unsigned int cpu)
{
	struct device_node *dn;
	u32 reg, release;
	int ret;

	dn = of_get_cpu_node(cpu, NULL);
	if (!dn)
		return -ENODEV;

	if (!of_property_read_u32(dn, "reg", &reg)) {
		cpu_hwid[cpu] = reg;
	} else if (cpu_logical_map(cpu) != INVALID_HWID) {
		cpu_hwid[cpu] = cpu_logical_map(cpu);
	} else {
		/* exynos5433.dtsi order: cpu0..3 = A53 (aff1=1), cpu4..7 = A57 */
		cpu_hwid[cpu] = cpu < 4 ? 0x100 + cpu : cpu - 4;
	}

	ret = of_property_read_u32(dn, "cpu-release-addr", &release);
	if (!ret) {
		cpu_release_addr[cpu] = release;
	} else {
		cpu_release_addr[cpu] = EXYNOS5433_SYSRAM_NS_PHYS +
			(cpu_aff1(cpu_hwid[cpu]) ? 0x10 : 0) +
			4 * cpu_aff0(cpu_hwid[cpu]);
		pr_warn("CPU%u: no cpu-release-addr, using fallback %pa\n",
			cpu, &cpu_release_addr[cpu]);
	}
	of_node_put(dn);

	if (!pmu_base) {
		struct device_node *pmu;

		pmu = of_find_compatible_node(NULL, NULL,
					      "samsung,exynos5433-pmu");
		if (pmu) {
			pmu_base = of_iomap(pmu, 0);
			of_node_put(pmu);
		}
		if (!pmu_base)
			pmu_base = ioremap(EXYNOS5433_PMU_BASE_PHYS,
					   EXYNOS5433_PMU_SIZE);
		if (!pmu_base)
			return -ENOMEM;
	}

	return 0;
}

static int exynos5433_cpu_prepare(unsigned int cpu)
{
	int ret;

	if (!cpu_release_addr[cpu])
		return -ENODEV;

	ret = exynos5433_prepare_trampoline();
	if (ret) {
		pr_err("CPU%u: trampoline allocation failed: %d\n", cpu, ret);
		return ret;
	}

	return exynos5433_write_trampoline_addr(cpu);
}

static int exynos5433_poll_pmu_status(unsigned int status_offset)
{
	unsigned int timeout = EXYNOS5433_POWER_TIMEOUT_US;
	u32 val;

	do {
		val = readl(pmu_base + status_offset);
		if ((val & 0xf) == 0xf)
			return 0;
		udelay(10);
		timeout -= 10;
	} while (timeout);

	return -ETIMEDOUT;
}

static int exynos5433_power_cluster_noncpu(unsigned int cpu)
{
	unsigned int aff1 = cpu_aff1(cpu_hwid[cpu]);
	unsigned int offset;
	u32 val;

	/* Only the first core of a cluster needs its non-CPU domain up. */
	if (cpu_aff0(cpu_hwid[cpu]) != 0 || aff1 > 1)
		return aff1 > 1 ? -EINVAL : 0;

	offset = exynos5433_noncpu_cfg[aff1];
	val = readl(pmu_base + offset) | EXYNOS5433_CORE_PWR_EN;
	writel(val, pmu_base + offset);

	if (exynos5433_poll_pmu_status(offset + 0x04))
		pr_warn("CPU%u: cluster non-CPU domain did not come up, continuing\n",
			cpu);

	return 0;
}

static int exynos5433_power_core(unsigned int cpu)
{
	unsigned int aff0 = cpu_aff0(cpu_hwid[cpu]);
	unsigned int aff1 = cpu_aff1(cpu_hwid[cpu]);
	unsigned int idx, offset;
	u32 val;
	int ret;

	if (aff1 > 1 || aff0 > 3)
		return -EINVAL;

	/* PMU block index: core + 4 * cluster (exynos5433_cpu_up). */
	idx = aff0 + 4 * aff1;
	offset = EXYNOS5433_ARM_CORE_CFG(idx);

	val = readl(pmu_base + EXYNOS5433_ARM_CORE_STATUS(idx));
	if ((val & 0xf) == 0xf)
		return 0;

	val = readl(pmu_base + offset) | EXYNOS5433_CORE_PWR_EN;
	writel(val, pmu_base + offset);

	ret = exynos5433_poll_pmu_status(EXYNOS5433_ARM_CORE_STATUS(idx));
	if (ret)
		pr_err("CPU%u: power up timed out (mpidr 0x%llx)\n",
		       cpu, cpu_hwid[cpu]);

	return ret;
}

static int exynos5433_cpu_boot(unsigned int cpu)
{
	int ret;

	if (!pmu_base)
		return -ENODEV;

	ret = exynos5433_prepare_trampoline();
	if (ret)
		return ret;

	ret = exynos5433_power_cluster_noncpu(cpu);
	if (ret)
		return ret;

	ret = exynos5433_power_core(cpu);
	if (ret)
		return ret;

	ret = exynos5433_write_trampoline_addr(cpu);
	if (ret) {
		pr_err("CPU%u: setting boot address failed: %d\n", cpu, ret);
		return ret;
	}

	asm volatile("dsb sy" ::: "memory");

	/* Release the core from the EL3 holding pen. */
	exynos_smc(EXYNOS_SMC_CMD_CPU1BOOT, cpu_hwid[cpu], 0, 0);

	asm volatile("dsb sy" ::: "memory");
	sev();

	return 0;
}

const struct cpu_operations smp_exynos5433_ops = {
	.name		= "exynos5433-smp",
	.cpu_init	= exynos5433_cpu_init,
	.cpu_prepare	= exynos5433_cpu_prepare,
	.cpu_boot	= exynos5433_cpu_boot,
};
