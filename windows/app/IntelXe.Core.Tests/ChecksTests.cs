// SPDX-License-Identifier: MIT
using IntelXe.Core;
using IntelXe.Core.Efi;

namespace IntelXe.Core.Tests;

public class ChecksTests
{
    static PcFacts TestMachine() => new()
    {
        Gpus = [new GpuInfo("Intel(R) UHD Graphics 770", PciId.Parse(@"PCI\VEN_8086&DEV_A780")),
                new GpuInfo("Intel(R) Arc(TM) B580 Graphics", PciId.Parse(@"PCI\VEN_8086&DEV_E20B&SUBSYS_10208086&REV_00"))],
        CpuName = "Intel(R) Core(TM) i7-14700K", PerformanceCores = 8, EfficiencyCores = 12,
        BoardMaker = "Board maker", BoardModel = "Z790 board",
        Firmware = FirmwareMode.Uefi, SecureBoot = SecureBootState.Off,
        Bar = new BarSummary([new MemoryRange(0x40_0000_0000, 16UL << 30)]),
        Windows = new WindowsInfo("Windows 10 Pro", "25H2", 26200, 7171),
        BitLocker = BitLockerState.Off,
        Esps = [new EspPartition("Disk A", "NVMe", 0, 1, 104_857_600, "", true, OpenCoreState.NeedsMount)],
    };

    static Check Get(IReadOnlyList<Check> list, string id) => list.Single(c => c.Id == id);

    [Fact]
    public void TheTestMachineMeetsTheRequirements()
    {
        var list = PcChecks.Evaluate(TestMachine());
        Assert.Equal(CheckState.Good, PcChecks.Overall(list));
        Assert.Equal("Intel Arc B580 (8086:e20b)", Get(list, "card").Value.Verbatim);
        Assert.Equal("HybridPM_Needed", Get(list, "hybridpm").Value.Key);
        Assert.Equal("Rebar_On", Get(list, "rebar").Value.Key);
        Assert.Equal("Esp_CountUnread", Get(list, "esp").Value.Key);
    }

    [Fact]
    public void NoSupportedCardIsAProblem()
    {
        var f = TestMachine();
        f.Gpus.RemoveAt(1);
        var card = Get(PcChecks.Evaluate(f), "card");
        Assert.Equal(CheckState.Bad, card.State);
        Assert.Equal("Card_Help_Other", card.Help.Key);
        f.Gpus.Clear();
        Assert.Equal("Card_Help_None", Get(PcChecks.Evaluate(f), "card").Help.Key);
    }

    [Fact]
    public void TheB570WorksByAUsersReport()
    {
        var f = TestMachine();
        f.Gpus[1] = new GpuInfo("Intel(R) Arc(TM) B570 Graphics", new PciId(0x8086, 0xE20C));
        var card = Get(PcChecks.Evaluate(f), "card");
        Assert.Equal(CheckState.Good, card.State);
        Assert.Equal("Card_Help_Reported(Intel Arc B570)", card.Help.ToString());
    }

    [Fact]
    public void AnUntestedCardIsNamedInItsWarning()
    {
        // issue #15: a Pro B50 was told "nobody has run the driver on a B570 yet"
        var f = TestMachine();
        f.Gpus[1] = new GpuInfo("Intel(R) Arc(TM) Pro B50 Graphics", new PciId(0x8086, 0xE212));
        var card = Get(PcChecks.Evaluate(f), "card");
        Assert.Equal(CheckState.Warning, card.State);
        Assert.Equal("Intel Arc Pro B50 (8086:e212)", card.Value.Verbatim);
        Assert.Equal("Card_Help_Untested(Intel Arc Pro B50)", card.Help.ToString());
        f.Gpus[1] = new GpuInfo("Intel(R) Arc(TM) Pro B60 Graphics", new PciId(0x8086, 0xE211));
        Assert.Equal("Card_Help_Untested(Intel Arc Pro B60)", Get(PcChecks.Evaluate(f), "card").Help.ToString());
    }

    [Fact]
    public void TheCardTextsNameTheirCard()
    {
        // the untested and reported texts carry the card's name ({0}) in both tables, and no card of their own
        foreach (var lang in new[] { "en-US", "tr-TR" })
        {
            var table = Localisation.ReswFile.Read(Paths.AppFile("Strings", lang, "Resources.resw"));
            foreach (var key in new[] { "Card_Help_Untested", "Card_Help_Reported" })
            {
                Assert.Contains("{0}", table[key]);
                Assert.DoesNotContain("B570", table[key]);
                Assert.DoesNotContain("B580", table[key]);
            }
        }
    }

    [Fact]
    public void AVirtualMachineIsAWarningAndItsCpuSaysNothing()
    {
        // issue #15: a Windows VM on Proxmox with the host's CPU type (AMD Ryzen 7 5700G) and an Arc Pro B50 passed through
        var f = TestMachine();
        f.CpuName = "AMD Ryzen 7 5700G with Radeon Graphics"; f.PerformanceCores = null; f.EfficiencyCores = null;
        f.Gpus[1] = new GpuInfo("Intel(R) Arc(TM) Pro B50 Graphics", new PciId(0x8086, 0xE212));
        f.Hypervisor = "QEMU";
        var list = PcChecks.Evaluate(f);
        var vm = Get(list, "vm");
        Assert.Equal(CheckState.Warning, vm.State);
        Assert.Equal("QEMU", vm.Value.Verbatim);
        Assert.Equal("Vm_Help", vm.Help.Key);
        Assert.Equal("vm", list[0].Id);   // first: it changes what the rest means
        Assert.Equal(CheckState.Neutral, Get(list, "cpu").State);
        Assert.Equal("Cpu_Help_Vm", Get(list, "cpu").Help.Key);
        f.Hypervisor = null;
        Assert.DoesNotContain(PcChecks.Evaluate(f), c => c.Id == "vm");
    }

    [Fact]
    public void FirmwareLimitsComeFromTheGuide()
    {
        var f = TestMachine();
        f.Firmware = FirmwareMode.Legacy; f.SecureBoot = SecureBootState.On; f.BitLocker = BitLockerState.On;
        f.Bar = new BarSummary([new MemoryRange(0x8000_0000, 256UL << 20)]);
        var list = PcChecks.Evaluate(f);
        Assert.Equal(CheckState.Bad, Get(list, "firmware").State);
        Assert.Equal(CheckState.Warning, Get(list, "secureboot").State);
        Assert.Equal(CheckState.Warning, Get(list, "rebar").State);
        Assert.Equal(CheckState.Warning, Get(list, "bitlocker").State);
        Assert.Equal(CheckState.Bad, PcChecks.Overall(list));
    }

    [Fact]
    public void UnknownsAreNeutral()
    {
        var list = PcChecks.Evaluate(new PcFacts { Gpus = [new GpuInfo("B580", new PciId(0x8086, 0xE20B))] });
        Assert.All(list.Where(c => c.Id != "card"), c => Assert.Equal(CheckState.Neutral, c.State));
    }

    [Fact]
    public void AmdIsAWarning()
    {
        var f = TestMachine();
        f.CpuName = "AMD Ryzen 7 7800X3D 8-Core Processor";
        var list = PcChecks.Evaluate(f);
        Assert.Equal(CheckState.Warning, Get(list, "cpu").State);
        Assert.Equal("Cpu_Help_Amd", Get(list, "cpu").Help.Key);
        Assert.Equal("HybridPM_NotNeeded", Get(list, "hybridpm").Value.Key);
    }

    [Fact]
    public void EveryKeyTheChecksUseIsListed()
    {
        // all states, so that every branch runs
        var keys = new HashSet<string>();
        void Collect(PcFacts f)
        {
            void Add(Text t)
            {
                if (t.Key is not null) keys.Add(t.Key);
                foreach (var a in t.Args) if (a is Text inner) Add(inner);
            }
            foreach (var c in PcChecks.Evaluate(f))
                foreach (var t in new[] { c.Title, c.Value, c.Help }) Add(t);
        }
        foreach (var fw in Enum.GetValues<FirmwareMode>())
        foreach (var sb in Enum.GetValues<SecureBootState>())
        foreach (var bl in Enum.GetValues<BitLockerState>())
        {
            var f = TestMachine(); f.Firmware = fw; f.SecureBoot = sb; f.BitLocker = bl;
            Collect(f);
        }
        var g = TestMachine(); g.Gpus.Clear(); g.CpuName = ""; g.Bar = null; g.Windows = null; g.BoardModel = ""; g.Esps.Clear(); Collect(g);
        g = TestMachine(); g.Gpus.RemoveAt(1); g.CpuName = "AMD Ryzen 9 7950X"; g.Bar = new BarSummary([new MemoryRange(0, 256UL << 20)]); Collect(g);
        g = TestMachine(); g.CpuName = "Some CPU"; g.Esps[0] = g.Esps[0] with { OpenCore = OpenCoreState.Found }; Collect(g);
        g = TestMachine(); g.Hypervisor = "KVM"; g.Gpus[1] = g.Gpus[1] with { Id = new PciId(0x8086, 0xE212) }; Collect(g);
        g = TestMachine(); g.Gpus[1] = g.Gpus[1] with { Id = new PciId(0x8086, 0xE20C) }; g.CpuName = "Intel(R) Core(TM) i9-9900K"; g.PerformanceCores = null;
        g.Esps[0] = g.Esps[0] with { OpenCore = OpenCoreState.NotFound }; Collect(g);
        Assert.Empty(keys.Except(PcChecks.Keys));
    }

    [Fact]
    public async Task ThePendingPlannerWritesNothing()
    {
        IEfiPlanner p = new PendingEfiPlanner("no rules here");
        Assert.False(p.IsAvailable);
        var status = await p.ReadStatusAsync(new EfiTarget.Folder(@"E:\EFI"), new EfiOptions());
        Assert.False(status.Readable);
        var e = await Assert.ThrowsAsync<EfiUnavailableException>(() => p.PlanAsync(new EfiTarget.Partition(0, 1), EfiChange.Settings, new EfiOptions()));
        Assert.Contains("no rules here", e.Message);
        var plan = new EfiPlan(new EfiTarget.Partition(0, 1), EfiChange.Driver, "", [], [], "hash", true, "");
        await Assert.ThrowsAsync<EfiUnavailableException>(() => p.ApplyAsync(plan, new EfiOptions()));
    }
}
