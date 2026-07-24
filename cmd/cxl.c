// SPDX-License-Identifier: GPL-2.0+
/*
 * CXL PCI inspection and QEMU firmware initialization command
 */

#include <command.h>
#include <cxl.h>
#include <dm.h>
#include <errno.h>
#include <hexdump.h>
#include <init.h>
#include <mapmem.h>
#include <pci.h>
#include <string.h>

#define CXL_INIT_MAX_ENDPOINTS CXL_MAX_HDM_DECODERS
#define PCI_EXP_LNKCAP_PN_SHIFT 24

struct cxl_init_endpoint {
	struct udevice *dev;
	struct cxl_device_info info;
	u64 hpa;
	u8 target;
};

static int cxl_parse_bdf(const char *arg, pci_dev_t *bdf)
{
	int digits[5];
	uint bus;
	uint device;
	uint function;

	if (!arg || !bdf || strlen(arg) != 7 ||
	    arg[2] != '.' || arg[5] != '.')
		return -EINVAL;
	digits[0] = hex_to_bin(arg[0]);
	digits[1] = hex_to_bin(arg[1]);
	digits[2] = hex_to_bin(arg[3]);
	digits[3] = hex_to_bin(arg[4]);
	digits[4] = hex_to_bin(arg[6]);
	for (uint index = 0; index < ARRAY_SIZE(digits); index++) {
		if (digits[index] < 0)
			return -EINVAL;
	}
	bus = digits[0] << 4 | digits[1];
	device = digits[2] << 4 | digits[3];
	function = digits[4];
	if (device > 0x1f || function > 7)
		return -EINVAL;
	*bdf = PCI_BDF(bus, device, function);

	return 0;
}

static void cxl_print_bdf(pci_dev_t bdf)
{
	printf("%02x.%02x.%x", PCI_BUS(bdf), PCI_DEV(bdf), PCI_FUNC(bdf));
}

static int do_cxl_list(struct cmd_tbl *cmdtp, int flag, int argc,
		       char *const argv[])
{
	struct udevice *dev;
	uint found = 0;

	pci_init();
	printf("BDF       vendor:device  type    rev  component-regs    "
	       "device-regs       HDM\n");
	printf("--------  -------------  ------  ---  ----------------  "
	       "----------------  ---\n");

	for (pci_find_first_device(&dev); dev; pci_find_next_device(&dev)) {
		struct cxl_device_info info;
		int ret;

		ret = cxl_probe_device(dev, &info);
		if (ret == -ENOENT)
			continue;
		if (ret) {
			printf("warning: ");
			cxl_print_bdf(dm_pci_get_bdf(dev));
			printf(" malformed CXL endpoint (%d)\n", ret);
			continue;
		}

		cxl_print_bdf(info.bdf);
		printf("  %04x:%04x      %-6s  %3u  %016llx  ",
		       info.vendor, info.device, cxl_type_name(info.type),
		       info.device_dvsec.revision,
		       (unsigned long long)info.component_base);
		if (info.device_regs.rbi == CXL_REGLOC_RBI_MEMDEV)
			printf("%016llx", (unsigned long long)info.device_base);
		else
			printf("----------------");
		printf("  %3u\n", info.hdm_decoder_count);
		printf("          capacity=%016llx\n",
		       (unsigned long long)info.mem_capacity);
		found++;
	}

	if (!found) {
		printf("No valid CXL endpoints found\n");
		return CMD_RET_FAILURE;
	}

	return CMD_RET_SUCCESS;
}

static void cxl_print_info(const struct cxl_device_info *info)
{
	size_t index;

	printf("CXL endpoint ");
	cxl_print_bdf(info->bdf);
	printf("\n");
	printf("  Vendor/device: %04x:%04x\n", info->vendor, info->device);
	printf("  Class: %06x\n", info->class_code);
	printf("  Type: %s\n", cxl_type_name(info->type));
	printf("  Device DVSEC: offset=%03x rev=%u length=%u cap=%04x "
	       "cache=%s io=%s mem=%s\n",
	       info->device_dvsec.offset, info->device_dvsec.revision,
	       info->device_dvsec.length, info->device_cap,
	       info->device_cap & CXL_DVSEC_CACHE_CAPABLE ? "yes" : "no",
	       info->device_cap & CXL_DVSEC_IO_CAPABLE ? "yes" : "no",
	       info->device_cap & CXL_DVSEC_MEM_CAPABLE ? "yes" : "no");
	printf("  Register Locator entries: %zu\n", info->regloc_count);
	for (index = 0; index < info->regloc_count; index++)
		printf("    [%zu] BIR=%u RBI=%u offset=%016llx\n", index,
		       info->regloc[index].bir, info->regloc[index].rbi,
		       (unsigned long long)info->regloc[index].offset);
	printf("  Component base: %016llx\n",
	       (unsigned long long)info->component_base);
	if (info->device_regs.rbi == CXL_REGLOC_RBI_MEMDEV)
		printf("  Device register base: %016llx\n",
		       (unsigned long long)info->device_base);
	printf("  HDM capability: %08x\n", info->hdm_cap);
	printf("  HDM global control: %08x\n", info->hdm_ctrl);
	printf("  HDM decoders: %u\n", info->hdm_decoder_count);
	printf("  Memory capacity: %016llx\n",
	       (unsigned long long)info->mem_capacity);
	for (index = 0; index < info->hdm_decoder_count; index++)
		printf("    decoder%zu base=%016llx size=%016llx ctrl=%08x\n",
		       index, (unsigned long long)info->hdm[index].base,
		       (unsigned long long)info->hdm[index].size,
		       info->hdm[index].ctrl);
}

static int do_cxl_info(struct cmd_tbl *cmdtp, int flag, int argc,
		       char *const argv[])
{
	struct cxl_device_info info;
	struct udevice *dev;
	pci_dev_t bdf;
	int ret;

	if (argc != 2)
		return CMD_RET_USAGE;
	ret = cxl_parse_bdf(argv[1], &bdf);
	if (ret) {
		printf("Invalid BDF '%s'; expected bb.dd.f\n", argv[1]);
		return CMD_RET_FAILURE;
	}

	pci_init();
	ret = dm_pci_bus_find_bdf(bdf, &dev);
	if (ret) {
		printf("PCI device ");
		cxl_print_bdf(bdf);
		printf(" not found\n");
		return CMD_RET_FAILURE;
	}
	ret = cxl_probe_device(dev, &info);
	if (ret) {
		printf("PCI device ");
		cxl_print_bdf(bdf);
		printf(" is not a valid CXL endpoint (%d)\n", ret);
		return CMD_RET_FAILURE;
	}
	cxl_print_info(&info);

	return CMD_RET_SUCCESS;
}

static int cxl_root_port_target(u8 host_bus, u8 endpoint_bus, u8 *target)
{
	struct udevice *bus;
	struct udevice *port;
	int ret;

	ret = uclass_get_device_by_seq(UCLASS_PCI, host_bus, &bus);
	if (ret)
		return ret;

	for (device_find_first_child(bus, &port); port;
	     device_find_next_child(&port)) {
		u8 secondary;
		u8 subordinate;
		u8 header;
		u32 link_cap;
		int offset;

		ret = dm_pci_read_config8(port, PCI_HEADER_TYPE, &header);
		if (ret || (header & 0x7f) != PCI_HEADER_TYPE_BRIDGE)
			continue;
		ret = dm_pci_read_config8(port, PCI_SECONDARY_BUS, &secondary);
		if (ret)
			continue;
		ret = dm_pci_read_config8(port, PCI_SUBORDINATE_BUS,
					  &subordinate);
		if (ret || endpoint_bus < secondary ||
		    endpoint_bus > subordinate)
			continue;
		offset = dm_pci_find_capability(port, PCI_CAP_ID_EXP);
		if (!offset)
			return -ENODEV;
		ret = dm_pci_read_config32(port, offset + PCI_EXP_LNKCAP,
					   &link_cap);
		if (ret)
			return ret;
		*target = link_cap >> PCI_EXP_LNKCAP_PN_SHIFT;
		return 0;
	}

	return -ENODEV;
}

static int cxl_init_qemu_bridge(const struct cxl_qemu_bridge_info *bridge)
{
	struct cxl_init_endpoint endpoints[CXL_INIT_MAX_ENDPOINTS];
	struct cxl_hdm_decoder_config config;
	struct udevice *dev;
	void *host_component;
	u64 cursor = bridge->fmw[0].base;
	u64 window_end;
	uint count = 0;
	int ret;

	if (bridge->fmw[0].base > U64_MAX - bridge->fmw[0].size)
		return -ERANGE;
	window_end = bridge->fmw[0].base + bridge->fmw[0].size;

	for (pci_find_first_device(&dev); dev; pci_find_next_device(&dev)) {
		struct cxl_device_info info;
		u8 target;

		ret = cxl_probe_device(dev, &info);
		if (ret == -ENOENT)
			continue;
		if (ret)
			continue;
		ret = cxl_root_port_target(bridge->bus, PCI_BUS(info.bdf),
					   &target);
		if (ret)
			continue;
		if (count == ARRAY_SIZE(endpoints))
			return -ENOSPC;
		if (!IS_ALIGNED(info.mem_capacity,
				CXL_HDM_DECODER_MIN_ALIGN) ||
		    info.mem_capacity > window_end - cursor)
			return -ENOSPC;
		endpoints[count++] = (struct cxl_init_endpoint) {
			.dev = dev,
			.info = info,
			.hpa = cursor,
			.target = target,
		};
		cursor += info.mem_capacity;
	}
	if (!count)
		return -ENODEV;

	host_component = map_sysmem(bridge->component_base,
				    bridge->component_size);
	if (!host_component)
		return -ENOMEM;

	for (uint index = 0; index < count; index++) {
		struct cxl_init_endpoint *endpoint = &endpoints[index];
		void *component;

		ret = cxl_hdm_build_decoder_config(endpoint->hpa,
						   endpoint->info.mem_capacity,
						   endpoint->target, false,
						   false, &config);
		if (ret)
			break;
		ret = cxl_hdm_program_decoder(host_component,
					      bridge->component_size,
					      index, &config);
		if (ret)
			break;
		printf("CXL host decoder%u: HPA %016llx size %016llx",
		       index, (unsigned long long)endpoint->hpa,
		       (unsigned long long)endpoint->info.mem_capacity);
		printf(" target %u ctrl %08x\n",
		       endpoint->target,
		       (u32)(config.ctrl |
			     CXL_HDM_DECODER_CTRL_COMMITTED));

		ret = cxl_hdm_build_decoder_config(endpoint->hpa,
						   endpoint->info.mem_capacity,
						   0, true, false, &config);
		if (ret)
			break;
		component = map_sysmem(endpoint->info.component_base,
				       CXL_COMPONENT_REG_BLOCK_SIZE);
		if (!component) {
			ret = -ENOMEM;
			break;
		}
		ret = cxl_hdm_program_decoder(component,
					      CXL_COMPONENT_REG_BLOCK_SIZE,
					      0, &config);
		unmap_sysmem(component);
		if (ret)
			break;

		cxl_print_bdf(endpoint->info.bdf);
		printf(" %s decoder0: HPA %016llx size %016llx",
		       cxl_type_name(endpoint->info.type),
		       (unsigned long long)endpoint->hpa,
		       (unsigned long long)endpoint->info.mem_capacity);
		printf(" target %u ctrl %08x\n",
		       endpoint->target,
		       (u32)(config.ctrl |
			     CXL_HDM_DECODER_CTRL_COMMITTED));
	}

	unmap_sysmem(host_component);
	if (ret)
		return ret;
	printf("CXL host bus %02x: programmed %u endpoint decoder(s)\n",
	       bridge->bus, count);

	return 0;
}

static int do_cxl_init(struct cmd_tbl *cmdtp, int flag, int argc,
		       char *const argv[])
{
	struct cxl_qemu_bridge_info bridge;
	struct udevice *bus;
	uint initialized = 0;
	int ret;

	pci_init();
	for (uclass_first_device(UCLASS_PCI, &bus); bus;
	     uclass_next_device(&bus)) {
		ret = cxl_qemu_bridge_info(bus, &bridge);
		if (ret)
			continue;
		ret = cxl_init_qemu_bridge(&bridge);
		if (ret) {
			printf("CXL host bus %02x initialization failed: %d\n",
			       bridge.bus, ret);
			return CMD_RET_FAILURE;
		}
		initialized++;
	}

	if (!initialized) {
		printf("No QEMU CXL host bridge found\n");
		return CMD_RET_FAILURE;
	}

	return CMD_RET_SUCCESS;
}

U_BOOT_LONGHELP(cxl,
	"init - program QEMU CXL host and endpoint HDM decoders\n"
	"cxl list - list valid CXL endpoints\n"
	"cxl info <bb.dd.f> - show read-only CXL endpoint details");

U_BOOT_CMD_WITH_SUBCMDS(cxl, "CXL firmware setup and inspection",
			cxl_help_text,
			U_BOOT_SUBCMD_MKENT(init, 1, 1, do_cxl_init),
			U_BOOT_SUBCMD_MKENT(list, 1, 1, do_cxl_list),
			U_BOOT_SUBCMD_MKENT(info, 2, 1, do_cxl_info));
