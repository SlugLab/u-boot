// SPDX-License-Identifier: GPL-2.0+
/*
 * Tests for bounded CXL PCI capability parsing
 */

#include <cxl.h>
#include <errno.h>
#include <pci.h>
#include <test/lib.h>
#include <test/test.h>
#include <test/ut.h>
#include <asm/unaligned.h>

struct cxl_test_cfg {
	u8 data[PCI_CFG_SPACE_EXP_SIZE];
};

static int cxl_test_cfg_read(void *ctx, uint offset, void *value, size_t size)
{
	struct cxl_test_cfg *cfg = ctx;

	if (offset + size > sizeof(cfg->data))
		return -ERANGE;
	memcpy(value, cfg->data + offset, size);

	return 0;
}

static void cxl_test_add_dvsec(struct cxl_test_cfg *cfg, uint offset,
			      uint next, u16 vendor, u16 id, u16 length)
{
	put_unaligned_le32(PCI_EXT_CAP_ID_DVSEC | (1 << 16) |
			   ((next & 0xffc) << 20), &cfg->data[offset]);
	put_unaligned_le32(vendor | (1 << 16) | (length << 20),
			   &cfg->data[offset + PCI_DVSEC_HEADER1]);
	put_unaligned_le32(id, &cfg->data[offset + PCI_DVSEC_HEADER2]);
}

static int lib_test_cxl_find_dvsec(struct unit_test_state *uts)
{
	struct cxl_test_cfg cfg = {};
	struct cxl_cfg_reader reader = {
		.ctx = &cfg,
		.read = cxl_test_cfg_read,
	};
	struct cxl_dvsec dvsec;

	cxl_test_add_dvsec(&cfg, 0x100, 0, PCI_VENDOR_ID_CXL,
			   CXL_DVSEC_PCIE_DEVICE, 0x20);
	ut_assertok(cxl_find_dvsec(&reader, PCI_VENDOR_ID_CXL,
				  CXL_DVSEC_PCIE_DEVICE, &dvsec));
	ut_asserteq(0x100, dvsec.offset);
	ut_asserteq(1, dvsec.revision);
	ut_asserteq(0x20, dvsec.length);

	return 0;
}
LIB_TEST(lib_test_cxl_find_dvsec, 0);

static int lib_test_cxl_dvsec_loop(struct unit_test_state *uts)
{
	struct cxl_test_cfg cfg = {};
	struct cxl_cfg_reader reader = {
		.ctx = &cfg,
		.read = cxl_test_cfg_read,
	};
	struct cxl_dvsec dvsec;

	cxl_test_add_dvsec(&cfg, 0x100, 0x100, 0xffff, 0xffff, 0x0c);
	ut_asserteq(-ELOOP,
		    cxl_find_dvsec(&reader, PCI_VENDOR_ID_CXL,
				   CXL_DVSEC_PCIE_DEVICE, &dvsec));

	return 0;
}
LIB_TEST(lib_test_cxl_dvsec_loop, 0);

static int lib_test_cxl_dvsec_bad_next(struct unit_test_state *uts)
{
	struct cxl_test_cfg cfg = {};
	struct cxl_cfg_reader reader = {
		.ctx = &cfg,
		.read = cxl_test_cfg_read,
	};
	struct cxl_dvsec dvsec;

	cxl_test_add_dvsec(&cfg, 0x100, 0xfc, 0xffff, 0xffff, 0x0c);
	ut_asserteq(-EINVAL,
		    cxl_find_dvsec(&reader, PCI_VENDOR_ID_CXL,
				   CXL_DVSEC_PCIE_DEVICE, &dvsec));

	return 0;
}
LIB_TEST(lib_test_cxl_dvsec_bad_next, 0);

static int lib_test_cxl_dvsec_bad_length(struct unit_test_state *uts)
{
	struct cxl_test_cfg cfg = {};
	struct cxl_cfg_reader reader = {
		.ctx = &cfg,
		.read = cxl_test_cfg_read,
	};
	struct cxl_dvsec dvsec;

	cxl_test_add_dvsec(&cfg, 0x100, 0, PCI_VENDOR_ID_CXL,
			   CXL_DVSEC_PCIE_DEVICE, 8);
	ut_asserteq(-EBADMSG,
		    cxl_find_dvsec(&reader, PCI_VENDOR_ID_CXL,
				   CXL_DVSEC_PCIE_DEVICE, &dvsec));

	memset(&cfg, 0, sizeof(cfg));
	cxl_test_add_dvsec(&cfg, 0xf00, 0, PCI_VENDOR_ID_CXL,
			   CXL_DVSEC_PCIE_DEVICE, 0x200);
	put_unaligned_le32(PCI_EXT_CAP_ID_DVSEC | (1 << 16) |
			   (0xf00 << 20), &cfg.data[0x100]);
	ut_asserteq(-EBADMSG,
		    cxl_find_dvsec(&reader, PCI_VENDOR_ID_CXL,
				   CXL_DVSEC_PCIE_DEVICE, &dvsec));

	return 0;
}
LIB_TEST(lib_test_cxl_dvsec_bad_length, 0);
