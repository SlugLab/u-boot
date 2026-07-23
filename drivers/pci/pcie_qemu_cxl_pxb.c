// SPDX-License-Identifier: GPL-2.0+
/*
 * QEMU pxb-cxl firmware bus discovery
 */

#include <dm.h>
#include <errno.h>
#include <pci.h>
#include <pci_ids.h>
#include <string.h>

#define PCI_DEVICE_ID_REDHAT_PXB_PCIE	0x000b
#define QEMU_CXL_PXB_SUBSYSTEM_ID	0xc001
#define QEMU_CXL_PXB_CAP_TYPE		0xc1
#define QEMU_CXL_PXB_CAP_LENGTH		8
#define QEMU_CXL_PXB_CAP_TYPE_OFF	3
#define QEMU_CXL_PXB_CAP_SIG_OFF	4
#define QEMU_CXL_PXB_CAP_BUS_OFF	7

static int qemu_cxl_pxb_read_config(const struct udevice *bus, pci_dev_t bdf,
				    uint offset, ulong *valuep,
				    enum pci_size_t size)
{
	struct pci_controller *hose = dev_get_uclass_priv(bus);

	return pci_bus_read_config(hose->ctlr, bdf, offset, valuep, size);
}

static int qemu_cxl_pxb_write_config(struct udevice *bus, pci_dev_t bdf,
				     uint offset, ulong value,
				     enum pci_size_t size)
{
	struct pci_controller *hose = dev_get_uclass_priv(bus);

	return pci_bus_write_config(hose->ctlr, bdf, offset, value, size);
}

static int qemu_cxl_pxb_probe(struct udevice *dev)
{
	struct pci_controller *hose = dev_get_uclass_priv(dev);
	u8 signature[3];
	u8 bus;
	u8 length;
	u8 type;
	int offset;
	int ret;

	offset = dm_pci_find_capability(dev, PCI_CAP_ID_VNDR);
	if (!offset)
		return -ENODEV;
	ret = dm_pci_read_config8(dev, offset + PCI_CAP_FLAGS, &length);
	if (ret)
		return ret;
	ret = dm_pci_read_config8(dev, offset + QEMU_CXL_PXB_CAP_TYPE_OFF,
				  &type);
	if (ret)
		return ret;
	for (uint index = 0; index < ARRAY_SIZE(signature); index++) {
		ret = dm_pci_read_config8(dev,
					  offset + QEMU_CXL_PXB_CAP_SIG_OFF +
					  index, &signature[index]);
		if (ret)
			return ret;
	}
	ret = dm_pci_read_config8(dev, offset + QEMU_CXL_PXB_CAP_BUS_OFF, &bus);
	if (ret)
		return ret;
	if (length != QEMU_CXL_PXB_CAP_LENGTH ||
	    type != QEMU_CXL_PXB_CAP_TYPE ||
	    memcmp(signature, "CXL", sizeof(signature)) || !bus)
		return -EBADMSG;

	dev->seq_ = bus;
	hose->first_busno = bus;
	hose->last_busno = bus;

	return 0;
}

static const struct dm_pci_ops qemu_cxl_pxb_ops = {
	.read_config	= qemu_cxl_pxb_read_config,
	.write_config	= qemu_cxl_pxb_write_config,
};

U_BOOT_DRIVER(qemu_cxl_pxb) = {
	.name	= "qemu_cxl_pxb",
	.id	= UCLASS_PCI,
	.probe	= qemu_cxl_pxb_probe,
	.ops	= &qemu_cxl_pxb_ops,
};

static const struct pci_device_id qemu_cxl_pxb_supported[] = {
	{ PCI_DEVICE_SUB(PCI_VENDOR_ID_REDHAT,
			 PCI_DEVICE_ID_REDHAT_PXB_PCIE,
			 PCI_VENDOR_ID_REDHAT,
			 QEMU_CXL_PXB_SUBSYSTEM_ID) },
	{}
};

U_BOOT_PCI_DEVICE(qemu_cxl_pxb, qemu_cxl_pxb_supported);
