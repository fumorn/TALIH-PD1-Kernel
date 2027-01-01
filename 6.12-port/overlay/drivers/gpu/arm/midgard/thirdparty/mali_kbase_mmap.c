/*
 * Minimal 6.12 port of kbase_context_get_unmapped_area().
 *
 * The 4.14 implementation walked mm->mm_rb / vma->vm_rb directly to apply
 * shader-code and 4GB alignment constraints.  Those rbtree fields were
 * replaced by the maple tree in 6.12, and vm_unmapped_area() is not exported
 * to modules.  Use the exported mm_get_unmapped_area() for the initial port.
 *
 * TODO: restore KBASE_REG_GPU_VA_SAME_4GB_PAGE and shader-code alignment
 * constraints using the maple tree or a built-in-only implementation.
 */
#include <linux/mman.h>
#include <linux/mm.h>
#include <linux/sched/mm.h>

#include "../mali_kbase.h"

unsigned long kbase_context_get_unmapped_area(struct kbase_context *const kctx,
		const unsigned long addr, const unsigned long len,
		const unsigned long pgoff, const unsigned long flags)
{
	if ((flags & MAP_FIXED) || addr)
		return -EINVAL;

	return mm_get_unmapped_area(current->mm, kctx->filp, addr, len,
				    pgoff, flags);
}
