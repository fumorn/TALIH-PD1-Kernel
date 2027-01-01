# SPDX-License-Identifier: GPL-2.0
# TEEI experiment: vendor TEEI replaces upstream generic TEE core when enabled.
ifneq ($(CONFIG_MICROTRUST_TEE_SUPPORT),y)
obj-$(CONFIG_TEE) += tee.o
tee-objs += tee_core.o
tee-objs += tee_shm.o
tee-objs += tee_shm_pool.o
obj-$(CONFIG_OPTEE) += optee/
obj-$(CONFIG_AMDTEE) += amdtee/
obj-$(CONFIG_ARM_TSTEE) += tstee/
endif
obj-$(CONFIG_MICROTRUST_TEE_SUPPORT) += teei/
