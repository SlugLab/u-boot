# SPDX-License-Identifier: GPL-2.0+
#
# Test CXL discovery on the synthetic SiFive U QEMU platform.

import pytest


pytestmark = [
    pytest.mark.boardspec('sifive_unleashed_qemu_cxl'),
    pytest.mark.buildconfigspec('cmd_cxl'),
]


def test_cxl_qemu_dual_endpoints(u_boot_console):
    """Discover one Type 2 and one Type 3 endpoint without programming them."""
    u_boot_console.run_command('pci enum')
    output = u_boot_console.run_command('cxl list')

    assert '41.00.0  8086:0d92' in output
    assert 'Type 2' in output
    assert '42.00.0  8086:0d93' in output
    assert 'Type 3' in output
    assert 'malformed CXL endpoint' not in output

    output = u_boot_console.run_command('cxl info 41.00.0')
    assert 'Type: Type 2' in output
    assert 'cache=yes io=yes mem=yes' in output
    assert 'HDM decoders: 4' in output

    output = u_boot_console.run_command('cxl info 42.00.0')
    assert 'Type: Type 3' in output
    assert 'cache=no io=yes mem=yes' in output
    assert 'Device register base:' in output
    assert 'HDM decoders: 4' in output


def test_cxl_qemu_rejects_invalid_devices(u_boot_console):
    output = u_boot_console.run_command('cxl info xx.yy.z')
    assert "Invalid BDF 'xx.yy.z'; expected bb.dd.f" in output

    output = u_boot_console.run_command('cxl info 00.00.0')
    assert 'is not a valid CXL endpoint' in output


@pytest.mark.buildconfigspec('cmd_acpi')
@pytest.mark.buildconfigspec('cmd_efidebug')
@pytest.mark.buildconfigspec('cmd_qfw')
def test_cxl_qemu_acpi_handoff(u_boot_console):
    """Check that QEMU ACPI tables reach the U-Boot EFI system table."""
    output = u_boot_console.run_command('qfw list')
    assert 'etc/acpi/rsdp' in output
    assert 'etc/acpi/tables' in output
    assert 'etc/table-loader' in output

    output = u_boot_console.run_command('acpi list')
    assert 'MCFG' in output
    assert 'CEDT' in output

    output = u_boot_console.run_command('efidebug tables')
    assert 'ACPI table' in output
