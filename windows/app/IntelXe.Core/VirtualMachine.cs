// SPDX-License-Identifier: MIT
namespace IntelXe.Core;

/// Whether Windows runs in a virtual machine, from what the app reads (SystemProbe): the CPUID hypervisor bit (leaf 1,
/// ECX bit 31), the hypervisor's vendor string (leaf 0x40000000, EBX ECX EDX) and Win32_ComputerSystem's Manufacturer
/// and Model. In a VM this PC's facts are the VM's: its CPU model, its firmware, a card passed through to it. The EFI
/// builder makes EFIs for real PCs only, and the BIOS and USB steps are the host's business.
///
/// The hypervisor bit alone does not say "VM": Windows with Hyper-V on (virtualization-based security, WSL 2) runs in
/// Hyper-V's root partition, where the bit is set and the vendor is "Microsoft Hv" on a real PC. Hyper-V is a VM only
/// when the firmware says so too (Model "Virtual Machine").
public static class VirtualMachine
{
    /// CPUID leaf 0x40000000 vendor strings of the common hypervisors, and the name the app shows.
    static readonly (string Vendor, string Name)[] Vendors =
    [
        ("KVMKVMKVM", "KVM"), ("TCGTCGTCGTCG", "QEMU"), ("VMwareVMware", "VMware"), ("VBoxVBoxVBox", "VirtualBox"),
        ("XenVMMXenVMM", "Xen"), ("bhyve bhyve", "bhyve"), ("prl hyperv", "Parallels"), ("lrpepyh  vr", "Parallels"),
        ("ACRNACRNACRN", "ACRN"), ("QNXQVMBSQG", "QNX"), ("VirtualApple", "Apple"),
    ];

    /// Win32_ComputerSystem Manufacturer / Model of the common hypervisors' virtual firmware (QEMU's default SMBIOS
    /// type 1 is Manufacturer "QEMU", Product "Standard PC (Q35 + ICH9, 2009)" or "Standard PC (i440FX + PIIX, 1996)").
    static readonly (string Text, string Name)[] Firmware =
    [
        ("QEMU", "QEMU"), ("Standard PC (Q35", "QEMU"), ("Standard PC (i440FX", "QEMU"), ("KVM", "KVM"), ("Proxmox", "Proxmox VE"),
        ("VMware", "VMware"), ("VirtualBox", "VirtualBox"), ("innotek", "VirtualBox"), ("Xen", "Xen"), ("Parallels", "Parallels"),
        ("bhyve", "bhyve"),
    ];

    /// The hypervisor's name when this is a VM; null on a real PC (also one with Hyper-V on) or when nothing says so.
    public static string? Detect(bool hypervisorBit, string? hypervisorVendor, string? manufacturer, string? model)
    {
        var vendor = (hypervisorVendor ?? "").TrimEnd('\0', ' ');
        string maker = (manufacturer ?? "").Trim(), product = (model ?? "").Trim();
        bool hyperVGuest = maker.StartsWith("Microsoft", StringComparison.OrdinalIgnoreCase)
            && product.Equals("Virtual Machine", StringComparison.OrdinalIgnoreCase);
        if (hypervisorBit && vendor.Length > 0)
        {
            if (vendor == "Microsoft Hv")
            {
                if (hyperVGuest) return "Hyper-V";
                // the root partition of Hyper-V on a real PC, or a hypervisor that presents itself as Hyper-V (KVM's
                // Hyper-V enlightenments for Windows guests): the firmware decides
            }
            else
            {
                foreach (var (v, name) in Vendors)
                    if (vendor.StartsWith(v, StringComparison.Ordinal)) return FirmwareName(maker, product) ?? name;
                return FirmwareName(maker, product) ?? vendor;
            }
        }
        if (hyperVGuest) return "Hyper-V";
        return FirmwareName(maker, product);
    }

    static string? FirmwareName(string maker, string product)
    {
        foreach (var (text, name) in Firmware)
            if (maker.Contains(text, StringComparison.OrdinalIgnoreCase) || product.Contains(text, StringComparison.OrdinalIgnoreCase))
                return name;
        return null;
    }
}
