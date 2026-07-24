#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0+
"""Boot the synthetic SiFive U Type 2 + Type 3 CXL stack end to end."""

import argparse
import os
import selectors
import subprocess
import sys
import time


class Console:
    def __init__(self, command, timeout):
        self.timeout = timeout
        self.output = ""
        self.process = subprocess.Popen(
            command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, bufsize=0)
        self.selector = selectors.DefaultSelector()
        self.selector.register(self.process.stdout, selectors.EVENT_READ)

    def wait(self, text):
        deadline = time.monotonic() + self.timeout
        while text not in self.output:
            if self.process.poll() is not None:
                raise RuntimeError(
                    f"QEMU exited with {self.process.returncode} "
                    f"while waiting for {text!r}")
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(f"timed out waiting for {text!r}")
            for key, _ in self.selector.select(min(remaining, 0.5)):
                data = os.read(key.fileobj.fileno(), 4096)
                if not data:
                    continue
                decoded = data.decode(errors="replace")
                sys.stdout.write(decoded)
                sys.stdout.flush()
                self.output += decoded

    def send(self, command):
        self.process.stdin.write((command + "\n").encode())
        self.process.stdin.flush()

    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()


def parse_args():
    parser = argparse.ArgumentParser()
    parser.add_argument("--qemu", required=True,
                        help="qemu-system-riscv64 binary")
    parser.add_argument("--u-boot", required=True, dest="uboot",
                        help="U-Boot u-boot.bin")
    parser.add_argument("--linux", required=True, help="Linux Image")
    parser.add_argument("--bios", default="default", help="OpenSBI firmware")
    parser.add_argument("--timeout", type=int, default=90)
    return parser.parse_args()


def main():
    args = parse_args()
    image_size = os.path.getsize(args.linux)
    command = [
        args.qemu, "-M", "sifive_u",
        "-machine", "cxl=on",
        "-machine",
        ("cxl-fmw.0.targets.0=cxl.1,cxl-fmw.0.size=4G,"
         "cxl-fmw.0.restrictions=0xe"),
        "-smp", "5", "-m", "2G", "-display", "none",
        "-serial", "stdio", "-monitor", "none", "-no-reboot",
        "-bios", args.bios, "-kernel", args.uboot,
        "-device",
        f"loader,file={args.linux},addr=0x90000000,force-raw=on",
        "-object", "memory-backend-ram,id=t3mem,size=256M,share=on",
        "-object", "memory-backend-ram,id=t3lsa,size=2M,share=on",
        "-device", "pxb-cxl,bus=pcie.0,bus_nr=64,id=cxl.1",
        "-device", "cxl-rp,bus=cxl.1,port=0,id=rp-t2,chassis=0,slot=0",
        "-device",
        ("cxl-type2,bus=rp-t2,gpu-mode=0,mem-size=256M,"
         "cache-size=64M,id=t2"),
        "-device", "cxl-rp,bus=cxl.1,port=1,id=rp-t3,chassis=0,slot=1",
        "-device",
        ("cxl-type3,bus=rp-t3,volatile-memdev=t3mem,"
         "lsa=t3lsa,id=t3"),
    ]
    console = Console(command, args.timeout)
    try:
        console.wait("=> ")
        console.send("cxl init")
        console.wait(
            "CXL host decoder0: HPA 0000001000000000 "
            "size 0000000010000000 target 0 ctrl 00000600")
        console.wait(
            "41.00.0 Type 2 decoder0: HPA 0000001000000000 "
            "size 0000000010000000 target 0 ctrl 00001600")
        console.wait(
            "CXL host decoder1: HPA 0000001010000000 "
            "size 0000000010000000 target 1 ctrl 00000600")
        console.wait(
            "42.00.0 Type 3 decoder0: HPA 0000001010000000 "
            "size 0000000010000000 target 1 ctrl 00001600")
        console.wait("CXL host bus 40: programmed 2 endpoint decoder(s)")
        console.send(
            "setenv bootargs 'earlycon=sbi console=hvc0 "
            "rdinit=/bin/sh loglevel=5'")
        console.send(f"bootefi 90000000:{image_size:x} ${{fdtcontroladdr}}")
        console.wait("~ # ")
        console.send("mount -t proc proc /proc")
        console.send("mount -t sysfs sysfs /sys")
        checks = (
            "if test \"$(readlink "
            "/sys/bus/pci/devices/0000:41:00.0/driver)\" "
            "= ../../../../bus/pci/drivers/cxl_type2_accel && "
            "test \"$(readlink /sys/bus/pci/devices/0000:42:00.0/driver)\" "
            "= ../../../../bus/pci/drivers/cxl_pci && "
            "set -- /sys/bus/cxl/devices/mem* && test \"$#\" -eq 2 && "
            "set -- /sys/bus/cxl/devices/region* && test \"$#\" -eq 2 && "
            "set -- /sys/bus/cxl/devices/dax_region* && test \"$#\" -eq 2 && "
            "test \"$(cat /sys/bus/cxl/devices/decoder1.0/start)\" "
            "= 0x1000000000 && "
            "test \"$(cat /sys/bus/cxl/devices/decoder1.1/start)\" "
            "= 0x1010000000 && "
            "! dmesg | grep -Eq 'failed to attach|decoder mapping|"
            "BI not enabled|no suitable CFMWS|inconsistent firmware|"
            "failed to establish'; then echo CXL_SIFIVE_U_E2E_\"\"PASS; "
            "else echo CXL_SIFIVE_U_E2E_\"\"FAIL; fi")
        console.send(checks)
        console.wait("\nCXL_SIFIVE_U_E2E_PASS\r")
    finally:
        console.close()

    return 0


if __name__ == "__main__":
    sys.exit(main())
