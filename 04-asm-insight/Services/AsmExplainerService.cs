using AsmInsight.Models;

namespace AsmInsight.Services;

/// <summary>根据指令助记符和操作数生成中文语义解释。</summary>
public sealed class AsmExplainerService
{
    private static readonly string[] ArithmeticFlags =
    {
        "CF", "PF", "AF", "ZF", "SF", "OF"
    };

    public InstructionItem Explain(RawInstruction raw)
    {
        var normalized = StripLeadingLabels(raw.Code);
        var (mnemonic, operandText) = SplitMnemonic(normalized);
        var ops = SplitOperands(operandText);
        var dst = ops.Count > 0 ? ops[0] : string.Empty;
        var src = ops.Count > 1 ? ops[1] : string.Empty;

        var item = mnemonic switch
        {
            "mov" => new InstructionItem
            {
                LineNumber = raw.LineNumber,
                Code = raw.Code,
                Summary = $"把 {src} 复制到 {dst}",
                Category = "数据传送",
                Description = $"把源操作数 {src} 复制到目标操作数 {dst}；不修改任何标志位。",
                PseudoCode = $"{dst} = {src}",
                Reads = src,
                Writes = dst,
                ControlFlow = "顺序执行下一条",
                MemorySideEffect = "无",
                AffectedFlags = Array.Empty<string>(),
                FlagNote = "不影响 RFLAGS"
            },
            "lea" => new InstructionItem
            {
                LineNumber = raw.LineNumber,
                Code = raw.Code,
                Summary = $"计算 {src} 的地址并写入 {dst}",
                Category = "地址计算",
                Description = $"计算源操作数 {src} 的有效地址并写入 {dst}，只做地址计算，不访问该地址处的内存，不修改标志位。",
                PseudoCode = $"{dst} = effective_address({src})",
                Reads = src,
                Writes = dst,
                ControlFlow = "顺序执行下一条",
                MemorySideEffect = "无（不直接访问内存）",
                AffectedFlags = Array.Empty<string>(),
                FlagNote = "不影响 RFLAGS"
            },
            "add" => new InstructionItem
            {
                LineNumber = raw.LineNumber,
                Code = raw.Code,
                Summary = $"{dst} = {dst} + {src}，并更新标志",
                Category = "算术运算",
                Description = $"把 {dst} 与 {src} 相加，结果写回 {dst}，同时根据结果更新算术标志位。",
                PseudoCode = $"{dst} = {dst} + {src}; 更新 CF/PF/AF/ZF/SF/OF",
                Reads = $"{dst}, {src}",
                Writes = $"{dst}, RFLAGS",
                ControlFlow = "顺序执行下一条",
                MemorySideEffect = "无",
                AffectedFlags = ArithmeticFlags,
                FlagNote = "按加法结果更新 CF/PF/AF/ZF/SF/OF"
            },
            "sub" => new InstructionItem
            {
                LineNumber = raw.LineNumber,
                Code = raw.Code,
                Summary = $"{dst} = {dst} - {src}，并更新标志",
                Category = "算术运算",
                Description = $"把 {dst} 减去 {src}，结果写回 {dst}，同时根据结果更新算术标志位。",
                PseudoCode = $"{dst} = {dst} - {src}; 更新 CF/PF/AF/ZF/SF/OF",
                Reads = $"{dst}, {src}",
                Writes = $"{dst}, RFLAGS",
                ControlFlow = "顺序执行下一条",
                MemorySideEffect = "无",
                AffectedFlags = ArithmeticFlags,
                FlagNote = "按减法结果更新 CF/PF/AF/ZF/SF/OF"
            },
            "and" or "or" or "xor" => BuildBitwise(raw, mnemonic, dst, src),
            "cmp" => new InstructionItem
            {
                LineNumber = raw.LineNumber,
                Code = raw.Code,
                Summary = $"比较 {dst} 与 {src}，只更新标志位",
                Category = "比较 / 标志",
                Description = $"计算 {dst} - {src} 并更新标志位，但不保存减法结果；通常用于后续 je/jne/jl/jg 等条件跳转的判断。",
                PseudoCode = $"tmp = {dst} - {src}; RFLAGS = flags(tmp)",
                Reads = $"{dst}, {src}",
                Writes = "RFLAGS",
                ControlFlow = "不跳转，只设置标志位",
                MemorySideEffect = "无",
                AffectedFlags = ArithmeticFlags,
                FlagNote = "改变 CF/PF/AF/ZF/SF/OF；相等时 ZF=1"
            },
            "test" => new InstructionItem
            {
                LineNumber = raw.LineNumber,
                Code = raw.Code,
                Summary = $"测试 {dst} 与 {src}，只更新标志位",
                Category = "比较 / 标志",
                Description = $"对 {dst} 与 {src} 做按位与并更新标志位，不保存运算结果；CF 和 OF 会清零。",
                PseudoCode = $"tmp = {dst} & {src}; RFLAGS = flags(tmp)",
                Reads = $"{dst}, {src}",
                Writes = "RFLAGS",
                ControlFlow = "不跳转，只设置标志位",
                MemorySideEffect = "无",
                AffectedFlags = new[] { "PF", "ZF", "SF" },
                FlagNote = "按位与结果更新 PF/ZF/SF；CF=OF=0"
            },
            "je" or "jz" => BuildConditionalJump(raw, dst, takeWhenZero: true),
            "jne" or "jnz" => BuildConditionalJump(raw, dst, takeWhenZero: false),
            "jmp" => new InstructionItem
            {
                LineNumber = raw.LineNumber,
                Code = raw.Code,
                Summary = $"无条件跳转到 {dst}",
                Category = "跳转",
                Description = $"无条件改变执行流程，跳转到标签 {dst} 对应的指令。",
                PseudoCode = $"goto {dst};",
                Reads = "无",
                Writes = "执行位置",
                ControlFlow = $"无条件跳转到 {dst}",
                MemorySideEffect = "无",
                AffectedFlags = Array.Empty<string>(),
                FlagNote = "不影响 RFLAGS"
            },
            "ret" => new InstructionItem
            {
                LineNumber = raw.LineNumber,
                Code = raw.Code,
                Summary = "从函数返回调用者",
                Category = "函数返回",
                Description = "从栈顶弹出返回地址，跳回调用者；若在 main 函数中则结束程序。",
                PseudoCode = "RIP = [RSP]; RSP += 8",
                Reads = "[RSP] 返回地址",
                Writes = "RSP",
                ControlFlow = "返回到调用者",
                MemorySideEffect = "栈顶弹出 8 字节返回地址",
                AffectedFlags = Array.Empty<string>(),
                FlagNote = "不影响 RFLAGS"
            },
            "push" => new InstructionItem
            {
                LineNumber = raw.LineNumber,
                Code = raw.Code,
                Summary = $"把 {dst} 压入栈",
                Category = "栈操作",
                Description = $"把 {dst} 压入栈顶，栈指针 RSP 向低地址移动 8 字节。",
                PseudoCode = $"RSP -= 8; [RSP] = {dst}",
                Reads = $"{dst}, RSP",
                Writes = "RSP, [RSP]",
                ControlFlow = "顺序执行下一条",
                MemorySideEffect = $"向栈顶写入 8 字节（{dst}）",
                AffectedFlags = Array.Empty<string>(),
                FlagNote = "不影响 RFLAGS"
            },
            "pop" => new InstructionItem
            {
                LineNumber = raw.LineNumber,
                Code = raw.Code,
                Summary = $"从栈顶弹出到 {dst}",
                Category = "栈操作",
                Description = $"从栈顶弹出 8 字节写入 {dst}，栈指针 RSP 向高地址移动 8 字节。",
                PseudoCode = $"{dst} = [RSP]; RSP += 8",
                Reads = "[RSP], RSP",
                Writes = $"{dst}, RSP",
                ControlFlow = "顺序执行下一条",
                MemorySideEffect = "从栈顶读取 8 字节",
                AffectedFlags = Array.Empty<string>(),
                FlagNote = "不影响 RFLAGS"
            },
            _ => new InstructionItem
            {
                LineNumber = raw.LineNumber,
                Code = raw.Code,
                Summary = $"{mnemonic} 指令",
                Category = "其他指令",
                Description = $"识别到 {mnemonic} 指令；当前解释模板尚未覆盖，可在 AsmExplainerService 中补充语义。",
                PseudoCode = normalized,
                Reads = "待补充",
                Writes = "待补充",
                ControlFlow = "按指令语义执行",
                MemorySideEffect = "待补充",
                AffectedFlags = Array.Empty<string>(),
                FlagNote = "待补充"
            }
        };
        item.Address = raw.Address;
        item.Bytes = raw.Bytes;
        return item;
    }

    private static InstructionItem BuildBitwise(RawInstruction raw, string mnemonic, string dst, string src)
    {
        var symbol = mnemonic == "and" ? "&" : mnemonic == "or" ? "|" : "^";
        var verb = mnemonic == "and" ? "按位与" : mnemonic == "or" ? "按位或" : "按位异或";
        return new InstructionItem
        {
            LineNumber = raw.LineNumber,
            Code = raw.Code,
            Summary = $"{dst} = {dst} {symbol} {src}",
            Category = "位运算",
            Description = $"对 {dst} 与 {src} 做{verb}，结果写回 {dst}，同时更新相关标志位。",
            PseudoCode = $"{dst} = {dst} {symbol} {src}; 更新 PF/ZF/SF 等标志",
            Reads = $"{dst}, {src}",
            Writes = $"{dst}, RFLAGS",
            ControlFlow = "顺序执行下一条",
            MemorySideEffect = "无",
            AffectedFlags = new[] { "CF", "PF", "AF", "ZF", "SF", "OF" },
            FlagNote = $"按{verb}结果更新标志；CF=OF=0"
        };
    }

    private static InstructionItem BuildConditionalJump(RawInstruction raw, string target, bool takeWhenZero)
    {
        var condition = takeWhenZero ? "ZF=1" : "ZF=0";
        var desc = takeWhenZero
            ? $"检查 ZF 标志：若 ZF=1（上一次比较结果相等或为零），跳转到标签 {target} 对应的指令；否则继续执行下一条。"
            : $"检查 ZF 标志：若 ZF=0（上一次比较结果不相等或不为零），跳转到标签 {target} 对应的指令；否则继续执行下一条。";
        var code = takeWhenZero ? "ZF == 1" : "ZF == 0";
        return new InstructionItem
        {
            LineNumber = raw.LineNumber,
            Code = raw.Code,
            Summary = takeWhenZero ? $"若 ZF=1 则跳转到 {target}" : $"若 ZF=0 则跳转到 {target}",
            Category = "条件跳转",
            Description = desc,
            PseudoCode = $"if ({code}) goto {target};",
            Reads = "RFLAGS.ZF",
            Writes = "跳转时修改执行位置",
            ControlFlow = $"条件成立时跳转到 {target}",
            MemorySideEffect = "无",
            AffectedFlags = new[] { "ZF" },
            FlagNote = "只读取 ZF，不修改标志位"
        };
    }

    private static string StripLeadingLabels(string code)
    {
        var text = code.Trim();
        while (true)
        {
            var colon = text.IndexOf(':');
            if (colon <= 0) break;
            var prefix = text[..colon];
            if (prefix.Contains('[') || prefix.Contains(' ')) break;
            text = text[(colon + 1)..].Trim();
        }
        return text;
    }

    private static (string Mnemonic, string Operands) SplitMnemonic(string code)
    {
        var trimmed = code.Trim();
        if (trimmed.Length == 0) return (string.Empty, string.Empty);
        var index = 0;
        while (index < trimmed.Length && !char.IsWhiteSpace(trimmed[index])) index++;
        var mnemonic = trimmed[..index].ToLowerInvariant();
        var operands = index < trimmed.Length ? trimmed[index..].Trim() : string.Empty;
        return (mnemonic, operands);
    }

    private static List<string> SplitOperands(string operands)
    {
        var result = new List<string>();
        if (string.IsNullOrWhiteSpace(operands)) return result;

        var depth = 0;
        var start = 0;
        for (var i = 0; i < operands.Length; i++)
        {
            var c = operands[i];
            if (c == '[') depth++;
            else if (c == ']') depth = Math.Max(0, depth - 1);
            else if (c == ',' && depth == 0)
            {
                result.Add(operands[start..i].Trim());
                start = i + 1;
            }
        }
        result.Add(operands[start..].Trim());
        return result;
    }
}
