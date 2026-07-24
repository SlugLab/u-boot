// SPDX-License-Identifier: GPL-2.0+
/*
 * QEMU pxb-cxl firmware bus discovery
 */

#include <dm.h>
#include <cxl.h>
#include <errno.h>
#include <pci.h>
#include <pci_ids.h>
#include <string.h>

#define PCI_DEVICE_ID_REDHAT_PXB_PCIE	0x000b
#define QEMU_CXL_PXB_SUBSYSTEM_ID	0xc001
#define QEMU_CXL_PXB_CAP_TYPE		0xc1
#define QEMU_CXL_PXB_CAP_LENGTH		64
#define QEMU_CXL_PXB_CAP_TYPE_OFF	3
#define QEMU_CXL_PXB_CAP_SIG_OFF	4
#define QEMU_CXL_PXB_CAP_BUS_OFF	7
#define QEMU_CXL_PXB_CAP_VERSION_OFF	8
#define QEMU_CXL_PXB_CAP_FMW_COUNT_OFF	9
#define QEMU_CXL_PXB_CAP_CHBS_BASE_OFF	16
#define QEMU_CXL_PXB_CAP_CHBS_SIZE_OFF	24
#define QEMU_CXL_PXB_CAP_FMW_BASE_OFF(n) (32 + (n) * 16)
#define QEMU_CXL_PXB_CAP_FMW_SIZE_OFF(n) (40 + (n) * 16)

struct qemu_cxl_pxb_priv {
	struct cxl_qemu_bridge_info info;
};

static bool qemu_cxl_range_contains(u64 aperture_base, u64 aperture_size,
				    u64 base, u64 size)
{
	u64 aperture_end;

	if (!aperture_size || !size ||
	    aperture_base > U64_MAX - aperture_size ||
	    base > U64_MAX - size)
		return false;
	aperture_end = aperture_base + aperture_size;

	return base >= aperture_base && base + size <= aperture_end;
}

static int qemu_cxl_pxb_read64(struct udevice *dev, uint offset, u64 *value)
{
	u32 lo;
	u32 hi;
	int ret;

	ret = dm_pci_read_config32(dev, offset, &lo);
	if (ret)
		return ret;
	ret = dm_pci_read_config32(dev, offset + sizeof(lo), &hi);
	if (ret)
		return ret;
	*value = ((u64)hi << 32) | lo;

	return 0;
}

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
	struct qemu_cxl_pxb_priv *priv = dev_get_priv(dev);
	struct pci_controller *hose = dev_get_uclass_priv(dev);
	struct udevice *controller = pci_get_controller(dev);
	u64 fmw_aperture[2];
	u64 host_aperture[2];
	u8 signature[3];
	u8 bus;
	u8 length;
	u8 type;
	u8 version;
	u8 fmw_count;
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
	ret = dm_pci_read_config8(dev, offset + QEMU_CXL_PXB_CAP_VERSION_OFF,
				  &version);
	if (ret)
		return ret;
	ret = dm_pci_read_config8(dev,
				  offset + QEMU_CXL_PXB_CAP_FMW_COUNT_OFF,
				  &fmw_count);
	if (ret)
		return ret;
	if (length != QEMU_CXL_PXB_CAP_LENGTH ||
	    type != QEMU_CXL_PXB_CAP_TYPE ||
	    memcmp(signature, "CXL", sizeof(signature)) || !bus ||
	    version != 1 || !fmw_count || fmw_count > CXL_QEMU_MAX_FMWS)
		return -EBADMSG;

	priv->info.bus = bus;
	priv->info.fmw_count = fmw_count;
	ret = qemu_cxl_pxb_read64(dev,
				  offset + QEMU_CXL_PXB_CAP_CHBS_BASE_OFF,
				  &priv->info.component_base);
	if (ret)
		return ret;
	ret = qemu_cxl_pxb_read64(dev,
				  offset + QEMU_CXL_PXB_CAP_CHBS_SIZE_OFF,
				  &priv->info.component_size);
	if (ret)
		return ret;
	for (uint index = 0; index < fmw_count; index++) {
		ret = qemu_cxl_pxb_read64(dev,
					  offset +
					  QEMU_CXL_PXB_CAP_FMW_BASE_OFF(index),
					  &priv->info.fmw[index].base);
		if (ret)
			return ret;
		ret = qemu_cxl_pxb_read64(dev,
					  offset +
					  QEMU_CXL_PXB_CAP_FMW_SIZE_OFF(index),
					  &priv->info.fmw[index].size);
		if (ret)
			return ret;
	}
	ret = dev_read_u64(controller, "qemu,cxl-host-reg-base",
			   &host_aperture[0]);
	if (ret)
		return -EBADMSG;
	ret = dev_read_u64(controller, "qemu,cxl-host-reg-size",
			   &host_aperture[1]);
	if (ret)
		return -EBADMSG;
	ret = dev_read_u64(controller, "qemu,cxl-fmw-aperture-base",
			   &fmw_aperture[0]);
	if (ret)
		return -EBADMSG;
	ret = dev_read_u64(controller, "qemu,cxl-fmw-aperture-size",
			   &fmw_aperture[1]);
	if (ret)
		return -EBADMSG;
	if (priv->info.component_size < CXL_COMPONENT_REG_BLOCK_SIZE ||
	    !qemu_cxl_range_contains(host_aperture[0], host_aperture[1],
				     priv->info.component_base,
				     priv->info.component_size))
		return -EBADMSG;
	for (uint index = 0; index < fmw_count; index++)
		if (!qemu_cxl_range_contains(fmw_aperture[0],
					     fmw_aperture[1],
					     priv->info.fmw[index].base,
					     priv->info.fmw[index].size))
			return -EBADMSG;

	dev->seq_ = bus;
	hose->first_busno = bus;
	hose->last_busno = bus;

	return 0;
}

int cxl_qemu_bridge_info(struct udevice *dev,
			 struct cxl_qemu_bridge_info *info)
{
	struct qemu_cxl_pxb_priv *priv;

	if (!dev || !info || strcmp(dev->driver->name, "qemu_cxl_pxb"))
		return -ENODEV;
	priv = dev_get_priv(dev);
	*info = priv->info;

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
	.priv_auto = sizeof(struct qemu_cxl_pxb_priv),
};

static const struct pci_device_id qemu_cxl_pxb_supported[] = {
	{ PCI_DEVICE_SUB(PCI_VENDOR_ID_REDHAT,
			 PCI_DEVICE_ID_REDHAT_PXB_PCIE,
			 PCI_VENDOR_ID_REDHAT,
			 QEMU_CXL_PXB_SUBSYSTEM_ID) },
	{}
};

U_BOOT_PCI_DEVICE(qemu_cxl_pxb, qemu_cxl_pxb_supported);
