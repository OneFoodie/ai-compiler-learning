using System.Reflection.PortableExecutable;
using AsmInsight.Models;

namespace AsmInsight.Services;

/// <summary>
/// PE 文件解析服务：打开 EXE/DLL 时只读取头信息和节区表，
/// 不读取函数体、不做反汇编，满足“点击后再解析”的懒加载流程。
/// </summary>
public sealed class PeParserService
{
    public Task<PeOverview> LoadOverviewAsync(string filePath,
        CancellationToken cancellationToken = default)
    {
        return Task.Run(() => LoadOverview(filePath), cancellationToken);
    }

    public PeOverview LoadOverview(string filePath)
    {
        var fileInfo = new FileInfo(filePath);
        using var stream = new FileStream(filePath, FileMode.Open, FileAccess.Read,
            FileShare.ReadWrite);
        using var peReader = new PEReader(stream);
        var headers = peReader.PEHeaders;
        var coff = headers.CoffHeader;
        var pe = headers.PEHeader;

        var is64 = pe != null && pe.Magic == PEMagic.PE32Plus;
        var architecture = coff.Machine switch
        {
            Machine.Amd64 => "x64",
            Machine.I386 => "x86",
            Machine.Arm64 => "ARM64",
            _ => coff.Machine.ToString()
        };

        var overview = new PeOverview
        {
            FilePath = filePath,
            FileName = fileInfo.Name,
            Architecture = architecture,
            IsManaged = headers.CorHeader != null,
            EntryPoint = "entry",
            EntryPointRva = pe != null ? $"0x{pe.AddressOfEntryPoint:X8}" : "—",
            EntryPointRvaValue = pe != null ? unchecked((uint)pe.AddressOfEntryPoint) : 0,
            ImageBase = pe != null ? pe.ImageBase : 0
        };

        foreach (var section in headers.SectionHeaders)
        {
            var flags = section.SectionCharacteristics;
            var isExecutable = (flags & SectionCharacteristics.MemExecute) != 0 ||
                               (flags & SectionCharacteristics.ContainsCode) != 0;
            overview.Sections.Add(new PeSectionInfo
            {
                Name = string.IsNullOrWhiteSpace(section.Name) ? "(unnamed)" : section.Name,
                VirtualAddress = unchecked((uint)section.VirtualAddress),
                VirtualSize = unchecked((uint)section.VirtualSize),
                RawOffset = unchecked((uint)section.PointerToRawData),
                RawSize = unchecked((uint)section.SizeOfRawData),
                IsExecutable = isExecutable
            });
        }

        // TODO: 后续可按需解析导出表 / .pdata 函数表，填充真实函数名与 RVA。
        overview.Functions.Clear();
        overview.Functions.Add(new PeFunctionInfo
        {
            Name = "entry",
            Rva = overview.EntryPointRvaValue
        });

        return overview;
    }
}
