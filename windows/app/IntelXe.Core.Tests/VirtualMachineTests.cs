// SPDX-License-Identifier: MIT
// VirtualMachine.Detect: a VM from the CPUID hypervisor bit and vendor and Win32_ComputerSystem's Manufacturer/Model;
// a real PC with Hyper-V on (virtualization-based security, WSL 2) is not one.
namespace IntelXe.Core.Tests;

public class VirtualMachineTests
{
    [Theory]
    // Proxmox VE / QEMU with KVM, QEMU's default SMBIOS (issue #15's Windows VM)
    [InlineData(true, "KVMKVMKVM\0\0\0", "QEMU", "Standard PC (Q35 + ICH9, 2009)", "QEMU")]
    // the same with Hyper-V enlightenments for a Windows guest: KVM then answers leaf 0x40000000 as Hyper-V
    [InlineData(true, "Microsoft Hv", "QEMU", "Standard PC (Q35 + ICH9, 2009)", "QEMU")]
    // hidden hypervisor (Proxmox "hidden=1", for drivers that refuse VMs): the firmware still says QEMU
    [InlineData(false, "", "QEMU", "Standard PC (i440FX + PIIX, 1996)", "QEMU")]
    [InlineData(true, "KVMKVMKVM\0\0\0", "", "", "KVM")]
    [InlineData(true, "TCGTCGTCGTCG", "", "", "QEMU")]
    [InlineData(true, "VMwareVMware", "VMware, Inc.", "VMware20,1", "VMware")]
    [InlineData(true, "VBoxVBoxVBox", "innotek GmbH", "VirtualBox", "VirtualBox")]
    [InlineData(true, "Microsoft Hv", "Microsoft Corporation", "Virtual Machine", "Hyper-V")]
    [InlineData(true, "XenVMMXenVMM", "Xen", "HVM domU", "Xen")]
    public void FindsAVirtualMachine(bool bit, string vendor, string maker, string model, string name) =>
        Assert.Equal(name, VirtualMachine.Detect(bit, vendor, maker, model));

    [Theory]
    // Hyper-V's root partition on a real PC: the bit is set, the vendor is Hyper-V, the firmware is the board's
    [InlineData(true, "Microsoft Hv", "ASUS", "System Product Name")]
    [InlineData(true, "Microsoft Hv", "Micro-Star International Co., Ltd.", "MS-7D91")]
    [InlineData(false, "", "Gigabyte Technology Co., Ltd.", "B550M AORUS ELITE")]
    [InlineData(false, "", "", "")]
    [InlineData(false, null, null, null)]
    public void ARealPcIsNotOne(bool bit, string? vendor, string? maker, string? model) =>
        Assert.Null(VirtualMachine.Detect(bit, vendor, maker, model));
}
