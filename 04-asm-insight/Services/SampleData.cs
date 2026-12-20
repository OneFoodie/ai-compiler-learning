using AsmInsight.Models;

namespace AsmInsight.Services;

/// <summary>演示数据：真实反汇编接入前，用固定片段展示界面与解释流程。</summary>
public static class SampleData
{
    public static PeOverview CreateDefaultOverview()
    {
        return new PeOverview
        {
            FilePath = "c_advanced.exe",
            FileName = "c_advanced.exe",
            Architecture = "x64",
            IsManaged = false,
            EntryPoint = "entry",
            Sections = new List<PeSectionInfo>
            {
                new() { Name = ".text", IsExecutable = true },
                new() { Name = ".rdata" },
                new() { Name = ".data" },
                new() { Name = ".pdata" }
            },
            Functions = new List<PeFunctionInfo>
            {
                new() { Name = "entry" },
                new() { Name = "sum_array" },
                new() { Name = "accumulate" }
            }
        };
    }

    public static IReadOnlyList<RawInstruction> GetRawSnippet(string entryName)
    {
        // TODO: 接入 Iced.Intel 后，这里由 PE 节区字节按需解码得到真实指令。
        if (entryName == "sum_array")
        {
            return new[]
            {
                new RawInstruction(1, "00007FF700251000", "49 89 CA", "mov rdx, rcx"),
                new RawInstruction(2, "00007FF700251003", "33 C0", "xor eax, eax"),
                new RawInstruction(3, "00007FF700251005", "41 8B 0C 02", "mov ecx, dword ptr [r10 + rax]"),
                new RawInstruction(4, "00007FF700251009", "03 C1", "add eax, ecx"),
                new RawInstruction(5, "00007FF70025100B", "FF C2", "inc edx"),
                new RawInstruction(6, "00007FF70025100D", "C3", "ret")
            };
        }

        return new[]
        {
            new RawInstruction(1, "00007FF700251000", "48 C7 C0 05 00 00 00", "mov rax, 5"),
            new RawInstruction(2, "00007FF700251007", "48 C7 C1 03 00 00 00", "mov rcx, 3"),
            new RawInstruction(3, "00007FF70025100E", "48 01 C8", "add rax, rcx"),
            new RawInstruction(4, "00007FF700251011", "48 83 F8 08", "cmp rax, 8"),
            new RawInstruction(5, "00007FF700251015", "74 07", "je done"),
            new RawInstruction(6, "00007FF700251017", "48 C7 C0 00 00 00 00", "mov rax, 0"),
            new RawInstruction(7, "00007FF70025101E", "C3", "done: ret")
        };
    }
}
