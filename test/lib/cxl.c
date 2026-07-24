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

static void cxl_test_add_regloc(struct cxl_test_cfg *cfg, u16 length)
{
	cxl_test_add_dvsec(cfg, 0x100, 0, PCI_VENDOR_ID_CXL,
			   CXL_DVSEC_REG_LOCATOR, length);
}

static void cxl_test_add_regloc_entry(struct cxl_test_cfg *cfg, uint offset,
				      u8 bir, u8 rbi, u64 reg_offset)
{
	put_unaligned_le32(bir | (rbi << 8) |
			   (reg_offset & GENMASK(31, 16)),
			   &cfg->data[offset]);
	put_unaligned_le32(reg_offset >> 32, &cfg->data[offset + 4]);
}

static int lib_test_cxl_regloc(struct unit_test_state *uts)
{
	struct cxl_test_cfg cfg = {};
	struct cxl_cfg_reader reader = {
		.ctx = &cfg,
		.read = cxl_test_cfg_read,
	};
	struct cxl_regloc entries[2];
	size_t count;

	cxl_test_add_regloc(&cfg, 0x1c);
	cxl_test_add_regloc_entry(&cfg, 0x10c, 0,
				  CXL_REGLOC_RBI_COMPONENT, 0x10000);
	cxl_test_add_regloc_entry(&cfg, 0x114, 2,
				  CXL_REGLOC_RBI_MEMDEV, 0x20000);

	ut_assertok(cxl_parse_regloc(&reader, entries, ARRAY_SIZE(entries),
				     &count));
	ut_asserteq(2, count);
	ut_asserteq(0, entries[0].bir);
	ut_asserteq(CXL_REGLOC_RBI_COMPONENT, entries[0].rbi);
	ut_asserteq_64(0x10000, entries[0].offset);
	ut_asserteq(2, entries[1].bir);
	ut_asserteq(CXL_REGLOC_RBI_MEMDEV, entries[1].rbi);
	ut_asserteq_64(0x20000, entries[1].offset);

	return 0;
}

LIB_TEST(lib_test_cxl_regloc, 0);

static int lib_test_cxl_regloc_bad_bir(struct unit_test_state *uts)
{
	struct cxl_test_cfg cfg = {};
	struct cxl_cfg_reader reader = {
		.ctx = &cfg,
		.read = cxl_test_cfg_read,
	};
	struct cxl_regloc entry;
	size_t count;

	cxl_test_add_regloc(&cfg, 0x14);
	cxl_test_add_regloc_entry(&cfg, 0x10c, 6,
				  CXL_REGLOC_RBI_COMPONENT, 0);
	ut_asserteq(-EINVAL,
		    cxl_parse_regloc(&reader, &entry, 1, &count));

	return 0;
}

LIB_TEST(lib_test_cxl_regloc_bad_bir, 0);

static int lib_test_cxl_regloc_bad_payload(struct unit_test_state *uts)
{
	struct cxl_test_cfg cfg = {};
	struct cxl_cfg_reader reader = {
		.ctx = &cfg,
		.read = cxl_test_cfg_read,
	};
	struct cxl_regloc entry;
	size_t count;

	cxl_test_add_regloc(&cfg, 0x15);
	ut_asserteq(-EBADMSG,
		    cxl_parse_regloc(&reader, &entry, 1, &count));

	return 0;
}

LIB_TEST(lib_test_cxl_regloc_bad_payload, 0);

static int lib_test_cxl_regloc_capacity(struct unit_test_state *uts)
{
	struct cxl_test_cfg cfg = {};
	struct cxl_cfg_reader reader = {
		.ctx = &cfg,
		.read = cxl_test_cfg_read,
	};
	struct cxl_regloc entry;
	size_t count;

	cxl_test_add_regloc(&cfg, 0x1c);
	cxl_test_add_regloc_entry(&cfg, 0x10c, 0,
				  CXL_REGLOC_RBI_COMPONENT, 0);
	cxl_test_add_regloc_entry(&cfg, 0x114, 2,
				  CXL_REGLOC_RBI_MEMDEV, 0);
	ut_asserteq(-ENOSPC,
		    cxl_parse_regloc(&reader, &entry, 1, &count));

	return 0;
}

LIB_TEST(lib_test_cxl_regloc_capacity, 0);

static int lib_test_cxl_regloc_duplicate_component(struct unit_test_state *uts)
{
	struct cxl_test_cfg cfg = {};
	struct cxl_cfg_reader reader = {
		.ctx = &cfg,
		.read = cxl_test_cfg_read,
	};
	struct cxl_regloc entries[2];
	size_t count;

	cxl_test_add_regloc(&cfg, 0x1c);
	cxl_test_add_regloc_entry(&cfg, 0x10c, 0,
				  CXL_REGLOC_RBI_COMPONENT, 0);
	cxl_test_add_regloc_entry(&cfg, 0x114, 2,
				  CXL_REGLOC_RBI_COMPONENT, 0);
	ut_asserteq(-EEXIST,
		    cxl_parse_regloc(&reader, entries, ARRAY_SIZE(entries),
				     &count));

	return 0;
}

LIB_TEST(lib_test_cxl_regloc_duplicate_component, 0);

static int lib_test_cxl_regloc_wrapping_component(struct unit_test_state *uts)
{
	struct cxl_test_cfg cfg = {};
	struct cxl_cfg_reader reader = {
		.ctx = &cfg,
		.read = cxl_test_cfg_read,
	};
	struct cxl_regloc entry;
	size_t count;

	cxl_test_add_regloc(&cfg, 0x14);
	cxl_test_add_regloc_entry(&cfg, 0x10c, 0,
				  CXL_REGLOC_RBI_COMPONENT,
				  0xffffffffffff0000ULL);
	ut_asserteq(-ERANGE,
		    cxl_parse_regloc(&reader, &entry, 1, &count));

	return 0;
}

LIB_TEST(lib_test_cxl_regloc_wrapping_component, 0);

static int lib_test_cxl_range_fits(struct unit_test_state *uts)
{
	ut_assert(cxl_range_fits(0, SZ_64K, SZ_64K));
	ut_assert(cxl_range_fits(SZ_64K, 1, SZ_128K));
	ut_assert(!cxl_range_fits(1, SZ_64K, SZ_64K));
	ut_assert(!cxl_range_fits(SZ_128K, 1, SZ_64K));
	ut_assert(!cxl_range_fits(0, 0, SZ_64K));
	ut_assert(!cxl_range_fits(U64_MAX, 2, U64_MAX));

	return 0;
}

LIB_TEST(lib_test_cxl_range_fits, 0);

static int lib_test_cxl_cm_cap_pointer(struct unit_test_state *uts)
{
	/* QEMU encodes an HDM capability at byte offset 0x80. */
	ut_asserteq(0x80, CXL_CM_CAP_PTR(0x08030005));

	return 0;
}

LIB_TEST(lib_test_cxl_cm_cap_pointer, 0);

static int lib_test_cxl_dvsec_mem_capacity(struct unit_test_state *uts)
{
	struct cxl_test_cfg cfg = {};
	struct cxl_cfg_reader reader = {
		.ctx = &cfg,
		.read = cxl_test_cfg_read,
	};
	struct cxl_dvsec dvsec = {
		.offset = 0x100,
		.length = 0x38,
	};
	u64 capacity;

	put_unaligned_le32(0, &cfg.data[0x118]);
	put_unaligned_le32(0x10000003, &cfg.data[0x11c]);
	put_unaligned_le32(1, &cfg.data[0x128]);
	put_unaligned_le32(0x20000003, &cfg.data[0x12c]);

	ut_assertok(cxl_dvsec_mem_capacity(&reader, &dvsec, &capacity));
	ut_asserteq_64(0x120000000ULL, capacity);

	dvsec.length = 0x1f;
	ut_asserteq(-EBADMSG,
		    cxl_dvsec_mem_capacity(&reader, &dvsec, &capacity));

	return 0;
}

LIB_TEST(lib_test_cxl_dvsec_mem_capacity, 0);

static int lib_test_cxl_hdm_decoder_config(struct unit_test_state *uts)
{
	struct cxl_hdm_decoder_config config;

	ut_assertok(cxl_hdm_build_decoder_config(0x1000000000ULL, 0x10000000,
						 1, true, false, &config));
	ut_asserteq(0, config.base_lo);
	ut_asserteq(0x10, config.base_hi);
	ut_asserteq(0x10000000, config.size_lo);
	ut_asserteq(0, config.size_hi);
	ut_asserteq(CXL_HDM_DECODER_CTRL_COMMIT |
		    CXL_HDM_DECODER_CTRL_HOSTONLY, config.ctrl);
	ut_asserteq(1, config.target_list_lo);
	ut_asserteq(-EINVAL,
		    cxl_hdm_build_decoder_config(0x1000000001ULL, 0x10000000,
						 0, false, false, &config));
	ut_asserteq(-EINVAL,
		    cxl_hdm_build_decoder_config(0x1000000000ULL, 0x08000000,
						 0, false, false, &config));

	return 0;
}

LIB_TEST(lib_test_cxl_hdm_decoder_config, 0);
