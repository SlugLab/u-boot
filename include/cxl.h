/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * CXL PCI capability discovery and firmware HDM decoder setup
 */

#ifndef __CXL_H
#define __CXL_H

#include <linux/bitops.h>
#include <linux/sizes.h>
#include <linux/types.h>
#include <pci.h>

#define PCI_EXT_CAP_ID_DVSEC			0x23
#define PCI_VENDOR_ID_CXL			0x1e98
#define PCI_DVSEC_HEADER1			0x4
#define PCI_DVSEC_HEADER2			0x8
#define PCI_DVSEC_HEADER1_VID(v)		((v) & 0xffff)
#define PCI_DVSEC_HEADER1_REV(v)		(((v) >> 16) & 0xf)
#define PCI_DVSEC_HEADER1_LEN(v)		(((v) >> 20) & 0xfff)
#define PCI_DVSEC_HEADER2_ID(v)			((v) & 0xffff)
#define CXL_DVSEC_PCIE_DEVICE			0
#define CXL_DVSEC_REG_LOCATOR			8
#define CXL_DVSEC_CAP_OFFSET			0x0a
#define CXL_DVSEC_CACHE_CAPABLE			BIT(0)
#define CXL_DVSEC_IO_CAPABLE			BIT(1)
#define CXL_DVSEC_MEM_CAPABLE			BIT(2)
#define CXL_DVSEC_RANGE_SIZE_HIGH(i)		(0x18 + (i) * 0x10)
#define CXL_DVSEC_RANGE_SIZE_LOW(i)		(0x1c + (i) * 0x10)
#define CXL_DVSEC_MEM_INFO_VALID		BIT(0)
#define CXL_DVSEC_MEM_SIZE_LOW_MASK		GENMASK(31, 28)
#define CXL_DVSEC_RANGE_MAX			2
#define CXL_DVSEC_REG_LOCATOR_BLOCK1_OFFSET	0x0c
#define CXL_REGLOC_BIR(v)			((v) & GENMASK(2, 0))
#define CXL_REGLOC_RBI(v)			(((v) >> 8) & 0xff)
#define CXL_REGLOC_OFF_LOW(v)			((v) & GENMASK(31, 16))
#define CXL_REGLOC_RBI_EMPTY			0
#define CXL_REGLOC_RBI_COMPONENT		1
#define CXL_REGLOC_RBI_MEMDEV			3
#define CXL_COMPONENT_REG_BLOCK_SIZE		0x10000
#define CXL_CM_OFFSET				0x1000
#define CXL_CM_REGION_SIZE			0x1000
#define CXL_CM_CAP_HDR_ID(v)			((v) & GENMASK(15, 0))
#define CXL_CM_CAP_HDR_EXPECTED_ID		1
#define CXL_CM_CAP_HDR_COUNT(v)			(((v) >> 24) & 0xff)
#define CXL_CM_CAP_ID(v)			((v) & GENMASK(15, 0))
#define CXL_CM_CAP_PTR(v)			(((v) & GENMASK(31, 20)) >> 20)
#define CXL_CM_CAP_ID_HDM			5
#define CXL_HDM_DECODER_CAP_OFFSET		0
#define CXL_HDM_DECODER_CTRL_OFFSET		4
#define CXL_HDM_DECODER0_BASE_LO(i)		(0x10 + 0x20 * (i))
#define CXL_HDM_DECODER0_BASE_HI(i)		(0x14 + 0x20 * (i))
#define CXL_HDM_DECODER0_SIZE_LO(i)		(0x18 + 0x20 * (i))
#define CXL_HDM_DECODER0_SIZE_HI(i)		(0x1c + 0x20 * (i))
#define CXL_HDM_DECODER0_CTRL(i)		(0x20 + 0x20 * (i))
#define CXL_HDM_DECODER0_TARGET_LIST_LO(i)	(0x24 + 0x20 * (i))
#define CXL_HDM_DECODER_GLOBAL_ENABLE		BIT(1)
#define CXL_HDM_DECODER_CTRL_COMMIT		BIT(9)
#define CXL_HDM_DECODER_CTRL_COMMITTED		BIT(10)
#define CXL_HDM_DECODER_CTRL_COMMIT_ERROR	BIT(11)
#define CXL_HDM_DECODER_CTRL_HOSTONLY		BIT(12)
#define CXL_HDM_DECODER_CTRL_BI			BIT(13)
#define CXL_HDM_DECODER_MIN_ALIGN		SZ_256M
#define CXL_MAX_REGLOC_ENTRIES			8
#define CXL_MAX_HDM_DECODERS			10
#define CXL_QEMU_MAX_FMWS			2
#define CXL_HDM_DECODER_COUNT(v) \
	(((v) & GENMASK(3, 0)) ? (((v) & GENMASK(3, 0)) * 2) : 1)

enum cxl_device_type {
	CXL_DEVICE_UNKNOWN,
	CXL_DEVICE_TYPE2,
	CXL_DEVICE_TYPE3,
};

struct cxl_cfg_reader {
	void *ctx;
	int (*read)(void *ctx, uint offset, void *value, size_t size);
};

struct cxl_dvsec {
	uint offset;
	u16 vendor;
	u16 id;
	u8 revision;
	u16 length;
};

struct cxl_regloc {
	u8 bir;
	u8 rbi;
	u64 offset;
};

struct cxl_hdm_decoder_info {
	u64 base;
	u64 size;
	u32 ctrl;
};

struct cxl_hdm_decoder_config {
	u32 base_lo;
	u32 base_hi;
	u32 size_lo;
	u32 size_hi;
	u32 ctrl;
	u32 target_list_lo;
};

struct cxl_qemu_fmw {
	u64 base;
	u64 size;
};

struct cxl_qemu_bridge_info {
	u8 bus;
	u8 fmw_count;
	u64 component_base;
	u64 component_size;
	struct cxl_qemu_fmw fmw[CXL_QEMU_MAX_FMWS];
};

struct cxl_device_info {
	pci_dev_t bdf;
	u16 vendor;
	u16 device;
	u32 class_code;
	u16 device_cap;
	enum cxl_device_type type;
	struct cxl_dvsec device_dvsec;
	struct cxl_regloc component;
	struct cxl_regloc device_regs;
	struct cxl_regloc regloc[CXL_MAX_REGLOC_ENTRIES];
	size_t regloc_count;
	phys_addr_t component_base;
	phys_addr_t device_base;
	u64 mem_capacity;
	u8 hdm_decoder_count;
	u32 hdm_cap;
	u32 hdm_ctrl;
	struct cxl_hdm_decoder_info hdm[CXL_MAX_HDM_DECODERS];
};

struct udevice;

int cxl_find_dvsec(const struct cxl_cfg_reader *reader, u16 vendor, u16 id,
		   struct cxl_dvsec *result);
int cxl_parse_regloc(const struct cxl_cfg_reader *reader,
		     struct cxl_regloc *entries, size_t capacity, size_t *count);
int cxl_dvsec_mem_capacity(const struct cxl_cfg_reader *reader,
			   const struct cxl_dvsec *dvsec, u64 *capacity);
int cxl_hdm_build_decoder_config(u64 base, u64 size, u8 target,
				 bool hostonly, bool bi,
				 struct cxl_hdm_decoder_config *config);
int cxl_hdm_program_decoder(void *component, size_t component_size,
			    uint decoder,
			    const struct cxl_hdm_decoder_config *config);
bool cxl_range_fits(u64 offset, u64 length, u64 aperture_size);
int cxl_probe_device(struct udevice *dev, struct cxl_device_info *info);
int cxl_qemu_bridge_info(struct udevice *dev,
			 struct cxl_qemu_bridge_info *info);
const char *cxl_type_name(enum cxl_device_type type);

#endif /* __CXL_H */
