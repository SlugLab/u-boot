// SPDX-License-Identifier: GPL-2.0+
/*
 * Read-only CXL PCI inspection command
 */

#include <command.h>
#include <cxl.h>
#include <dm.h>
#include <errno.h>
#include <hexdump.h>
#include <init.h>
#include <pci.h>
#include <string.h>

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

U_BOOT_LONGHELP(cxl,
	"list - list valid CXL endpoints\n"
	"cxl info <bb.dd.f> - show read-only CXL endpoint details");

U_BOOT_CMD_WITH_SUBCMDS(cxl, "CXL device inspection", cxl_help_text,
	U_BOOT_SUBCMD_MKENT(list, 1, 1, do_cxl_list),
	U_BOOT_SUBCMD_MKENT(info, 2, 1, do_cxl_info));
