/* HakiOS port: the Exynos 9820's addresses the USB driver uses (platform/s10/kernel/b2l_soc.h of the ios-27 branch) */
#ifndef _B2L_SOC_H_
#define _B2L_SOC_H_
#define B2L_SOC_PMU_PA              0x15860000ULL   /* PMU: power domains, PHY control */
#define B2L_SOC_CMU_FSYS0A_PA       0x10A00000ULL   /* clock unit of the USB 3.1 DRD */
#define B2L_SOC_USB_PHY_PA          0x10B00000ULL   /* USB PHY control (usbcon) */
#define B2L_SOC_USB_DWC3_PA         0x10C00000ULL   /* USB DWC3 controller */
#endif
