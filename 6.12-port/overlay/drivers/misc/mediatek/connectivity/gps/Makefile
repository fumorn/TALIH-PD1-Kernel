# SPDX-License-Identifier: GPL-2.0
# GPS driver (legacy STP path, MT6771/MT6631) for Linux 6.12.
# Source: MediaTek vendor-mediatek-kernel-modules-connectivity-gps (via
# Chrs2021/TitanPocket-OpenLinux modules/connectivity/gps), adapted for 6.12.

obj-m += gps_drv.o
gps_drv-y := stp_chrdev_gps.o

ccflags-y += -DCONFIG_MTK_WCN_ARM64
ccflags-y += -DMTK_WCN_WMT_STP_EXP_SYMBOL_ABSTRACT
ccflags-y += -DWMT_IDC_SUPPORT=0
ccflags-y += -DSOC_CO_CLOCK_FLAG=1
ccflags-y += -DWMT_CREATE_NODE_DYNAMIC=1
ccflags-y += -DREMOVE_MK_NODE=0

ccflags-y += -I$(srctree)/drivers/misc/mediatek/connectivity/common
ccflags-y += -I$(srctree)/drivers/misc/mediatek/connectivity/common/common_main/include
ccflags-y += -I$(srctree)/drivers/misc/mediatek/connectivity/common/common_main/core/include
ccflags-y += -I$(srctree)/drivers/misc/mediatek/connectivity/common/common_main/linux/include
ccflags-y += -I$(srctree)/drivers/misc/mediatek/connectivity/common/common_main/platform/include
ccflags-y += -I$(srctree)/drivers/misc/mediatek/include
ccflags-y += -I$(srctree)/drivers/misc/mediatek/include/mt-plat
ccflags-y += -I$(srctree)/drivers/misc/mediatek/include/mt-plat/mt6771/include
ccflags-y += -I$(srctree)/drivers/misc/mediatek/include/mt-plat/mt6771/include/mach
