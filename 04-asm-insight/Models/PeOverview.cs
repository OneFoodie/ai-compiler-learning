namespace AsmInsight.Models;

/// <summary>PE 节区信息：只保存打开文件时读取到的轻量元数据。</summary>
public sealed class PeSectionInfo
{
    public string Name { get; set; } = string.Empty;
    public uint VirtualAddress { get; set; }
    public uint VirtualSize { get; set; }
    public uint RawOffset { get; set; }
    public uint RawSize { get; set; }
    public bool IsExecutable { get; set; }
}

/// <summary>函数 / 导出入口信息；真实地址只在内部用于按需定位。</summary>
public sealed class PeFunctionInfo
{
    public string Name { get; set; } = string.Empty;
    public uint Rva { get; set; }
}

/// <summary>打开 EXE/DLL 后得到的总览，不包含反汇编结果。</summary>
public sealed class PeOverview
{
    public string FilePath { get; set; } = string.Empty;
    public string FileName { get; set; } = string.Empty;
    public string Architecture { get; set; } = "x64";
    public bool IsManaged { get; set; }
    public string EntryPoint { get; set; } = "entry";
    public string EntryPointRva { get; set; } = string.Empty;
    public uint EntryPointRvaValue { get; set; }
    public ulong ImageBase { get; set; }
    public List<PeSectionInfo> Sections { get; set; } = new();
    public List<PeFunctionInfo> Functions { get; set; } = new();
}
