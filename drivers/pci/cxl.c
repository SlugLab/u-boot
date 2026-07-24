// SPDX-License-Identifier: GPL-2.0+
/*
 * CXL PCI capability discovery and firmware HDM decoder setup
 */

#include <cxl.h>
#include <compiler.h>
#include <dm.h>
#include <errno.h>
#include <string.h>
#include <asm/io.h>
#include <linux/delay.h>
#include <linux/log2.h>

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

int cxl_dvsec_mem_capacity(const struct cxl_cfg_reader *reader,
			   const struct cxl_dvsec *dvsec, u64 *capacity)
{
	u64 largest = 0;
	uint end;
	int index;

	if (!reader || !reader->read || !dvsec || !capacity)
		return -EINVAL;
	if (dvsec->length < CXL_DVSEC_RANGE_SIZE_LOW(0) + sizeof(u32))
		return -EBADMSG;
	end = dvsec->offset + dvsec->length;

	for (index = 0; index < CXL_DVSEC_RANGE_MAX; index++) {
		u32 high;
		u32 low;
		u64 size;
		int ret;

		if (dvsec->offset + CXL_DVSEC_RANGE_SIZE_LOW(index) +
		    sizeof(low) > end)
			break;
		ret = reader->read(reader->ctx,
				   dvsec->offset +
				   CXL_DVSEC_RANGE_SIZE_HIGH(index),
				   &high, sizeof(high));
		if (ret)
			return ret;
		ret = reader->read(reader->ctx,
				   dvsec->offset +
				   CXL_DVSEC_RANGE_SIZE_LOW(index),
				   &low, sizeof(low));
		if (ret)
			return ret;
		high = le32_to_cpu(high);
		low = le32_to_cpu(low);
		if (!(low & CXL_DVSEC_MEM_INFO_VALID))
			continue;
		size = ((u64)high << 32) |
		       (low & CXL_DVSEC_MEM_SIZE_LOW_MASK);
		largest = max(largest, size);
	}

	if (!largest)
		return -ENODEV;
	*capacity = largest;

	return 0;
}

int cxl_hdm_build_decoder_config(u64 base, u64 size, u8 target,
				 bool hostonly, bool bi,
				 struct cxl_hdm_decoder_config *config)
{
	if (!config || !size || target > 7 ||
	    !IS_ALIGNED(base, CXL_HDM_DECODER_MIN_ALIGN) ||
	    !IS_ALIGNED(size, CXL_HDM_DECODER_MIN_ALIGN))
		return -EINVAL;

	*config = (struct cxl_hdm_decoder_config) {
		.base_lo = lower_32_bits(base),
		.base_hi = upper_32_bits(base),
		.size_lo = lower_32_bits(size),
		.size_hi = upper_32_bits(size),
		.ctrl = CXL_HDM_DECODER_CTRL_COMMIT |
			(hostonly ? CXL_HDM_DECODER_CTRL_HOSTONLY : 0) |
			(bi ? CXL_HDM_DECODER_CTRL_BI : 0),
		.target_list_lo = target,
	};

	return 0;
}

static int cxl_find_hdm(void *component, size_t component_size,
			u8 **hdm, uint *decoder_count)
{
	u8 *cm = (u8 *)component + CXL_CM_OFFSET;
	u32 cap_array;
	uint cap_count;
	uint index;

	if (!component || component_size < CXL_COMPONENT_REG_BLOCK_SIZE)
		return -EINVAL;
	cap_array = readl(cm);
	if (CXL_CM_CAP_HDR_ID(cap_array) != CXL_CM_CAP_HDR_EXPECTED_ID)
		return -ENODEV;
	cap_count = CXL_CM_CAP_HDR_COUNT(cap_array);

	for (index = 1; index <= cap_count; index++) {
		u32 header = readl(cm + index * sizeof(header));
		u32 offset;
		u32 cap;

		if (CXL_CM_CAP_ID(header) != CXL_CM_CAP_ID_HDM)
			continue;
		offset = CXL_CM_CAP_PTR(header);
		if (offset > CXL_CM_REGION_SIZE -
		    (CXL_HDM_DECODER_CTRL_OFFSET + sizeof(u32)))
			return -ERANGE;
		*hdm = cm + offset;
		cap = readl(*hdm + CXL_HDM_DECODER_CAP_OFFSET);
		*decoder_count = CXL_HDM_DECODER_COUNT(cap);
		if (*decoder_count > CXL_MAX_HDM_DECODERS)
			return -EOVERFLOW;
		return 0;
	}

	return -ENOENT;
}

int cxl_hdm_program_decoder(void *component, size_t component_size,
			    uint decoder,
			    const struct cxl_hdm_decoder_config *config)
{
	u8 *hdm;
	uint count;
	u32 ctrl;
	int ret;

	if (!config)
		return -EINVAL;
	ret = cxl_find_hdm(component, component_size, &hdm, &count);
	if (ret)
		return ret;
	if (decoder >= count ||
	    CXL_CM_OFFSET + (hdm - ((u8 *)component + CXL_CM_OFFSET)) +
	    CXL_HDM_DECODER0_TARGET_LIST_LO(decoder) + sizeof(u32) >
	    component_size)
		return -ERANGE;

	ctrl = readl(hdm + CXL_HDM_DECODER0_CTRL(decoder));
	if (ctrl & CXL_HDM_DECODER_CTRL_COMMITTED) {
		u64 base = (u64)readl(hdm +
				      CXL_HDM_DECODER0_BASE_HI(decoder)) << 32;
		u64 size = (u64)readl(hdm +
				      CXL_HDM_DECODER0_SIZE_HI(decoder)) << 32;
		u32 target = readl(hdm +
				   CXL_HDM_DECODER0_TARGET_LIST_LO(decoder));
		u32 flags = CXL_HDM_DECODER_CTRL_HOSTONLY |
			    CXL_HDM_DECODER_CTRL_BI;

		base |= readl(hdm + CXL_HDM_DECODER0_BASE_LO(decoder));
		size |= readl(hdm + CXL_HDM_DECODER0_SIZE_LO(decoder));
		if (base == (((u64)config->base_hi << 32) | config->base_lo) &&
		    size == (((u64)config->size_hi << 32) | config->size_lo) &&
		    (ctrl & flags) == (config->ctrl & flags) &&
		    (target & 0xff) == (config->target_list_lo & 0xff))
			return 0;
		return -EBUSY;
	}

	ctrl = readl(hdm + CXL_HDM_DECODER_CTRL_OFFSET);
	writel(ctrl | CXL_HDM_DECODER_GLOBAL_ENABLE,
	       hdm + CXL_HDM_DECODER_CTRL_OFFSET);
	writel(config->base_lo, hdm + CXL_HDM_DECODER0_BASE_LO(decoder));
	writel(config->base_hi, hdm + CXL_HDM_DECODER0_BASE_HI(decoder));
	writel(config->size_lo, hdm + CXL_HDM_DECODER0_SIZE_LO(decoder));
	writel(config->size_hi, hdm + CXL_HDM_DECODER0_SIZE_HI(decoder));
	writel(config->target_list_lo,
	       hdm + CXL_HDM_DECODER0_TARGET_LIST_LO(decoder));
	writel(config->ctrl, hdm + CXL_HDM_DECODER0_CTRL(decoder));

	for (int timeout = 20; timeout; timeout--) {
		ctrl = readl(hdm + CXL_HDM_DECODER0_CTRL(decoder));
		if (ctrl & CXL_HDM_DECODER_CTRL_COMMIT_ERROR)
			return -EIO;
		if (ctrl & CXL_HDM_DECODER_CTRL_COMMITTED)
			return 0;
		mdelay(1);
	}

	return -ETIMEDOUT;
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

bool cxl_range_fits(u64 offset, u64 length, u64 aperture_size)
{
	return length && offset <= aperture_size &&
	       length <= aperture_size - offset;
}

static int cxl_bar_base_size(struct udevice *dev, u8 bir, u64 *base,
			     u64 *size)
{
	u16 command;
	u32 lo, hi = 0;
	u32 mask_lo = 0, mask_hi = 0;
	bool is_64;
	int restore_ret;
	int ret;

	if (!base || !size || bir > 5)
		return -EINVAL;
	ret = dm_pci_read_config32(dev, PCI_BASE_ADDRESS_0 + bir * 4, &lo);
	if (ret)
		return ret;
	if (!lo || lo == 0xffffffff || (lo & PCI_BASE_ADDRESS_SPACE_IO))
		return -ENXIO;
	is_64 = (lo & PCI_BASE_ADDRESS_MEM_TYPE_MASK) ==
		PCI_BASE_ADDRESS_MEM_TYPE_64;
	if (is_64) {
		if (bir == 5)
			return -EINVAL;
		ret = dm_pci_read_config32(dev,
					   PCI_BASE_ADDRESS_0 + (bir + 1) * 4,
					   &hi);
		if (ret)
			return ret;
	}

	*base = ((u64)hi << 32) | (lo & PCI_BASE_ADDRESS_MEM_MASK);
	ret = dm_pci_read_config16(dev, PCI_COMMAND, &command);
	if (ret)
		return ret;
	ret = dm_pci_write_config16(dev, PCI_COMMAND,
				    command & ~PCI_COMMAND_MEMORY);
	if (ret)
		return ret;
	ret = dm_pci_write_config32(dev, PCI_BASE_ADDRESS_0 + bir * 4,
				    0xffffffff);
	if (ret)
		goto restore;
	if (is_64) {
		ret = dm_pci_write_config32(dev,
					    PCI_BASE_ADDRESS_0 +
					    (bir + 1) * 4, 0xffffffff);
		if (ret)
			goto restore;
	}
	ret = dm_pci_read_config32(dev, PCI_BASE_ADDRESS_0 + bir * 4,
				   &mask_lo);
	if (ret)
		goto restore;
	if (is_64)
		ret = dm_pci_read_config32(dev,
					   PCI_BASE_ADDRESS_0 +
					   (bir + 1) * 4, &mask_hi);

restore:
	if (is_64) {
		restore_ret = dm_pci_write_config32(dev,
						    PCI_BASE_ADDRESS_0 +
						    (bir + 1) * 4, hi);
		if (!ret)
			ret = restore_ret;
	}
	restore_ret = dm_pci_write_config32(dev,
					    PCI_BASE_ADDRESS_0 + bir * 4, lo);
	if (!ret)
		ret = restore_ret;
	restore_ret = dm_pci_write_config16(dev, PCI_COMMAND, command);
	if (!ret)
		ret = restore_ret;
	if (ret)
		return ret;

	if (is_64) {
		u64 mask = ((u64)mask_hi << 32) |
			   (mask_lo & PCI_BASE_ADDRESS_MEM_MASK);

		*size = ~mask + 1;
	} else {
		u32 mask = mask_lo & PCI_BASE_ADDRESS_MEM_MASK;

		*size = (u32)(~mask + 1);
	}
	if (!*base || !*size || !is_power_of_2(*size))
		return -ENXIO;

	return 0;
}

static int cxl_map_component(struct udevice *dev,
			     const struct cxl_regloc *component,
			     void **mapped, phys_addr_t *physical)
{
	u64 bar;
	u64 bar_size;
	u64 bus_addr;
	void *ptr;
	int ret;

	ret = cxl_bar_base_size(dev, component->bir, &bar, &bar_size);
	if (ret)
		return ret;
	if (component->offset > U64_MAX - bar ||
	    component->offset > SIZE_MAX - CXL_COMPONENT_REG_BLOCK_SIZE ||
	    !cxl_range_fits(component->offset,
			    CXL_COMPONENT_REG_BLOCK_SIZE, bar_size))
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
	u64 bar_size;
	u64 bus_addr;
	int ret;

	ret = cxl_bar_base_size(dev, regloc->bir, &bar, &bar_size);
	if (ret)
		return ret;
	if (regloc->offset > U64_MAX - bar ||
	    !cxl_range_fits(regloc->offset, 1, bar_size))
		return -ERANGE;
	bus_addr = bar + regloc->offset;
	*physical = dm_pci_bus_to_phys(dev, bus_addr, 1, PCI_REGION_TYPE,
				       PCI_REGION_MEM);

	return *physical ? 0 : -ERANGE;
}

static int cxl_read_hdm(void *component, struct cxl_device_info *info)
{
	u8 *hdm;
	uint count;
	int ret;

	ret = cxl_find_hdm(component, CXL_COMPONENT_REG_BLOCK_SIZE, &hdm,
			   &count);
	if (ret)
		return ret;
	info->hdm_cap = readl(hdm + CXL_HDM_DECODER_CAP_OFFSET);
	info->hdm_ctrl = readl(hdm + CXL_HDM_DECODER_CTRL_OFFSET);
	info->hdm_decoder_count = count;
	for (uint decoder = 0; decoder < count; decoder++) {
		u32 base_lo;
		u32 base_hi;
		u32 size_lo;
		u32 size_hi;

		base_lo = readl(hdm + CXL_HDM_DECODER0_BASE_LO(decoder));
		base_hi = readl(hdm + CXL_HDM_DECODER0_BASE_HI(decoder));
		size_lo = readl(hdm + CXL_HDM_DECODER0_SIZE_LO(decoder));
		size_hi = readl(hdm + CXL_HDM_DECODER0_SIZE_HI(decoder));
		info->hdm[decoder].base =
			((u64)base_hi << 32) | base_lo;
		info->hdm[decoder].size =
			((u64)size_hi << 32) | size_lo;
		info->hdm[decoder].ctrl =
			readl(hdm + CXL_HDM_DECODER0_CTRL(decoder));
	}

	return 0;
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
	ret = cxl_dvsec_mem_capacity(&reader, &info->device_dvsec,
				     &info->mem_capacity);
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
