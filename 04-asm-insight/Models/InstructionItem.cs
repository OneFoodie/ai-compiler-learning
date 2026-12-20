namespace AsmInsight.Models;

/// <summary>反汇编器/示例片段输出的原始指令：地址、字节、行号与指令文本。</summary>
public sealed record RawInstruction(int LineNumber, string Address, string Bytes, string Code);

/// <summary>经过语义解释后的指令模型，用于界面展示。</summary>
public sealed class InstructionItem
{
    public int LineNumber { get; init; }
    public string Address { get; set; } = string.Empty;
    public string Bytes { get; set; } = string.Empty;
    public string Code { get; init; } = string.Empty;
    public string Summary { get; init; } = string.Empty;
    public string Category { get; init; } = "指令";
    public string Description { get; init; } = string.Empty;
    public string PseudoCode { get; init; } = string.Empty;
    public string Reads { get; init; } = "—";
    public string Writes { get; init; } = "—";
    public string ControlFlow { get; init; } = "顺序执行下一条";
    public string MemorySideEffect { get; init; } = "无";
    public IReadOnlyList<string> AffectedFlags { get; init; } = Array.Empty<string>();
    public string FlagNote { get; init; } = "不影响 RFLAGS";
}
