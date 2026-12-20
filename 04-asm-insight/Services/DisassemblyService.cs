using Iced.Intel;
using AsmInsight.Models;

namespace AsmInsight.Services;

/// <summary>一批按需反汇编结果：包含下一条待解码的 RVA 和是否还有更多代码。</summary>
public sealed class DisassemblyChunk
{
    public IReadOnlyList<InstructionItem> Instructions { get; init; } = Array.Empty<InstructionItem>();
    public uint NextRva { get; init; }
    public bool HasMore { get; init; }
}

/// <summary>按需反汇编接口：只解析用户点击的节区 / 函数，并支持继续加载下一批。</summary>
public interface IDisassemblyService
{
    Task<DisassemblyChunk> LoadChunkAsync(
        PeOverview overview,
        string entryName,
        uint startRva = 0,
        CancellationToken cancellationToken = default);
}

/// <summary>
/// 使用 Iced.Intel 对 PE 中当前选中的代码按批次解码。
/// 每次点击加载一批较大的数据，避免大文件一次性占用过多内存。
/// </summary>
public sealed class DisassemblyService : IDisassemblyService
{
    // 更大批次：普通小型 .text/函数通常一次点击即可全部加载；
    // 超大文件每次只解码 64KB 或 2048 条指令，继续点击「加载更多」再追加下一批。
    private const int MaxInstructionsPerChunk = 2048;
    private const int MaxBytesPerChunk = 64 * 1024;

    private readonly AsmExplainerService _explainer;

    public DisassemblyService(AsmExplainerService explainer)
    {
        _explainer = explainer;
    }

    public async Task<DisassemblyChunk> LoadChunkAsync(
        PeOverview overview,
        string entryName,
        uint startRva = 0,
        CancellationToken cancellationToken = default)
    {
        var chunk = await Task.Run(() => DecodeFromPe(overview, entryName, startRva), cancellationToken);
        if (chunk != null)
        {
            return new DisassemblyChunk
            {
                Instructions = chunk.Value.Raw.Select(_explainer.Explain).ToList(),
                NextRva = chunk.Value.NextRva,
                HasMore = chunk.Value.HasMore
            };
        }

        // 没有真实文件路径时（首次启动演示数据）使用内置示例片段。
        var sample = SampleData.GetRawSnippet(entryName);
        return new DisassemblyChunk
        {
            Instructions = sample.Select(_explainer.Explain).ToList(),
            NextRva = 0,
            HasMore = false
        };
    }

    private static (List<RawInstruction> Raw, uint NextRva, bool HasMore)? DecodeFromPe(
        PeOverview overview,
        string entryName,
        uint startRva)
    {
        if (string.IsNullOrEmpty(overview.FilePath) || !File.Exists(overview.FilePath))
            return null;
        if (overview.IsManaged)
            return (new List<RawInstruction>(), 0, false);
        if (overview.Architecture is not ("x64" or "x86"))
            return (new List<RawInstruction>(), 0, false);

        PeSectionInfo? section;
        bool isWholeSection;
        uint start;

        if (overview.Sections.Any(s => s.Name.Equals(entryName, StringComparison.OrdinalIgnoreCase)))
        {
            section = overview.Sections.First(s =>
                s.Name.Equals(entryName, StringComparison.OrdinalIgnoreCase));
            if (!section.IsExecutable || section.RawSize == 0)
                return (new List<RawInstruction>(), 0, false);
            isWholeSection = true;
            start = startRva != 0 ? startRva : section.VirtualAddress;
        }
        else
        {
            var function = overview.Functions.FirstOrDefault(f =>
                f.Name.Equals(entryName, StringComparison.OrdinalIgnoreCase));
            if (function == null || function.Rva == 0)
                return (new List<RawInstruction>(), 0, false);
            isWholeSection = false;
            start = startRva != 0 ? startRva : function.Rva;
            section = overview.Sections.FirstOrDefault(s =>
                s.IsExecutable &&
                start >= s.VirtualAddress &&
                start < s.VirtualAddress + Math.Max(s.VirtualSize, s.RawSize));
            if (section == null)
                return (new List<RawInstruction>(), 0, false);
        }

        if (start < section.VirtualAddress) return (new List<RawInstruction>(), 0, false);
        var delta = start - section.VirtualAddress;
        if (delta >= section.RawSize)
            return (new List<RawInstruction>(), 0, false);

        var available = section.RawSize - delta;
        var byteCount = (int)Math.Min(available, (uint)MaxBytesPerChunk);
        if (byteCount <= 0)
            return (new List<RawInstruction>(), 0, false);

        var bytes = new byte[byteCount];
        var fileOffset = unchecked((long)(section.RawOffset + delta));
        int read;
        using (var stream = new FileStream(overview.FilePath, FileMode.Open, FileAccess.Read,
                   FileShare.ReadWrite))
        {
            if (fileOffset >= stream.Length)
                return (new List<RawInstruction>(), 0, false);
            stream.Position = fileOffset;
            read = stream.Read(bytes, 0, byteCount);
        }
        if (read <= 0)
            return (new List<RawInstruction>(), 0, false);
        if (read < bytes.Length) Array.Resize(ref bytes, read);

        var bitness = overview.Architecture == "x64" ? 64 : 32;
        var startIp = overview.ImageBase + start;
        var reader = new ByteArrayCodeReader(bytes);
        var decoder = Decoder.Create(bitness, reader);
        decoder.IP = startIp;
        var formatter = new IntelFormatter();

        var result = new List<RawInstruction>();
        var line = 1;
        var nextRva = start;
        var stoppedAtRet = false;

        while (result.Count < MaxInstructionsPerChunk)
        {
            var instructionIp = decoder.IP;
            var instruction = decoder.Decode();
            if (instruction.IsInvalid || instruction.Length <= 0) break;

            var output = new StringOutput();
            formatter.Format(instruction, output);
            var text = output.ToString().Trim();
            if (string.IsNullOrWhiteSpace(text)) break;

            var offset = (int)(instructionIp - startIp);
            var byteText = string.Empty;
            if (offset >= 0 && offset + instruction.Length <= bytes.Length)
            {
                byteText = BitConverter.ToString(bytes, offset, instruction.Length)
                    .Replace("-", " ");
            }

            result.Add(new RawInstruction(line++, instructionIp.ToString("X16"), byteText, text));
            nextRva = (uint)(instructionIp + (ulong)instruction.Length - overview.ImageBase);

            // 函数入口第一次按需解析时解析到 ret 结束；整节区则继续按批次加载。
            if (!isWholeSection && startRva == 0 &&
                text.StartsWith("ret", StringComparison.OrdinalIgnoreCase))
            {
                stoppedAtRet = true;
                break;
            }
        }

        var sectionEndRva = section.VirtualAddress + section.RawSize;
        var hasMore = !stoppedAtRet && nextRva < sectionEndRva && result.Count > 0;
        return (result, nextRva, hasMore);
    }
}
