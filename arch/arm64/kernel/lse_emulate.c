// SPDX-License-Identifier: GPL-2.0-only
/*
 * Userspace emulation of ARMv8.1 LSE atomics for ARMv8.0 CPUs (Cortex-A53).
 *
 * Prebuilt Android vendor blobs (Mesa, drm_hwcomposer, first stage init)
 * built for ARMv8.2 use LSE atomics unconditionally. On cores without LSE
 * they raise an undefined instruction exception; emulate them here with
 * LL/SC on the user address.
 */

#include <linux/kernel.h>
#include <linux/uaccess.h>
#include <linux/ratelimit.h>
#include <linux/sched.h>

#include <asm/insn.h>
#include <asm/ptrace.h>
#include <asm/traps.h>
#include <asm/uaccess.h>

static inline u64 reg_read(struct pt_regs *regs, int r)
{
	return r == 31 ? 0 : regs->regs[r];
}

static inline void reg_write(struct pt_regs *regs, int r, u64 val)
{
	if (r != 31)
		regs->regs[r] = val;
}

static u64 sext(u64 v, int size)
{
	int bits = 8 << size;

	if (bits == 64)
		return v;
	return (u64)(((s64)(v << (64 - bits))) >> (64 - bits));
}

static u64 zext(u64 v, int size)
{
	int bits = 8 << size;

	return bits == 64 ? v : v & ((1ULL << bits) - 1);
}

/* opc for LD<op>: 0 add, 1 clr, 2 eor, 3 set, 4 smax, 5 smin, 6 umax, 7 umin */
static u64 lse_op(int opc, u64 old, u64 arg, int size)
{
	switch (opc) {
	case 0: return old + arg;
	case 1: return old & ~arg;
	case 2: return old ^ arg;
	case 3: return old | arg;
	case 4: return (s64)sext(old, size) > (s64)sext(arg, size) ? old : arg;
	case 5: return (s64)sext(old, size) < (s64)sext(arg, size) ? old : arg;
	case 6: return zext(old, size) > zext(arg, size) ? old : arg;
	case 7: return zext(old, size) < zext(arg, size) ? old : arg;
	}
	return old;
}

/*
 * Atomic read-modify-write on user memory using LL/SC.
 * mode: 0 = ld<op>, 1 = swp, 2 = cas
 * Returns 0 on success with *oldp set, -EFAULT on fault.
 */
static int user_atomic_rmw(void __user *uaddr, int size, int mode, int opc,
			   u64 arg, u64 cmp, u64 *oldp)
{
	u64 old, new;
	unsigned int tmp;
	int ret = 0;
	int loops = 1024;

	if (!access_ok(uaddr, 1 << size))
		return -EFAULT;
	if ((unsigned long)uaddr & ((1 << size) - 1))
		return -EFAULT;

	do {
		uaccess_enable_privileged();
		switch (size) {
		case 0:
			asm volatile("1: ldxrb %w0, [%2]\n2:\n"
				     _ASM_EXTABLE_UACCESS_ERR(1b, 2b, %w1)
				     : "=&r"(old), "+r"(ret) : "r"(uaddr) : "memory");
			break;
		case 1:
			asm volatile("1: ldxrh %w0, [%2]\n2:\n"
				     _ASM_EXTABLE_UACCESS_ERR(1b, 2b, %w1)
				     : "=&r"(old), "+r"(ret) : "r"(uaddr) : "memory");
			break;
		case 2:
			asm volatile("1: ldxr %w0, [%2]\n2:\n"
				     _ASM_EXTABLE_UACCESS_ERR(1b, 2b, %w1)
				     : "=&r"(old), "+r"(ret) : "r"(uaddr) : "memory");
			break;
		default:
			asm volatile("1: ldxr %0, [%2]\n2:\n"
				     _ASM_EXTABLE_UACCESS_ERR(1b, 2b, %w1)
				     : "=&r"(old), "+r"(ret) : "r"(uaddr) : "memory");
			break;
		}
		if (ret) {
			uaccess_disable_privileged();
			return -EFAULT;
		}
		old = zext(old, size);

		if (mode == 2 && old != zext(cmp, size)) {
			asm volatile("clrex" ::: "memory");
			uaccess_disable_privileged();
			*oldp = old;
			return 0;
		}
		new = mode == 0 ? lse_op(opc, old, arg, size) : arg;

		tmp = 1;
		switch (size) {
		case 0:
			asm volatile("1: stlxrb %w0, %w3, [%2]\n2:\n"
				     _ASM_EXTABLE_UACCESS_ERR(1b, 2b, %w1)
				     : "=&r"(tmp), "+r"(ret) : "r"(uaddr), "r"(new) : "memory");
			break;
		case 1:
			asm volatile("1: stlxrh %w0, %w3, [%2]\n2:\n"
				     _ASM_EXTABLE_UACCESS_ERR(1b, 2b, %w1)
				     : "=&r"(tmp), "+r"(ret) : "r"(uaddr), "r"(new) : "memory");
			break;
		case 2:
			asm volatile("1: stlxr %w0, %w3, [%2]\n2:\n"
				     _ASM_EXTABLE_UACCESS_ERR(1b, 2b, %w1)
				     : "=&r"(tmp), "+r"(ret) : "r"(uaddr), "r"(new) : "memory");
			break;
		default:
			asm volatile("1: stlxr %w0, %3, [%2]\n2:\n"
				     _ASM_EXTABLE_UACCESS_ERR(1b, 2b, %w1)
				     : "=&r"(tmp), "+r"(ret) : "r"(uaddr), "r"(new) : "memory");
			break;
		}
		uaccess_disable_privileged();
		if (ret)
			return -EFAULT;
	} while (tmp && --loops);

	if (tmp)
		return -EAGAIN;
	asm volatile("dmb ish" ::: "memory");
	*oldp = old;
	return 0;
}

static int fault_in(void __user *uaddr, int size)
{
	u64 v = 0;

	/* Touch the page for write so the LL/SC sequence can succeed */
	if (copy_from_user(&v, uaddr, 1 << size))
		return -EFAULT;
	if (copy_to_user(uaddr, &v, 1 << size))
		return -EFAULT;
	return 0;
}

static int do_rmw(void __user *uaddr, int size, int mode, int opc,
		  u64 arg, u64 cmp, u64 *oldp)
{
	int ret, tries = 4;

	while (tries--) {
		ret = user_atomic_rmw(uaddr, size, mode, opc, arg, cmp, oldp);
		if (ret != -EFAULT)
			break;
		if (fault_in(uaddr, size))
			return -EFAULT;
	}
	return ret;
}

/*
 * Encodings (Arm ARM C4.1.94 "Atomic memory operations" and C6.2 CAS):
 *   LD<op>/SWP: size 111 V=0 00 A R 1 Rs o3 opc 00 Rn Rt
 *     mask 0x3f200c00 == 0x38200000
 *   CAS:        size 001000 1 L 1 Rs o0 11111 Rn Rt
 *     mask 0x3fa07c00 == 0x08a07c00
 *   CASP:       0 sz 001000 0 L 1 Rs o0 11111 Rn Rt
 *     mask 0xbfa07c00 == 0x08207c00
 */
bool try_emulate_lse_atomic(struct pt_regs *regs, u32 insn)
{
	int size, rs, rn, rt, ret;
	void __user *uaddr;
	u64 old;

	if (!user_mode(regs) || compat_user_mode(regs))
		return false;

	rs = (insn >> 16) & 0x1f;
	rn = (insn >> 5) & 0x1f;
	rt = insn & 0x1f;
	uaddr = (void __user *)(rn == 31 ? regs->sp : regs->regs[rn]);
	uaddr = untagged_addr(uaddr);

	if ((insn & 0x3f200c00) == 0x38200000) {
		int o3 = (insn >> 15) & 1;
		int opc = (insn >> 12) & 7;

		size = insn >> 30;
		if (o3) {
			if (opc != 0)
				return false;	/* LDAPR etc: not LSE */
			ret = do_rmw(uaddr, size, 1, 0, reg_read(regs, rs), 0, &old);
		} else {
			ret = do_rmw(uaddr, size, 0, opc, reg_read(regs, rs), 0, &old);
		}
		if (ret)
			goto fault;
		reg_write(regs, rt, old);
	} else if ((insn & 0x3fa07c00) == 0x08a07c00) {
		size = insn >> 30;
		ret = do_rmw(uaddr, size, 2, 0, reg_read(regs, rt),
			     reg_read(regs, rs), &old);
		if (ret)
			goto fault;
		reg_write(regs, rs, old);
	} else if ((insn & 0xbfa07c00) == 0x08207c00) {
		/* CASP: pairs of 32 or 64 bit registers; emulate as 2x width */
		int sz = (insn >> 30) & 1;
		u64 cmp_lo = reg_read(regs, rs), cmp_hi = reg_read(regs, rs + 1);
		u64 new_lo = reg_read(regs, rt), new_hi = reg_read(regs, rt + 1);

		if (!sz) {
			u64 cmp = (cmp_lo & 0xffffffff) | (cmp_hi << 32);
			u64 new = (new_lo & 0xffffffff) | (new_hi << 32);

			ret = do_rmw(uaddr, 3, 2, 0, new, cmp, &old);
			if (ret)
				goto fault;
			reg_write(regs, rs, old & 0xffffffff);
			reg_write(regs, rs + 1, old >> 32);
		} else {
			/* 128-bit CASP: use ldxp/stlxp */
			u64 o_lo, o_hi;
			unsigned int tmp = 1;
			int err = 0, loops = 1024;

			if (!access_ok(uaddr, 16) || ((unsigned long)uaddr & 15))
				goto fault;
			if (fault_in(uaddr, 3) || fault_in(uaddr + 8, 3))
				goto fault;
			do {
				uaccess_enable_privileged();
				asm volatile("1: ldxp %0, %1, [%3]\n2:\n"
					     _ASM_EXTABLE_UACCESS_ERR(1b, 2b, %w2)
					     : "=&r"(o_lo), "=&r"(o_hi), "+r"(err)
					     : "r"(uaddr) : "memory");
				if (err) {
					uaccess_disable_privileged();
					goto fault;
				}
				if (o_lo != cmp_lo || o_hi != cmp_hi) {
					asm volatile("clrex" ::: "memory");
					uaccess_disable_privileged();
					tmp = 0;
					break;
				}
				asm volatile("1: stlxp %w0, %3, %4, [%2]\n2:\n"
					     _ASM_EXTABLE_UACCESS_ERR(1b, 2b, %w1)
					     : "=&r"(tmp), "+r"(err)
					     : "r"(uaddr), "r"(new_lo), "r"(new_hi)
					     : "memory");
				uaccess_disable_privileged();
				if (err)
					goto fault;
			} while (tmp && --loops);
			asm volatile("dmb ish" ::: "memory");
			reg_write(regs, rs, o_lo);
			reg_write(regs, rs + 1, o_hi);
		}
	} else {
		return false;
	}

	arm64_skip_faulting_instruction(regs, AARCH64_INSN_SIZE);
	return true;

fault:
	arm64_force_sig_fault(SIGSEGV, SEGV_ACCERR, (unsigned long)uaddr,
			      "LSE emulation fault");
	return true;
}
