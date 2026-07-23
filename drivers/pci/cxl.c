// SPDX-License-Identifier: GPL-2.0+
/*
 * Read-only CXL PCI capability discovery
 */

#include <cxl.h>
#include <compiler.h>
#include <errno.h>

int cxl_find_dvsec(const struct cxl_cfg_reader *reader, u16 vendor, u16 id,
		   struct cxl_dvsec *result)
{
	ulong visited[BITS_TO_LONGS(PCI_CFG_SPACE_EXP_SIZE / 4)] = {};
	uint position = PCI_CFG_SPACE_SIZE;
	uint hops = 0;

	if (!reader || !reader->read || !result)
		return -EINVAL;

	while (position) {
		u32 header;
		u32 header1;
		u32 header2;
		uint next;
		int ret;

		if (position < PCI_CFG_SPACE_SIZE ||
		    position > PCI_CFG_SPACE_EXP_SIZE - sizeof(header) ||
		    (position & 3) || hops++ >= 960)
			return -EINVAL;
		if (test_and_set_bit(position / 4, visited))
			return -ELOOP;

		ret = reader->read(reader->ctx, position, &header,
				   sizeof(header));
		if (ret)
			return ret;
		header = le32_to_cpu(header);
		if (!header || header == 0xffffffff)
			return -ENOENT;

		next = PCI_EXT_CAP_NEXT(header);
		if (PCI_EXT_CAP_ID(header) == PCI_EXT_CAP_ID_DVSEC) {
			ret = reader->read(reader->ctx,
					   position + PCI_DVSEC_HEADER1,
					   &header1, sizeof(header1));
			if (ret)
				return ret;
			ret = reader->read(reader->ctx,
					   position + PCI_DVSEC_HEADER2,
					   &header2, sizeof(header2));
			if (ret)
				return ret;
			header1 = le32_to_cpu(header1);
			header2 = le32_to_cpu(header2);
			if (PCI_DVSEC_HEADER1_LEN(header1) < 12 ||
			    position + PCI_DVSEC_HEADER1_LEN(header1) >
			    PCI_CFG_SPACE_EXP_SIZE)
				return -EBADMSG;
			if (PCI_DVSEC_HEADER1_VID(header1) == vendor &&
			    PCI_DVSEC_HEADER2_ID(header2) == id) {
				*result = (struct cxl_dvsec) {
					.offset = position,
					.vendor = vendor,
					.id = id,
					.revision =
						PCI_DVSEC_HEADER1_REV(header1),
					.length =
						PCI_DVSEC_HEADER1_LEN(header1),
				};
				return 0;
			}
		}
		position = next;
	}

	return -ENOENT;
}

const char *cxl_type_name(enum cxl_device_type type)
{
	switch (type) {
	case CXL_DEVICE_TYPE2:
		return "Type 2";
	case CXL_DEVICE_TYPE3:
		return "Type 3";
	default:
		return "Unknown";
	}
}
