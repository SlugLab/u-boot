// SPDX-License-Identifier: GPL-2.0+
/*
 * Read-only CXL PCI capability discovery
 */

#include <cxl.h>
#include <compiler.h>
#include <dm.h>
#include <errno.h>
#include <string.h>
#include <asm/io.h>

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

int cxl_parse_regloc(const struct cxl_cfg_reader *reader,
		     struct cxl_regloc *entries, size_t capacity, size_t *count)
{
	struct cxl_dvsec dvsec;
	bool component_seen = false;
	size_t parsed = 0;
	uint position;
	int ret;

	if (!reader || !reader->read || !count || (!entries && capacity))
		return -EINVAL;
	*count = 0;

	ret = cxl_find_dvsec(reader, PCI_VENDOR_ID_CXL,
			     CXL_DVSEC_REG_LOCATOR, &dvsec);
	if (ret)
		return ret;
	if ((dvsec.length - CXL_DVSEC_REG_LOCATOR_BLOCK1_OFFSET) % 8)
		return -EBADMSG;

	for (position = dvsec.offset + CXL_DVSEC_REG_LOCATOR_BLOCK1_OFFSET;
	     position < dvsec.offset + dvsec.length; position += 8) {
		struct cxl_regloc entry;
		u32 lo;
		u32 hi;

		ret = reader->read(reader->ctx, position, &lo, sizeof(lo));
		if (ret)
			return ret;
		ret = reader->read(reader->ctx, position + sizeof(lo), &hi,
				   sizeof(hi));
		if (ret)
			return ret;
		lo = le32_to_cpu(lo);
		hi = le32_to_cpu(hi);

		entry.bir = CXL_REGLOC_BIR(lo);
		entry.rbi = CXL_REGLOC_RBI(lo);
		entry.offset = ((u64)hi << 32) | CXL_REGLOC_OFF_LOW(lo);
		if (entry.rbi == CXL_REGLOC_RBI_EMPTY)
			continue;
		if (entry.bir > 5)
			return -EINVAL;
		if (entry.rbi == CXL_REGLOC_RBI_COMPONENT &&
		    entry.offset > U64_MAX - CXL_COMPONENT_REG_BLOCK_SIZE)
			return -ERANGE;
		if (entry.rbi == CXL_REGLOC_RBI_COMPONENT) {
			if (component_seen)
				return -EEXIST;
			component_seen = true;
		}
		if (parsed == capacity)
			return -ENOSPC;
		entries[parsed++] = entry;
	}

	*count = parsed;

	return 0;
}

static int cxl_pci_cfg_read(void *ctx, uint offset, void *value, size_t size)
{
	struct udevice *dev = ctx;
	int ret;

	switch (size) {
	case sizeof(u8): {
		u8 data;

		ret = dm_pci_read_config8(dev, offset, &data);
		if (!ret)
			memcpy(value, &data, sizeof(data));
		break;
	}
	case sizeof(u16): {
		u16 data;

		ret = dm_pci_read_config16(dev, offset, &data);
		if (!ret) {
			data = cpu_to_le16(data);
			memcpy(value, &data, sizeof(data));
		}
		break;
	}
	case sizeof(u32): {
		u32 data;

		ret = dm_pci_read_config32(dev, offset, &data);
		if (!ret) {
			data = cpu_to_le32(data);
			memcpy(value, &data, sizeof(data));
		}
		break;
	}
	default:
		return -EINVAL;
	}

	return ret;
}

static int cxl_bar_base(struct udevice *dev, u8 bir, u64 *base)
{
	u32 lo;
	u32 hi = 0;
	int ret;

	if (!base || bir > 5)
		return -EINVAL;
	ret = dm_pci_read_config32(dev, PCI_BASE_ADDRESS_0 + bir * 4, &lo);
	if (ret)
		return ret;
	if (!lo || lo == 0xffffffff || (lo & PCI_BASE_ADDRESS_SPACE_IO))
		return -ENXIO;
	if ((lo & PCI_BASE_ADDRESS_MEM_TYPE_MASK) ==
	    PCI_BASE_ADDRESS_MEM_TYPE_64) {
		if (bir == 5)
			return -EINVAL;
		ret = dm_pci_read_config32(dev,
					   PCI_BASE_ADDRESS_0 + (bir + 1) * 4,
					   &hi);
		if (ret)
			return ret;
	}

	*base = ((u64)hi << 32) | (lo & PCI_BASE_ADDRESS_MEM_MASK);

	return *base ? 0 : -ENXIO;
}

static int cxl_map_component(struct udevice *dev,
			     const struct cxl_regloc *component,
			     void **mapped, phys_addr_t *physical)
{
	u64 bar;
	u64 bus_addr;
	void *ptr;
	int ret;

	ret = cxl_bar_base(dev, component->bir, &bar);
	if (ret)
		return ret;
	if (component->offset > U64_MAX - bar ||
	    component->offset > SIZE_MAX - CXL_COMPONENT_REG_BLOCK_SIZE)
		return -ERANGE;
	bus_addr = bar + component->offset;
	ptr = dm_pci_map_bar(dev, PCI_BASE_ADDRESS_0 + component->bir * 4,
			     component->offset, CXL_COMPONENT_REG_BLOCK_SIZE,
			     PCI_REGION_TYPE, PCI_REGION_MEM);
	if (!ptr)
		return -ERANGE;

	*physical = dm_pci_bus_to_phys(dev, bus_addr,
				       CXL_COMPONENT_REG_BLOCK_SIZE,
				       PCI_REGION_TYPE, PCI_REGION_MEM);
	if (!*physical)
		return -ERANGE;
	*mapped = ptr;

	return 0;
}

static int cxl_regloc_physical(struct udevice *dev,
			       const struct cxl_regloc *regloc,
			       phys_addr_t *physical)
{
	u64 bar;
	u64 bus_addr;
	int ret;

	ret = cxl_bar_base(dev, regloc->bir, &bar);
	if (ret)
		return ret;
	if (regloc->offset > U64_MAX - bar)
		return -ERANGE;
	bus_addr = bar + regloc->offset;
	*physical = dm_pci_bus_to_phys(dev, bus_addr, 1, PCI_REGION_TYPE,
				       PCI_REGION_MEM);

	return *physical ? 0 : -ERANGE;
}

static int cxl_read_hdm(void *component, struct cxl_device_info *info)
{
	u8 *cm = (u8 *)component + CXL_CM_OFFSET;
	u32 cap_array;
	uint cap_count;
	uint index;
	bool found = false;

	cap_array = readl(cm);
	if (CXL_CM_CAP_HDR_ID(cap_array) != CXL_CM_CAP_HDR_EXPECTED_ID)
		return -ENODEV;
	cap_count = CXL_CM_CAP_HDR_COUNT(cap_array);

	for (index = 1; index <= cap_count; index++) {
		u32 header = readl(cm + index * sizeof(header));
		u32 offset;
		u8 *hdm;

		if (CXL_CM_CAP_ID(header) != CXL_CM_CAP_ID_HDM)
			continue;
		if (found)
			return -EEXIST;
		offset = CXL_CM_CAP_PTR(header);
		if (offset > CXL_CM_REGION_SIZE -
		    (CXL_HDM_DECODER_CTRL_OFFSET + sizeof(u32)))
			return -ERANGE;
		hdm = cm + offset;
		info->hdm_cap = readl(hdm + CXL_HDM_DECODER_CAP_OFFSET);
		info->hdm_ctrl = readl(hdm + CXL_HDM_DECODER_CTRL_OFFSET);
		info->hdm_decoder_count =
			CXL_HDM_DECODER_COUNT(info->hdm_cap);
		if (info->hdm_decoder_count > CXL_MAX_HDM_DECODERS)
			return -EOVERFLOW;
		for (uint decoder = 0;
		     decoder < info->hdm_decoder_count; decoder++) {
			u32 base_lo;
			u32 base_hi;
			u32 size_lo;
			u32 size_hi;

			if (offset + CXL_HDM_DECODER0_CTRL(decoder) +
			    sizeof(u32) > CXL_CM_REGION_SIZE)
				return -ERANGE;
			base_lo = readl(hdm +
					CXL_HDM_DECODER0_BASE_LO(decoder));
			base_hi = readl(hdm +
					CXL_HDM_DECODER0_BASE_HI(decoder));
			size_lo = readl(hdm +
					CXL_HDM_DECODER0_SIZE_LO(decoder));
			size_hi = readl(hdm +
					CXL_HDM_DECODER0_SIZE_HI(decoder));
			info->hdm[decoder].base =
				((u64)base_hi << 32) | base_lo;
			info->hdm[decoder].size =
				((u64)size_hi << 32) | size_lo;
			info->hdm[decoder].ctrl =
				readl(hdm + CXL_HDM_DECODER0_CTRL(decoder));
		}
		found = true;
	}

	return found ? 0 : -ENOENT;
}

int cxl_probe_device(struct udevice *dev, struct cxl_device_info *info)
{
	struct cxl_cfg_reader reader = {
		.ctx = dev,
		.read = cxl_pci_cfg_read,
	};
	void *component_regs;
	u32 class_rev;
	size_t index;
	int ret;

	if (!dev || !info)
		return -EINVAL;
	memset(info, 0, sizeof(*info));
	info->bdf = dm_pci_get_bdf(dev);

	ret = dm_pci_read_config16(dev, PCI_VENDOR_ID, &info->vendor);
	if (ret)
		return ret;
	ret = dm_pci_read_config16(dev, PCI_DEVICE_ID, &info->device);
	if (ret)
		return ret;
	ret = dm_pci_read_config32(dev, PCI_CLASS_REVISION, &class_rev);
	if (ret)
		return ret;
	info->class_code = class_rev >> 8;

	ret = cxl_find_dvsec(&reader, PCI_VENDOR_ID_CXL,
			     CXL_DVSEC_PCIE_DEVICE, &info->device_dvsec);
	if (ret)
		return ret;
	ret = dm_pci_read_config16(dev,
				   info->device_dvsec.offset +
				   CXL_DVSEC_CAP_OFFSET,
				   &info->device_cap);
	if (ret)
		return ret;

	if ((info->device_cap & CXL_DVSEC_CACHE_CAPABLE) &&
	    (info->device_cap & CXL_DVSEC_MEM_CAPABLE))
		info->type = CXL_DEVICE_TYPE2;
	else if (!(info->device_cap & CXL_DVSEC_CACHE_CAPABLE) &&
		 (info->device_cap & CXL_DVSEC_MEM_CAPABLE))
		info->type = CXL_DEVICE_TYPE3;

	ret = cxl_parse_regloc(&reader, info->regloc,
			       ARRAY_SIZE(info->regloc), &info->regloc_count);
	if (ret)
		return ret;
	for (index = 0; index < info->regloc_count; index++) {
		switch (info->regloc[index].rbi) {
		case CXL_REGLOC_RBI_COMPONENT:
			info->component = info->regloc[index];
			break;
		case CXL_REGLOC_RBI_MEMDEV:
			info->device_regs = info->regloc[index];
			break;
		default:
			break;
		}
	}
	if (info->component.rbi != CXL_REGLOC_RBI_COMPONENT)
		return -ENODEV;

	ret = cxl_map_component(dev, &info->component, &component_regs,
				&info->component_base);
	if (ret)
		return ret;
	if (info->device_regs.rbi == CXL_REGLOC_RBI_MEMDEV) {
		ret = cxl_regloc_physical(dev, &info->device_regs,
					  &info->device_base);
		if (ret)
			return ret;
	}
	ret = cxl_read_hdm(component_regs, info);
	if (ret)
		return ret;

	if (info->type != CXL_DEVICE_UNKNOWN &&
	    info->class_code >> 8 != 0x0502)
		return -EUCLEAN;

	return 0;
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
